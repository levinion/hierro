#include "hierro/render/render_graph.hpp"
#include "hierro/render/vulkan/render_graph_internal.hpp"
#include "hierro/render/vulkan/renderer_internal.hpp"
#include "hierro/render/vulkan/vulkan_internal.hpp"
#include "hierro/render/vulkan/format.hpp"
#include "hierro/render/vulkan/image.hpp"
#include "hierro/render/vulkan/device.hpp"
#include "hierro/render/vulkan/vk_result.hpp"
#include "hierro/render/renderer.hpp"
#include "hierro/render/texture.hpp"
#include "hierro/core/log.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/types.hpp"
#include <algorithm>
#include <unordered_set>
#include <format>

namespace hierro {

hierro::Status RenderGraph::Impl::execute(
  vk::raii::CommandBuffer& cb,
  Image* swapchain_image,
  const RenderGraphExternalTarget* external,
  const std::function<hierro::Status(vk::CommandBuffer)>& pre_record,
  const std::function<hierro::Status(vk::CommandBuffer)>& post_record
) {
  const hierro::Extent2D display_ext =
    external ? external->extent : this->renderer_->get_extent();
  const hierro::Extent2D render_ext =
    this->render_extent_ ? *this->render_extent_ : display_ext;
  this->last_frame_used_cached_plan_ = false;
  if (
    !this->last_frame_extent_ || *this->last_frame_extent_ != display_ext
    || !this->last_frame_render_extent_ || *this->last_frame_render_extent_ != render_ext
  ) {
    this->last_frame_extent_ = display_ext;
    this->last_frame_render_extent_ = render_ext;
    this->clear_frame_plan_cache();
  }
  HIERRO_RETURN_IF_ERROR(this->ensure_schedule());
  bool alias_rebuild = this->alias_plan_dirty_;
  bool waited_idle = false;
  const auto wait_idle = [&]() {
    if (!waited_idle) {
      RendererInternal::scheduler(*this->renderer_).wait_idle();
      waited_idle = true;
    }
  };
  for (size_t index = 1; index < this->registered_.size(); ++index) {
    auto& slot = this->registered_[index];
    if (!slot) {
      continue;
    }
    const ImageId id { static_cast<uint32_t>(index) };
    auto& entry = *slot;
    if (entry.borrowed) {
      continue;
    }
    auto& info = entry.info;
    const uint32_t divisor = std::max(1u, entry.extent_divisor);
    const vk::Extent3D cur_ext {
      std::max(1u, render_ext.width / divisor),
      std::max(1u, render_ext.height / divisor),
      1,
    };
    if (entry.aliased) {
      if (
        !entry.fixed_extent
        && (info.extent.width != cur_ext.width || info.extent.height != cur_ext.height)
      ) {
        info.setExtent(cur_ext);
        alias_rebuild = true;
      }
      continue;
    }
    if (entry.owned && !entry.fixed_extent) {
      bool need_realloc = false;
      std::string reason;
      if (info.extent.width != cur_ext.width || info.extent.height != cur_ext.height) {
        reason += std::format(
          "extent {}x{} vs {}x{} ",
          info.extent.width,
          info.extent.height,
          cur_ext.width,
          cur_ext.height
        );
        info.setExtent(cur_ext);
        need_realloc = true;
      }
      if (entry.owned->image_view_info.format != info.format) {
        reason += std::format(
          "format {} vs {} ",
          (int)entry.owned->image_view_info.format,
          (int)info.format
        );
        need_realloc = true;
      }
      if (need_realloc) {
        wait_idle();
        hierro::log::debug("render", "realloc {} reason: {}", this->describe(id), reason);
        auto retired = std::move(entry.owned);
        RendererInternal::scheduler(*this->renderer_)
          .defer_release([image = std::move(retired)]() mutable { image.reset(); });
        this->current_image_states_[id.id] = {};
        this->initialized_images_[id.id] = 0;
        this->clear_frame_plan_cache();
      }
    }
    if (!entry.owned) {
      if (!entry.fixed_extent) {
        // The headless extent may have changed after target registration but before its
        // first frame, while there was no allocated image to trigger reallocation.
        info.setExtent(cur_ext);
      }
      alias_rebuild = true;
    }
  }

  if (alias_rebuild) {
    wait_idle();
    this->retire_alias_plan();
    HIERRO_RETURN_IF_ERROR(this->rebuild_alias_plan());
  }

  for (size_t index = 1; index < this->registered_.size(); ++index) {
    auto& slot = this->registered_[index];
    if (!slot) {
      continue;
    }
    const ImageId id { static_cast<uint32_t>(index) };
    auto& entry = *slot;
    if (entry.borrowed || entry.owned) {
      continue;
    }
    auto& info = entry.info;
    const uint32_t divisor = std::max(1u, entry.extent_divisor);
    const vk::Extent3D cur_ext {
      std::max(1u, render_ext.width / divisor),
      std::max(1u, render_ext.height / divisor),
      1,
    };
    if (!entry.fixed_extent) {
      info.setExtent(cur_ext);
    }
    this->clear_frame_plan_cache();
    hierro::log::debug("render", "allocating {} format {}", this->describe(id), (int)info.format);
    HIERRO_ASSIGN_OR_RETURN(entry.owned, Image::init(RendererInternal::gpu(*this->renderer_), info));
    RendererInternal::gpu(*this->renderer_)
      .device->set_name(entry.owned->image, "rt:" + entry.name);
    RendererInternal::gpu(*this->renderer_)
      .device->set_name(*entry.owned->image_view, "rt:" + entry.name + ".view");
    HIERRO_RETURN_IF_ERROR(RendererInternal::refresh_desc(*this->renderer_, id, *entry.owned));
  }

  this->image_table_.assign(std::max<size_t>(this->registered_.size(), 1), nullptr);
  if (swapchain_image) {
    this->image_table_[ImageId::swapchain().id] = swapchain_image;
  }
  for (size_t index = 1; index < this->registered_.size(); ++index) {
    auto& slot = this->registered_[index];
    if (!slot) {
      continue;
    }
    auto& entry = *slot;
    this->image_table_[index] = entry.borrowed ? entry.borrowed : entry.owned.get();
  }

  const vk::Image swapchain_handle = swapchain_image ? swapchain_image->image : vk::Image {};
  const bool has_external = external != nullptr;
  const vk::ImageLayout external_initial_layout =
    external ? external->initial_layout : vk::ImageLayout::eUndefined;
  const vk::ImageLayout external_final_layout =
    external ? external->final_layout : vk::ImageLayout::eGeneral;
  const uint32_t foreign_queue_family =
    external ? external->foreign_queue_family : VK_QUEUE_FAMILY_IGNORED;
  ImageTracingState active_swapchain_state {};
  if (external && swapchain_image) {
    active_swapchain_state = ImageTracingState {
      vk::PipelineStageFlagBits2::eTopOfPipe,
      vk::AccessFlagBits2::eNone,
      external->initial_layout,
    };
  } else if (swapchain_image) {
    for (const auto& [image, state] : this->swapchain_states_) {
      if (image == swapchain_image->image) {
        active_swapchain_state = state;
        break;
      }
    }
  }
  const auto same_image_state = [](const ImageTracingState& a, const ImageTracingState& b) {
    return a.stage == b.stage && a.access == b.access && a.layout == b.layout
      && a.last_write_stage == b.last_write_stage && a.last_write_access == b.last_write_access;
  };
  const auto same_buffer_state = [](const BufferTracingState& a, const BufferTracingState& b) {
    return a.stage == b.stage && a.access == b.access
      && a.last_write_stage == b.last_write_stage && a.last_write_access == b.last_write_access;
  };
  const auto same_key = [&](const FramePlanCacheEntry& entry) {
    return entry.swapchain_image == swapchain_handle
      && entry.extent == display_ext
      && entry.render_extent == render_ext
      && entry.external == has_external
      && entry.external_initial_layout == external_initial_layout
      && entry.external_final_layout == external_final_layout
      && entry.foreign_queue_family == foreign_queue_family;
  };
  FramePlanCacheEntry* cached_entry = nullptr;
  for (auto& entry : this->frame_plan_cache_) {
    if (!same_key(entry)) {
      continue;
    }
    if (
      entry.entry_image_states.size() != this->current_image_states_.size()
      || entry.entry_buffer_states.size() != this->current_buffer_states_.size()
      || entry.entry_initialized_images.size() != this->initialized_images_.size()
      || !same_image_state(entry.entry_swapchain_state, active_swapchain_state)
    ) {
      continue;
    }
    bool matches = true;
    for (size_t i = 0; matches && i < entry.entry_image_states.size(); ++i) {
      matches = same_image_state(entry.entry_image_states[i], this->current_image_states_[i]);
    }
    for (size_t i = 0; matches && i < entry.entry_buffer_states.size(); ++i) {
      matches = same_buffer_state(entry.entry_buffer_states[i], this->current_buffer_states_[i]);
    }
    for (size_t i = 0; matches && i < entry.entry_initialized_images.size(); ++i) {
      matches = entry.entry_initialized_images[i] == this->initialized_images_[i];
    }
    if (matches) {
      cached_entry = &entry;
      break;
    }
  }

  const FramePlan* plan_ptr = nullptr;
  if (cached_entry) {
    this->last_frame_used_cached_plan_ = true;
    plan_ptr = &cached_entry->plan;
  } else {
    HIERRO_RETURN_IF_ERROR(this->build_frame_plan(swapchain_image, external));
    ++this->plan_compile_count_;
    FramePlanCacheEntry new_entry;
    new_entry.swapchain_image = swapchain_handle;
    new_entry.extent = display_ext;
    new_entry.render_extent = render_ext;
    new_entry.external = has_external;
    new_entry.external_initial_layout = external_initial_layout;
    new_entry.external_final_layout = external_final_layout;
    new_entry.foreign_queue_family = foreign_queue_family;
    new_entry.entry_image_states = this->current_image_states_;
    new_entry.entry_buffer_states = this->current_buffer_states_;
    new_entry.entry_swapchain_state = active_swapchain_state;
    new_entry.entry_initialized_images = this->initialized_images_;
    new_entry.plan = this->frame_plan_;
    bool replaced = false;
    for (auto& entry : this->frame_plan_cache_) {
      if (same_key(entry)) {
        entry = std::move(new_entry);
        replaced = true;
        break;
      }
    }
    if (!replaced) {
      this->frame_plan_cache_.push_back(std::move(new_entry));
    }
    plan_ptr = &this->frame_plan_;
  }
  const auto& plan = *plan_ptr;

  VK_RETURN_IF_ERROR(cb.reset());
  VK_RETURN_IF_ERROR(cb.begin({}));
  if (pre_record) {
    const auto status = pre_record(*cb);
    if (!status) {
      // Abort this recording cleanly; no frame state has been committed yet.
      (void)cb.end();
      return status;
    }
  }
  if (plan.swapchain_acquire_barrier) {
    cb.pipelineBarrier2(
      vk::DependencyInfo {}.setImageMemoryBarriers(*plan.swapchain_acquire_barrier)
    );
  }
  // Query-pool resets must happen outside dynamic rendering.
  RendererInternal::scheduler(*this->renderer_).reset_occlusion_queries(cb);
  RendererInternal::scheduler(*this->renderer_).reset_gpu_timings(cb);
  RendererInternal::descriptors(*this->renderer_).on_begin_command_buffer(cb);

  // Execution-local initialization view: pass load ops must observe earlier
  // passes in this frame, but persistent initialized_images_ is only committed
  // once cb.end() succeeds.
  this->active_initialized_scratch_ = this->initialized_images_;
  auto& active_initialized = this->active_initialized_scratch_;
  // Format reported through RenderContext::target_format(): the pass's
  // primary color attachment when present, otherwise the swapchain/external
  // target format.
  const auto context_target_format = [&](const Pass::Impl& impl) -> hierro::Format {
    if (!impl.is_compute) {
      auto& resolve_targets = this->resolve_targets_scratch_;
      resolve_targets.clear();
      for (const auto& [target, attachment] : impl.color_attachments) {
        (void)target;
        if (attachment.resolve_target != ImageId{}) {
          resolve_targets.push_back(attachment.resolve_target);
        }
      }
      for (auto id : impl.image_writes) {
        if (std::ranges::contains(resolve_targets, id)) {
          continue;
        }
        if (id.id >= this->image_table_.size() || this->image_table_[id.id] == nullptr) {
          continue;
        }
        const vk::Format vk_format = this->image_table_[id.id]->image_view_info.format;
        if (id != ImageId::swapchain() && is_depth_vk_format(vk_format)) {
          continue;
        }
        return from_vk(vk_format);
      }
    }
    if (swapchain_image != nullptr) {
      return from_vk(swapchain_image->image_view_info.format);
    }
    return from_vk(RendererInternal::color_format(*this->renderer_));
  };
  // Sample count reported through RenderContext::target_samples(): mirrors
  // the primary color attachment selection used for target_format().
  const auto context_target_samples = [&](const Pass::Impl& impl) -> hierro::SampleCount {
    if (!impl.is_compute) {
      auto& resolve_targets = this->resolve_targets_scratch_;
      resolve_targets.clear();
      for (const auto& [target, attachment] : impl.color_attachments) {
        (void)target;
        if (attachment.resolve_target != ImageId{}) {
          resolve_targets.push_back(attachment.resolve_target);
        }
      }
      for (auto id : impl.image_writes) {
        if (std::ranges::contains(resolve_targets, id)) {
          continue;
        }
        if (id.id >= this->image_table_.size() || this->image_table_[id.id] == nullptr) {
          continue;
        }
        const vk::Format vk_format = this->image_table_[id.id]->image_view_info.format;
        if (id != ImageId::swapchain() && is_depth_vk_format(vk_format)) {
          continue;
        }
        if (id.id < this->registered_.size() && this->registered_[id.id]) {
          return this->registered_[id.id]->samples;
        }
        return SampleCount::e1;
      }
    }
    return SampleCount::e1;
  };
  for (auto& pass_plan : plan.passes) {
    auto* pass = pass_plan.pass;
    if (
      !pass_plan.image_barriers.empty() || !pass_plan.buffer_barriers.empty()
      || !pass_plan.memory_barriers.empty()
    ) {
      cb.pipelineBarrier2(
        vk::DependencyInfo()
          .setImageMemoryBarriers(pass_plan.image_barriers)
          .setBufferMemoryBarriers(pass_plan.buffer_barriers)
          .setMemoryBarriers(pass_plan.memory_barriers)
      );
    }
    auto& pass_impl = PassInternal::get(*pass);
    const bool is_compute = pass_impl.is_compute;
    const bool is_copy = pass_impl.is_copy;
    const uint32_t timing_index = RendererInternal::scheduler(*this->renderer_)
                                    .begin_gpu_pass(cb, pass->name, is_compute, is_copy);
    const hierro::Extent2D pass_extent = is_compute ? render_ext : pass_plan.extent;
    if (is_copy) {
      const auto* src_entry = this->find(pass_impl.copy_src);
      const auto* dst_entry = this->find(pass_impl.copy_dst);
      if (
        !src_entry || !dst_entry || pass_impl.copy_src.id >= this->image_table_.size()
        || pass_impl.copy_dst.id >= this->image_table_.size()
        || this->image_table_[pass_impl.copy_src.id] == nullptr
        || this->image_table_[pass_impl.copy_dst.id] == nullptr
      ) {
        return hierro::Internal("copy pass '" + pass->name + "' has missing images");
      }
      Image* src_image = this->image_table_[pass_impl.copy_src.id];
      Image* dst_image = this->image_table_[pass_impl.copy_dst.id];
      vk::ImageCopy region {};
      region.srcSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
      region.srcSubresource.layerCount = 1;
      region.dstSubresource.aspectMask = vk::ImageAspectFlagBits::eColor;
      region.dstSubresource.layerCount = 1;
      region.extent = vk::Extent3D {
        src_entry->info.extent.width,
        src_entry->info.extent.height,
        1,
      };
      cb.copyImage(
        src_image->image,
        vk::ImageLayout::eTransferSrcOptimal,
        dst_image->image,
        vk::ImageLayout::eTransferDstOptimal,
        region
      );
    } else {
      // Active render area defaults to the full pass extent; passes writing
      // the swapchain target in an external frame clamp to the target's sub-rect.
      hierro::Rect2D active_render_area {
        0,
        0,
        pass_extent.width,
        pass_extent.height,
      };
      std::optional<vk::Rect2D> scissor_override;
      const bool writes_swapchain =
        std::find(
          pass_impl.image_writes.begin(),
          pass_impl.image_writes.end(),
          ImageId::swapchain()
        ) != pass_impl.image_writes.end();
      if (!pass_impl.is_compute && external && external->render_area && writes_swapchain) {
        const auto& area = *external->render_area;
        const int64_t x0 = std::clamp<int64_t>(area.offset.x, 0, pass_extent.width);
        const int64_t y0 = std::clamp<int64_t>(area.offset.y, 0, pass_extent.height);
        const int64_t x1 = std::clamp<int64_t>(
          static_cast<int64_t>(area.offset.x) + static_cast<int64_t>(area.extent.width),
          0,
          pass_extent.width
        );
        const int64_t y1 = std::clamp<int64_t>(
          static_cast<int64_t>(area.offset.y) + static_cast<int64_t>(area.extent.height),
          0,
          pass_extent.height
        );
        if (x1 > x0 && y1 > y0) {
          const auto area_width = static_cast<uint32_t>(x1 - x0);
          const auto area_height = static_cast<uint32_t>(y1 - y0);
          scissor_override = vk::Rect2D(
            { static_cast<int32_t>(x0), static_cast<int32_t>(y0) },
            vk::Extent2D { area_width, area_height }
          );
          active_render_area = hierro::Rect2D {
            static_cast<int32_t>(x0),
            static_cast<int32_t>(y0),
            area_width,
            area_height,
          };
        }
      }
      auto rctx_ptr = RenderContextInternal::create(
        cb,
        *this->renderer_,
        pass_extent,
        std::span<Image*>(this->image_table_),
        context_target_format(pass_impl),
        active_render_area,
        context_target_samples(pass_impl)
      );
      auto& rctx = *rctx_ptr;
      if (pass_impl.is_compute) {
        if (pass->pipeline) {
          HIERRO_RETURN_IF_ERROR(rctx.bind_pipeline(pass->pipeline));
        }
        if (pass_impl.ctx_callback) {
          HIERRO_RETURN_IF_ERROR(pass_impl.ctx_callback(rctx));
        }
      } else {
        auto info_res = pass_impl.build_rendering_info(rctx, pass_extent, active_initialized);
        if (!info_res.has_value()) {
          return std::unexpected(info_res.error());
        }
        auto info = std::move(*info_res);
        vk::Rect2D scissor { { 0, 0 }, vk::Extent2D { pass_extent.width, pass_extent.height } };
        if (scissor_override) {
          scissor = *scissor_override;
          info.setRenderArea(scissor);
        }
        cb.beginRendering(info);
        cb.setViewport(
          0,
          vk::Viewport(0, 0, float(pass_extent.width), float(pass_extent.height), 0, 1)
        );
        cb.setScissor(0, scissor);
        if (pass->pipeline) {
          HIERRO_RETURN_IF_ERROR(rctx.bind_pipeline(pass->pipeline));
        }
        if (pass_impl.ctx_callback) {
          HIERRO_RETURN_IF_ERROR(pass_impl.ctx_callback(rctx));
        }
        cb.endRendering();
      }
    }
    RendererInternal::scheduler(*this->renderer_)
      .end_gpu_pass(cb, timing_index, is_compute, is_copy);
    for (auto id : PassInternal::get(*pass).image_writes) {
      // Swapchain content is initialized for later passes in this frame, but
      // must not leak into the cross-frame initialized_images_ set.
      if (id != ImageId{} && id.id < active_initialized.size()) {
        active_initialized[id.id] = 1;
      }
    }
  }

  RendererInternal::scheduler(*this->renderer_).finish_gpu_timings();
  if (plan.present_barrier) {
    cb.pipelineBarrier2(vk::DependencyInfo {}.setImageMemoryBarriers(*plan.present_barrier));
  }
  if (post_record) {
    const auto status = post_record(*cb);
    if (!status) {
      // Abort this recording cleanly; no frame state has been committed yet.
      (void)cb.end();
      return status;
    }
  }
  VK_RETURN_IF_ERROR(cb.end());

  this->current_image_states_ = plan.next_image_states;
  this->current_buffer_states_ = plan.next_buffer_states;
  if (swapchain_image) {
    std::optional<ImageTracingState> final_swapchain_state;
    for (const auto& [image, state] : plan.next_swapchain_states) {
      if (image == swapchain_image->image) {
        final_swapchain_state = state;
        break;
      }
    }
    if (final_swapchain_state) {
      bool updated = false;
      for (auto& [image, state] : this->swapchain_states_) {
        if (image == swapchain_image->image) {
          state = *final_swapchain_state;
          updated = true;
          break;
        }
      }
      if (!updated) {
        this->swapchain_states_.emplace_back(swapchain_image->image, *final_swapchain_state);
      }
    }
  }
  this->initialized_images_ = plan.next_initialized_images;
  return hierro::Ok();
}

RenderGraph::RenderGraph(Renderer& renderer) : impl_(std::make_unique<Impl>(renderer)) {}

RenderGraph::~RenderGraph() = default;

RenderGraph::Impl& RenderGraphInternal::get(RenderGraph& graph) {
  return *graph.impl_;
}

const RenderGraph::Impl& RenderGraphInternal::get(const RenderGraph& graph) {
  return *graph.impl_;
}

std::vector<RenderGraph::DebugImageEntry> RenderGraph::debug_images() const {
  return this->impl_->debug_images();
}

Pass* RenderGraph::pass(PassId id) {
  return this->impl_->pass(id);
}

const Pass* RenderGraph::pass(PassId id) const {
  return this->impl_->pass(id);
}

Pass& RenderGraph::add_pass(std::string name) {
  auto& pass = this->impl_->add_pass(std::move(name));
  pass.id_ = PassId { static_cast<uint32_t>(this->impl_->passes_.size()) };
  return pass;
}

Pass& RenderGraph::add_copy_pass(std::string name, ImageId src, ImageId dst) {
  auto& pass = this->add_pass(std::move(name));
  auto& impl = PassInternal::get(pass);
  impl.is_copy = true;
  impl.copy_src = src;
  impl.copy_dst = dst;
  pass.read(src).write(dst);
  return pass;
}

ImageId RenderGraph::add_color_target(Format format) {
  return this->impl_->add_color_target(format);
}

ImageId RenderGraph::add_color_target(Format format, hierro::Extent2D extent) {
  return this->impl_->add_color_target(format, extent);
}

ImageId RenderGraph::add_color_target(Format format, SampleCount samples) {
  return this->impl_->add_color_target(format, samples);
}

ImageId RenderGraph::add_depth_target(Format format, SampleCount samples) {
  return this->impl_->add_depth_target(format, samples);
}

ImageId RenderGraph::add_color_target_scaled(Format format, uint32_t divisor) {
  return this->impl_->add_color_target_scaled(format, divisor);
}

ImageId RenderGraph::add_storage_target(Format format) {
  return this->impl_->add_storage_target(format);
}

ImageId RenderGraph::add_storage_target_scaled(Format format, uint32_t divisor) {
  return this->impl_->add_storage_target_scaled(format, divisor);
}

ImageId RenderGraph::add_storage_target(Format format, hierro::Extent2D extent) {
  return this->impl_->add_storage_target(format, extent);
}

ImageId RenderGraph::add_depth_target(Format format) {
  return this->impl_->add_depth_target(format);
}

ImageId RenderGraph::add_depth_target(Format format, hierro::Extent2D extent) {
  return this->impl_->add_depth_target(format, extent);
}

ImageId RenderGraph::add_texture(std::string_view name, Texture& texture) {
  return this->impl_->add_texture(name, texture);
}

hierro::StatusOr<ImageId> RenderGraph::add_texture(std::string_view name, TextureHandle handle) {
  auto* texture = this->impl_->renderer_->resources().get(handle);
  if (!texture) {
    return hierro::NotFound("texture handle is invalid");
  }
  return this->impl_->add_texture(name, *texture);
}

ImageId RenderGraph::import_texture(const Texture& texture, std::string_view name) {
  // The graph only samples imported textures; the mutable handle is required by
  // the existing borrow bookkeeping.
  return this->impl_->add_texture(name, const_cast<Texture&>(texture));
}

ImageId RenderGraph::import_texture(ImageId id, std::string_view debug_name) {
  if (!debug_name.empty()) {
    this->set_debug_name(id, debug_name);
  }
  return id;
}

BufferId RenderGraph::add_buffer(std::string_view name, Buffer& buffer) {
  return this->impl_->add_buffer(name, buffer);
}

void RenderGraph::set_debug_name(ImageId id, std::string_view name) {
  this->impl_->set_debug_name(id, name);
}

void RenderGraph::set_debug_name(BufferId id, std::string_view name) {
  this->impl_->set_debug_name(id, name);
}

std::optional<hierro::Extent2D> RenderGraph::image_extent(ImageId id) const {
  return this->impl_->image_extent(id);
}

Format RenderGraph::image_format(ImageId id) const {
  return this->impl_->image_format(id);
}

SampleCount RenderGraph::image_samples(ImageId id) const {
  return this->impl_->image_samples(id);
}

void RenderGraph::export_image(ImageId id) {
  this->impl_->export_image(id);
}

void RenderGraph::export_buffer(BufferId id) {
  this->impl_->export_buffer(id);
}

bool RenderGraph::is_initialized(ImageId id) const {
  return this->impl_->is_initialized(id);
}

void RenderGraph::set_render_extent(std::optional<Extent2D> extent) {
  if (extent && extent->width == 0 && extent->height == 0) {
    extent.reset();
  }
  if (this->impl_->render_extent_ == extent) {
    return;
  }
  this->impl_->render_extent_ = extent;
  this->impl_->clear_frame_plan_cache();
}

Extent2D RenderGraph::render_extent() const {
  return this->impl_->render_extent();
}

std::optional<Extent2D> RenderGraph::explicit_render_extent() const {
  return this->impl_->render_extent_;
}

std::vector<RenderGraph::FramePlanBarrierInfo> RenderGraph::last_compiled_barriers() const {
  std::vector<FramePlanBarrierInfo> result;
  for (const auto& pass_plan : this->impl_->frame_plan_.passes) {
    if (!pass_plan.pass) {
      continue;
    }
    for (const auto& barrier : pass_plan.memory_barriers) {
      result.push_back(FramePlanBarrierInfo {
        pass_plan.pass->name,
        FramePlanBarrierInfo::Kind::eMemory,
        static_cast<uint64_t>(barrier.srcStageMask),
        static_cast<uint64_t>(barrier.srcAccessMask),
        static_cast<uint64_t>(barrier.dstStageMask),
        static_cast<uint64_t>(barrier.dstAccessMask),
        0,
        0,
      });
    }
    for (const auto& barrier : pass_plan.image_barriers) {
      result.push_back(FramePlanBarrierInfo {
        pass_plan.pass->name,
        FramePlanBarrierInfo::Kind::eImage,
        static_cast<uint64_t>(barrier.srcStageMask),
        static_cast<uint64_t>(barrier.srcAccessMask),
        static_cast<uint64_t>(barrier.dstStageMask),
        static_cast<uint64_t>(barrier.dstAccessMask),
        static_cast<uint32_t>(barrier.oldLayout),
        static_cast<uint32_t>(barrier.newLayout),
      });
    }
    for (const auto& barrier : pass_plan.buffer_barriers) {
      result.push_back(FramePlanBarrierInfo {
        pass_plan.pass->name,
        FramePlanBarrierInfo::Kind::eBuffer,
        static_cast<uint64_t>(barrier.srcStageMask),
        static_cast<uint64_t>(barrier.srcAccessMask),
        static_cast<uint64_t>(barrier.dstStageMask),
        static_cast<uint64_t>(barrier.dstAccessMask),
        0,
        0,
      });
    }
  }
  return result;
}

size_t RenderGraph::aliased_image_count() const {
  return this->impl_->aliased_image_count_;
}

size_t RenderGraph::transient_memory_bytes() const {
  return this->impl_->transient_memory_bytes_;
}

uint64_t RenderGraph::plan_compile_count() const {
  return this->impl_->plan_compile_count_;
}

bool RenderGraph::last_frame_used_cached_plan() const {
  return this->impl_->last_frame_used_cached_plan_;
}

std::string RenderGraph::describe(ImageId id) const {
  return this->impl_->describe(id);
}

} // namespace hierro

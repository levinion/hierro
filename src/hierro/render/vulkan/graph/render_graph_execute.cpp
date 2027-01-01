#include "hierro/render/rhi/render_graph.hpp"
#include "hierro/render/vulkan/graph/render_graph_internal.hpp"
#include "hierro/render/vulkan/graph/renderer_internal.hpp"
#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/vulkan/device/format.hpp"
#include "hierro/render/vulkan/resource/image.hpp"
#include "hierro/render/vulkan/device/device.hpp"
#include "hierro/render/vulkan/device/vk_result.hpp"
#include "hierro/render/rhi/renderer.hpp"
#include "hierro/render/rhi/texture.hpp"
#include "hierro/core/base/log.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/core/base/types.hpp"
#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <format>

namespace hierro {

namespace {

hierro::Status reconcile_render_targets(
  RenderGraph::Impl& self,
  hierro::Extent2D render_ext
) {
  bool alias_rebuild = self.alias_plan_dirty_;
  bool waited_idle = false;
  const auto wait_idle = [&]() {
    if (!waited_idle) {
      RendererInternal::scheduler(*self.renderer_).wait_idle();
      waited_idle = true;
    }
  };
  for (size_t index = 1; index < self.registered_.size(); ++index) {
    auto& slot = self.registered_[index];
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
        hierro::log::debug("render", "realloc {} reason: {}", self.describe(id), reason);
        auto retired = std::move(entry.owned);
        RendererInternal::scheduler(*self.renderer_)
          .defer_release([image = std::move(retired)]() mutable { image.reset(); });
        self.current_image_states_[id.id] = {};
        self.initialized_images_[id.id] = 0;
        self.clear_frame_plan_cache();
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
    self.retire_alias_plan();
    HIERRO_RETURN_IF_ERROR(self.rebuild_alias_plan());
  }

  for (size_t index = 1; index < self.registered_.size(); ++index) {
    auto& slot = self.registered_[index];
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
    self.clear_frame_plan_cache();
    hierro::log::debug("render", "allocating {} format {}", self.describe(id), (int)info.format);
    HIERRO_ASSIGN_OR_RETURN(
      entry.owned,
      Image::init(RendererInternal::gpu(*self.renderer_), info)
    );
    RendererInternal::gpu(*self.renderer_)
      .device->set_name(entry.owned->image, "rt:" + entry.name);
    RendererInternal::gpu(*self.renderer_)
      .device->set_name(*entry.owned->image_view, "rt:" + entry.name + ".view");
    HIERRO_RETURN_IF_ERROR(RendererInternal::refresh_desc(*self.renderer_, id, *entry.owned));
  }
  return hierro::Ok();
}

void populate_image_table(RenderGraph::Impl& self, Image* swapchain_image) {
  self.image_table_.assign(std::max<size_t>(self.registered_.size(), 1), nullptr);
  if (swapchain_image) {
    self.image_table_[ImageId::swapchain().id] = swapchain_image;
  }
  for (size_t index = 1; index < self.registered_.size(); ++index) {
    auto& slot = self.registered_[index];
    if (!slot) {
      continue;
    }
    auto& entry = *slot;
    self.image_table_[index] = entry.borrowed ? entry.borrowed : entry.owned.get();
  }
}

hierro::StatusOr<const RenderGraph::Impl::FramePlan*> acquire_frame_plan(
  RenderGraph::Impl& self,
  Image* swapchain_image,
  const RenderGraphExternalTarget* external,
  hierro::Extent2D display_ext,
  hierro::Extent2D render_ext
) {
  const vk::Image swapchain_handle = swapchain_image ? swapchain_image->image : vk::Image {};
  const bool has_external = external != nullptr;
  const vk::ImageLayout external_initial_layout =
    external ? external->initial_layout : vk::ImageLayout::eUndefined;
  const vk::ImageLayout external_final_layout =
    external ? external->final_layout : vk::ImageLayout::eGeneral;
  const uint32_t foreign_queue_family =
    external ? external->foreign_queue_family : VK_QUEUE_FAMILY_IGNORED;
  RenderGraph::Impl::ImageTracingState active_swapchain_state {};
  if (external && swapchain_image) {
    active_swapchain_state = RenderGraph::Impl::ImageTracingState {
      vk::PipelineStageFlagBits2::eTopOfPipe,
      vk::AccessFlagBits2::eNone,
      external->initial_layout,
    };
  } else if (swapchain_image) {
    for (const auto& [image, state] : self.swapchain_states_) {
      if (image == swapchain_image->image) {
        active_swapchain_state = state;
        break;
      }
    }
  }
  const auto same_image_state = [](
                                  const RenderGraph::Impl::ImageTracingState& a,
                                  const RenderGraph::Impl::ImageTracingState& b
                                ) {
    return a.stage == b.stage && a.access == b.access && a.layout == b.layout
      && a.last_write_stage == b.last_write_stage && a.last_write_access == b.last_write_access;
  };
  const auto same_buffer_state = [](
                                   const RenderGraph::Impl::BufferTracingState& a,
                                   const RenderGraph::Impl::BufferTracingState& b
                                 ) {
    return a.stage == b.stage && a.access == b.access
      && a.last_write_stage == b.last_write_stage && a.last_write_access == b.last_write_access;
  };
  const auto same_key = [&](const RenderGraph::Impl::FramePlanCacheEntry& entry) {
    return entry.swapchain_image == swapchain_handle
      && entry.extent == display_ext
      && entry.render_extent == render_ext
      && entry.external == has_external
      && entry.external_initial_layout == external_initial_layout
      && entry.external_final_layout == external_final_layout
      && entry.foreign_queue_family == foreign_queue_family;
  };
  RenderGraph::Impl::FramePlanCacheEntry* cached_entry = nullptr;
  for (auto& entry : self.frame_plan_cache_) {
    if (!same_key(entry)) {
      continue;
    }
    if (
      entry.entry_image_states.size() != self.current_image_states_.size()
      || entry.entry_buffer_states.size() != self.current_buffer_states_.size()
      || entry.entry_initialized_images.size() != self.initialized_images_.size()
      || !same_image_state(entry.entry_swapchain_state, active_swapchain_state)
    ) {
      continue;
    }
    bool matches = true;
    for (size_t i = 0; matches && i < entry.entry_image_states.size(); ++i) {
      matches = same_image_state(entry.entry_image_states[i], self.current_image_states_[i]);
    }
    for (size_t i = 0; matches && i < entry.entry_buffer_states.size(); ++i) {
      matches = same_buffer_state(entry.entry_buffer_states[i], self.current_buffer_states_[i]);
    }
    for (size_t i = 0; matches && i < entry.entry_initialized_images.size(); ++i) {
      matches = entry.entry_initialized_images[i] == self.initialized_images_[i];
    }
    if (matches) {
      cached_entry = &entry;
      break;
    }
  }

  if (cached_entry) {
    self.last_frame_used_cached_plan_ = true;
    return &cached_entry->plan;
  }
  HIERRO_RETURN_IF_ERROR(self.build_frame_plan(swapchain_image, external));
  ++self.plan_compile_count_;
  RenderGraph::Impl::FramePlanCacheEntry new_entry;
  new_entry.swapchain_image = swapchain_handle;
  new_entry.extent = display_ext;
  new_entry.render_extent = render_ext;
  new_entry.external = has_external;
  new_entry.external_initial_layout = external_initial_layout;
  new_entry.external_final_layout = external_final_layout;
  new_entry.foreign_queue_family = foreign_queue_family;
  new_entry.entry_image_states = self.current_image_states_;
  new_entry.entry_buffer_states = self.current_buffer_states_;
  new_entry.entry_swapchain_state = active_swapchain_state;
  new_entry.entry_initialized_images = self.initialized_images_;
  new_entry.plan = self.frame_plan_;
  bool replaced = false;
  for (auto& entry : self.frame_plan_cache_) {
    if (same_key(entry)) {
      entry = std::move(new_entry);
      replaced = true;
      break;
    }
  }
  if (!replaced) {
    self.frame_plan_cache_.push_back(std::move(new_entry));
  }
  return &self.frame_plan_;
}

ImageId find_primary_color_target(
  RenderGraph::Impl& self,
  const Pass::Impl& impl
) {
  if (!impl.is_compute) {
    auto& resolve_targets = self.resolve_targets_scratch_;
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
      if (id.id >= self.image_table_.size() || self.image_table_[id.id] == nullptr) {
        continue;
      }
      const vk::Format vk_format = self.image_table_[id.id]->image_view_info.format;
      if (id != ImageId::swapchain() && is_depth_vk_format(vk_format)) {
        continue;
      }
      return id;
    }
  }
  return ImageId {};
}

Format resolve_context_target_format(
  RenderGraph::Impl& self,
  const Pass::Impl& impl,
  Image* swapchain_image
) {
  const auto primary = find_primary_color_target(self, impl);
  if (primary != ImageId{}) {
    return from_vk(self.image_table_[primary.id]->image_view_info.format);
  }
  if (swapchain_image != nullptr) {
    return from_vk(swapchain_image->image_view_info.format);
  }
  return from_vk(RendererInternal::color_format(*self.renderer_));
}

SampleCount resolve_context_target_samples(
  RenderGraph::Impl& self,
  const Pass::Impl& impl
) {
  const auto primary = find_primary_color_target(self, impl);
  if (primary != ImageId{}) {
    if (primary.id < self.registered_.size() && self.registered_[primary.id]) {
      return self.registered_[primary.id]->samples;
    }
    return SampleCount::e1;
  }
  return SampleCount::e1;
}

hierro::Status record_copy_pass(
  RenderGraph::Impl& self,
  const Pass& pass,
  const Pass::Impl& pass_impl,
  vk::raii::CommandBuffer& cb
) {
  const auto* src_entry = self.find(pass_impl.copy_src);
  const auto* dst_entry = self.find(pass_impl.copy_dst);
  if (
    !src_entry || !dst_entry || pass_impl.copy_src.id >= self.image_table_.size()
    || pass_impl.copy_dst.id >= self.image_table_.size()
    || self.image_table_[pass_impl.copy_src.id] == nullptr
    || self.image_table_[pass_impl.copy_dst.id] == nullptr
  ) {
    return hierro::Internal("copy pass '" + pass.name + "' has missing images");
  }
  Image* src_image = self.image_table_[pass_impl.copy_src.id];
  Image* dst_image = self.image_table_[pass_impl.copy_dst.id];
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
  return hierro::Ok();
}

hierro::Status record_render_pass(
  RenderGraph::Impl& self,
  Pass& pass,
  Pass::Impl& pass_impl,
  vk::raii::CommandBuffer& cb,
  hierro::Extent2D pass_extent,
  const RenderGraphExternalTarget* external,
  Image* swapchain_image,
  std::vector<uint8_t>& active_initialized
) {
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
    *self.renderer_,
    pass_extent,
    std::span<Image*>(self.image_table_),
    resolve_context_target_format(self, pass_impl, swapchain_image),
    active_render_area,
    resolve_context_target_samples(self, pass_impl)
  );
  auto& rctx = *rctx_ptr;
  if (pass_impl.is_compute) {
    if (pass.pipeline) {
      HIERRO_RETURN_IF_ERROR(rctx.bind_pipeline(pass.pipeline));
    }
    if (pass_impl.ctx_callback) {
      HIERRO_RETURN_IF_ERROR(pass_impl.ctx_callback(rctx));
    }
    return hierro::Ok();
  }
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
  if (pass.pipeline) {
    HIERRO_RETURN_IF_ERROR(rctx.bind_pipeline(pass.pipeline));
  }
  if (pass_impl.ctx_callback) {
    HIERRO_RETURN_IF_ERROR(pass_impl.ctx_callback(rctx));
  }
  cb.endRendering();
  return hierro::Ok();
}

void commit_frame_state(
  RenderGraph::Impl& self,
  const RenderGraph::Impl::FramePlan& plan,
  Image* swapchain_image
) {
  self.current_image_states_ = plan.next_image_states;
  self.current_buffer_states_ = plan.next_buffer_states;
  if (swapchain_image) {
    std::optional<RenderGraph::Impl::ImageTracingState> final_swapchain_state;
    for (const auto& [image, state] : plan.next_swapchain_states) {
      if (image == swapchain_image->image) {
        final_swapchain_state = state;
        break;
      }
    }
    if (final_swapchain_state) {
      bool updated = false;
      for (auto& [image, state] : self.swapchain_states_) {
        if (image == swapchain_image->image) {
          state = *final_swapchain_state;
          updated = true;
          break;
        }
      }
      if (!updated) {
        self.swapchain_states_.emplace_back(swapchain_image->image, *final_swapchain_state);
      }
    }
  }
  self.initialized_images_ = plan.next_initialized_images;
}

} // namespace

hierro::Status RenderGraph::Impl::execute(
  vk::raii::CommandBuffer& cb,
  Image* swapchain_image,
  const RenderGraphExternalTarget* external,
  const std::function<hierro::Status(vk::CommandBuffer)>& pre_record,
  const std::function<hierro::Status(vk::CommandBuffer)>& post_record
) {
  const hierro::Extent2D display_ext =
    external ? external->extent : this->renderer_->get_extent();
  const hierro::Extent2D render_ext = this->resolve_render_extent(display_ext);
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
  HIERRO_RETURN_IF_ERROR(reconcile_render_targets(*this, render_ext));
  populate_image_table(*this, swapchain_image);
  HIERRO_ASSIGN_OR_RETURN(
    auto plan_ptr,
    acquire_frame_plan(*this, swapchain_image, external, display_ext, render_ext)
  );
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
  RendererInternal::scheduler(*this->renderer_).write_gpu_frame_start(cb);
  RendererInternal::descriptors(*this->renderer_).on_begin_command_buffer(cb);

  // Execution-local initialization view: pass load ops must observe earlier
  // passes in this frame, but persistent initialized_images_ is only committed
  // once cb.end() succeeds.
  this->active_initialized_scratch_ = this->initialized_images_;
  auto& active_initialized = this->active_initialized_scratch_;
  bool wrote_swapchain = false;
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
      HIERRO_RETURN_IF_ERROR(record_copy_pass(*this, *pass, pass_impl, cb));
    } else {
      HIERRO_RETURN_IF_ERROR(record_render_pass(
        *this,
        *pass,
        pass_impl,
        cb,
        pass_extent,
        external,
        swapchain_image,
        active_initialized
      ));
    }
    RendererInternal::scheduler(*this->renderer_)
      .end_gpu_pass(cb, timing_index, is_compute, is_copy);
    for (auto id : PassInternal::get(*pass).image_writes) {
      if (id == ImageId::swapchain()) {
        wrote_swapchain = true;
        continue;
      }
      // Swapchain content is initialized for later passes in this frame, but
      // must not leak into the cross-frame initialized_images_ set.
      if (id != ImageId{} && id.id < active_initialized.size()) {
        active_initialized[id.id] = 1;
      }
    }
  }

  RendererInternal::scheduler(*this->renderer_).write_gpu_frame_end(cb);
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
  commit_frame_state(*this, plan, swapchain_image);
  if (swapchain_image && wrote_swapchain && this->renderer_->is_headless()) {
    this->headless_swapchain_initialized_ = true;
  }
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
  if (this->impl_->render_extent_ == extent && this->impl_->render_scale_ == 1.0f) {
    return;
  }
  this->impl_->render_extent_ = extent;
  this->impl_->render_scale_ = 1.0f;
  this->impl_->clear_frame_plan_cache();
}

Extent2D RenderGraph::render_extent() const {
  return this->impl_->render_extent();
}

std::optional<Extent2D> RenderGraph::explicit_render_extent() const {
  return this->impl_->render_extent_;
}

void RenderGraph::set_render_scale(float scale) {
  if (!std::isfinite(scale) || scale <= 0.0f) {
    return;
  }
  const float clamped = std::clamp(scale, 0.25f, 2.0f);
  const bool changed =
    this->impl_->render_scale_ != clamped || this->impl_->render_extent_.has_value();
  this->impl_->render_scale_ = clamped;
  this->impl_->render_extent_.reset();
  if (changed) {
    this->impl_->clear_frame_plan_cache();
  }
}

float RenderGraph::render_scale() const {
  return this->impl_->render_scale_;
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

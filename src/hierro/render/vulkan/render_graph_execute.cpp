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
#include <format>

namespace hierro {

hierro::Status RenderGraph::Impl::execute(
  vk::raii::CommandBuffer& cb,
  Image* swapchain_image,
  const RenderGraphExternalTarget* external,
  const std::function<hierro::Status(vk::CommandBuffer)>& pre_record,
  const std::function<hierro::Status(vk::CommandBuffer)>& post_record
) {
  hierro::Extent2D ext = external ? external->extent : this->renderer_->get_extent();
  for (auto& [id, entry] : this->registered_) {
    if (entry.borrowed) {
      continue;
    }
    auto& info = entry.info;
    const uint32_t divisor = std::max(1u, entry.extent_divisor);
    const vk::Extent3D cur_ext {
      std::max(1u, ext.width / divisor),
      std::max(1u, ext.height / divisor),
      1,
    };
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
        hierro::log::debug("render", "realloc {} reason: {}", this->describe(id), reason);
        auto retired = std::move(entry.owned);
        RendererInternal::scheduler(*this->renderer_)
          .defer_release([image = std::move(retired)]() mutable { image.reset(); });
        this->current_image_states_[id] = {};
        this->initialized_images_.erase(id);
      }
    }
    if (!entry.owned) {
      if (!entry.fixed_extent) {
        // The headless extent may have changed after target registration but before its
        // first frame, while there was no allocated image to trigger reallocation.
        info.setExtent(cur_ext);
      }
      hierro::log::debug("render", "allocating {} format {}", this->describe(id), (int)info.format);
      HIERRO_ASSIGN_OR_RETURN(entry.owned, Image::init(RendererInternal::gpu(*this->renderer_), info));
      RendererInternal::gpu(*this->renderer_)
        .device->set_name(entry.owned->image, "rt:" + entry.name);
      RendererInternal::gpu(*this->renderer_)
        .device->set_name(*entry.owned->image_view, "rt:" + entry.name + ".view");
      HIERRO_RETURN_IF_ERROR(RendererInternal::refresh_desc(*this->renderer_, id, *entry.owned));
    }
  }

  std::unordered_map<ImageId, Image*> table;
  if (swapchain_image) {
    table[SWAPCHAIN_ID] = swapchain_image;
  }
  for (auto& [id, entry] : this->registered_) {
    if (auto* img = entry.borrowed ? entry.borrowed : entry.owned.get()) {
      table[id] = img;
    }
  }

  HIERRO_ASSIGN_OR_RETURN(auto plan, this->build_frame_plan(swapchain_image, external));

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
  std::unordered_set<ImageId> active_initialized = this->initialized_images_;
  // Format reported through RenderContext::target_format(): the pass's
  // primary color attachment when present, otherwise the swapchain/external
  // target format.
  const auto context_target_format = [&](const Pass::Impl& impl) -> hierro::Format {
    if (!impl.is_compute) {
      std::unordered_set<ImageId> resolve_targets;
      for (const auto& [target, attachment] : impl.color_attachments) {
        (void)target;
        if (attachment.resolve_target != INVALID_IMAGE_ID) {
          resolve_targets.insert(attachment.resolve_target);
        }
      }
      for (auto id : impl.image_writes) {
        if (resolve_targets.contains(id)) {
          continue;
        }
        const auto found = table.find(id);
        if (found == table.end() || found->second == nullptr) {
          continue;
        }
        const vk::Format vk_format = found->second->image_view_info.format;
        if (id != SWAPCHAIN_ID && is_depth_vk_format(vk_format)) {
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
      std::unordered_set<ImageId> resolve_targets;
      for (const auto& [target, attachment] : impl.color_attachments) {
        (void)target;
        if (attachment.resolve_target != INVALID_IMAGE_ID) {
          resolve_targets.insert(attachment.resolve_target);
        }
      }
      for (auto id : impl.image_writes) {
        if (resolve_targets.contains(id)) {
          continue;
        }
        const auto found = table.find(id);
        if (found == table.end() || found->second == nullptr) {
          continue;
        }
        const vk::Format vk_format = found->second->image_view_info.format;
        if (id != SWAPCHAIN_ID && is_depth_vk_format(vk_format)) {
          continue;
        }
        const auto registered = this->registered_.find(id);
        if (registered != this->registered_.end()) {
          return registered->second.samples;
        }
        return SampleCount::e1;
      }
    }
    return SampleCount::e1;
  };
  for (auto& pass_plan : plan.passes) {
    auto* pass = pass_plan.pass;
    if (!pass_plan.image_barriers.empty() || !pass_plan.buffer_barriers.empty()) {
      cb.pipelineBarrier2(
        vk::DependencyInfo()
          .setImageMemoryBarriers(pass_plan.image_barriers)
          .setBufferMemoryBarriers(pass_plan.buffer_barriers)
      );
    }
    auto& pass_impl = PassInternal::get(*pass);
    const bool is_compute = pass_impl.is_compute;
    const bool is_copy = pass_impl.is_copy;
    const uint32_t timing_index = RendererInternal::scheduler(*this->renderer_)
                                    .begin_gpu_pass(cb, pass->name, is_compute, is_copy);
    const hierro::Extent2D pass_extent = is_compute ? ext : pass_plan.extent;
    if (is_copy) {
      const auto* src_entry = this->find(pass_impl.copy_src);
      const auto* dst_entry = this->find(pass_impl.copy_dst);
      const auto src_it = table.find(pass_impl.copy_src);
      const auto dst_it = table.find(pass_impl.copy_dst);
      if (!src_entry || !dst_entry || src_it == table.end() || dst_it == table.end()) {
        return hierro::Internal("copy pass '" + pass->name + "' has missing images");
      }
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
        src_it->second->image,
        vk::ImageLayout::eTransferSrcOptimal,
        dst_it->second->image,
        vk::ImageLayout::eTransferDstOptimal,
        region
      );
    } else {
      // Active render area defaults to the full pass extent; passes writing
      // SWAPCHAIN_ID in an external frame clamp to the target's sub-rect.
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
          SWAPCHAIN_ID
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
        table,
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
      active_initialized.insert(id);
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

  this->current_image_states_ = std::move(plan.next_image_states);
  this->current_buffer_states_ = std::move(plan.next_buffer_states);
  this->swapchain_states_ = std::move(plan.next_swapchain_states);
  this->initialized_images_ = std::move(plan.next_initialized_images);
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

std::vector<RenderGraph::NamedImageEntry> RenderGraph::named_images() const {
  return this->impl_->named_images();
}

Pass* RenderGraph::find_pass(std::string_view name) {
  return this->impl_->find_pass(name);
}

Pass& RenderGraph::add_pass(std::string name) {
  return this->impl_->add_pass(std::move(name));
}

Pass& RenderGraph::add_copy_pass(std::string name, ImageId src, ImageId dst) {
  auto& pass = this->impl_->add_pass(std::move(name));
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

ImageId RenderGraph::import_texture(ImageId id, std::string_view name) {
  if (!name.empty()) {
    this->bind_image(name, id);
  }
  return id;
}

BufferId RenderGraph::add_buffer(std::string_view name, Buffer& buffer) {
  return this->impl_->add_buffer(name, buffer);
}

void RenderGraph::bind_image(std::string_view name, ImageId id) {
  this->impl_->bind_image(name, id);
}

std::optional<ImageId> RenderGraph::find_image(std::string_view name) const {
  return this->impl_->find_image(name);
}

void RenderGraph::bind_buffer(std::string_view name, BufferId id) {
  this->impl_->bind_buffer(name, id);
}

std::optional<BufferId> RenderGraph::find_buffer(std::string_view name) const {
  return this->impl_->find_buffer(name);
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

std::string RenderGraph::describe(ImageId id) const {
  return this->impl_->describe(id);
}

} // namespace hierro

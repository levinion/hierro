#include "hierro/renderer/render_graph.hpp"
#include "hierro/renderer/format.hpp"
#include "hierro/types.hpp"
#include <spdlog/spdlog.h>

#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/device.hpp"
#include "hierro/status.hpp"

namespace hierro {

std::unique_ptr<RenderGraph> RenderGraph::init(Renderer* renderer_) {
  return std::make_unique<RenderGraph>(renderer_);
}

Pass& RenderGraph::add_pass(std::string name) {
  auto pass = Pass::init(std::move(name));
  pass->renderer = this->renderer;
  this->passes.emplace_back(std::move(pass));
  return *this->passes.back();
}

ImageId RenderGraph::add_texture(vk::ImageCreateInfo info) {
  ImageId id { this->next_image_id++ };
  this->image_infos[id] = info;
  return id;
}

ImageId RenderGraph::add_color_target(Format format) {
  return this->add_color_target(format, this->renderer->msaa_samples);
}

ImageId
RenderGraph::add_color_target(Format format, Samples samples) {
  vk::Format vk_fmt = to_vk(format);
  if (vk_fmt == vk::Format::eUndefined) {
    vk_fmt = this->renderer->swapchain->surface_format.format;
  }
  auto info = vk::ImageCreateInfo()
                .setImageType(vk::ImageType::e2D)
                .setExtent(
                  { this->renderer->swapchain->extent.width,
                    this->renderer->swapchain->extent.height,
                    1 }
                )
                .setMipLevels(1)
                .setFormat(vk_fmt)
                .setTiling(vk::ImageTiling::eOptimal)
                .setUsage(
                  vk::ImageUsageFlagBits::eColorAttachment
                  | vk::ImageUsageFlagBits::eSampled
                )
                .setArrayLayers(1)
                .setSamples(to_vk(samples))
                .setSharingMode(vk::SharingMode::eExclusive)
                .setInitialLayout(vk::ImageLayout::eUndefined);
  return this->add_texture(info);
}

ImageId RenderGraph::add_depth_target(Format format) {
  return this->add_depth_target(format, this->renderer->msaa_samples);
}

ImageId
RenderGraph::add_depth_target(Format format, Samples samples) {
  vk::Format vk_fmt = to_vk(format);
  auto info = vk::ImageCreateInfo()
                .setImageType(vk::ImageType::e2D)
                .setExtent(
                  { this->renderer->swapchain->extent.width,
                    this->renderer->swapchain->extent.height,
                    1 }
                )
                .setMipLevels(1)
                .setFormat(vk_fmt)
                .setTiling(vk::ImageTiling::eOptimal)
                .setUsage(vk::ImageUsageFlagBits::eDepthStencilAttachment)
                .setArrayLayers(1)
                .setSamples(to_vk(samples))
                .setSharingMode(vk::SharingMode::eExclusive)
                .setInitialLayout(vk::ImageLayout::eUndefined);
  return this->add_texture(info);
}

namespace {
  bool is_write_access(vk::AccessFlags2 a) {
    return (
             a
             & (vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eDepthStencilAttachmentWrite | vk::AccessFlagBits2::eShaderWrite | vk::AccessFlagBits2::eTransferWrite)
           )
      != vk::AccessFlagBits2::eNone;
  }

  bool is_read_access(vk::AccessFlags2 a) {
    return (
             a
             & (vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eTransferRead | vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentRead)
           )
      != vk::AccessFlagBits2::eNone;
  }
} // namespace

absl::Status RenderGraph::compile() {
  if (this->passes.empty()) {
    return absl::OkStatus();
  }
  this->compiled_passes.clear();
  this->compiled_passes.reserve(this->passes.size());
  for (auto& [id, info] : this->image_infos) {
    if (!this->current_image_states.contains(id)) {
      this->current_image_states[id] = {};
    }
  }
  if (!this->current_image_states.contains(SWAPCHAIN_ID)) {
    this->current_image_states[SWAPCHAIN_ID] = {};
  }

  for (auto& pass : this->passes) {
    pass->image_barriers.clear();
    std::unordered_map<ImageId, ImageTracingState> exp_img;

    for (auto id : pass->image_reads) {
      if (this->image_infos.contains(id) || id == SWAPCHAIN_ID) {
        exp_img[id] = { vk::PipelineStageFlagBits2::eFragmentShader,
                        vk::AccessFlagBits2::eShaderRead,
                        vk::ImageLayout::eGeneral };
      } else {
        return absl::InternalError(
          std::format("Resource {} read without registering", id.id)
        );
      }
    }
    for (auto id : pass->image_writes) {
      if (this->image_infos.contains(id)) {
        auto& info = this->image_infos[id];
        bool is_depth = is_depth_vk_format(info.format);
        if (is_depth) {
          exp_img[id] = { vk::PipelineStageFlagBits2::eEarlyFragmentTests
                            | vk::PipelineStageFlagBits2::eLateFragmentTests,
                          vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                          vk::ImageLayout::eGeneral };
        } else {
          exp_img[id] = { vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::AccessFlagBits2::eColorAttachmentWrite,
                          vk::ImageLayout::eGeneral };
        }
      } else if (id == SWAPCHAIN_ID) {
        exp_img[id] = { vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::AccessFlagBits2::eColorAttachmentWrite,
                        vk::ImageLayout::eGeneral };
      } else {
        return absl::InternalError(
          std::format("Resource {} write without registering", id.id)
        );
      }
    }
    for (auto& [id, info] : this->image_infos) {
      auto itc = this->current_image_states.find(id);
      if (itc == this->current_image_states.end()) {
        continue;
      }
      auto ite = exp_img.find(id);
      if (ite == exp_img.end()) {
        continue;
      }
      auto& cur = itc->second;
      auto& exp = ite->second;
      bool RAW = is_write_access(cur.access) && is_read_access(exp.access);
      bool WAR = is_read_access(cur.access) && is_write_access(exp.access);
      bool WAW = is_write_access(cur.access) && is_write_access(exp.access);
      if (cur.layout != exp.layout || RAW || WAR || WAW) {
        bool is_depth = is_depth_vk_format(info.format);
        auto b = vk::ImageMemoryBarrier2()
                   .setSrcStageMask(
                     cur.stage == vk::PipelineStageFlagBits2::eNone
                       ? vk::PipelineStageFlagBits2::eTopOfPipe
                       : cur.stage
                   )
                   .setDstStageMask(exp.stage)
                   .setSrcAccessMask(cur.access)
                   .setDstAccessMask(exp.access)
                   .setOldLayout(cur.layout)
                   .setNewLayout(exp.layout)
                   .setSubresourceRange(
                     { is_depth ? vk::ImageAspectFlagBits::eDepth
                                : vk::ImageAspectFlagBits::eColor,
                       0,
                       1,
                       0,
                       1 }
                   );
        pass->image_barriers.emplace_back(id, b);
        cur = exp;
      }
    }
    if (exp_img.contains(SWAPCHAIN_ID)) {
      (void)this->current_image_states[SWAPCHAIN_ID];
    }
    this->compiled_passes.push_back(pass.get());
  }
  return absl::OkStatus();
}

absl::Status RenderGraph::execute(vk::raii::CommandBuffer& cb, Image* swapchain_image) {
  vk::Extent3D cur_ext { this->renderer->swapchain->extent.width,
                         this->renderer->swapchain->extent.height,
                         1 };
  bool need_recompile = false;
  for (auto& [id, info] : this->image_infos) {
    auto it = this->images.find(id);
    if (it != this->images.end()) {
      bool need_realloc = false;
      std::string reason;
      if (
        info.extent.width != cur_ext.width
        || info.extent.height != cur_ext.height
      ) {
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
      if (it->second->samples != info.samples) {
        reason += std::format(
          "samples {} vs {} ",
          (int)it->second->samples,
          (int)info.samples
        );
        need_realloc = true;
      }
      if (it->second->format != info.format) {
        reason += std::format(
          "format {} vs {} ",
          (int)it->second->format,
          (int)info.format
        );
        need_realloc = true;
      }
      if (need_realloc) {
        spdlog::debug("realloc image {} reason: {}", id.id, reason);
        this->images.erase(it);
        this->current_image_states[id] = {};
        this->renderer->image_desc_cache.erase(id);
        need_recompile = true;
      }
    }
    if (!this->images.contains(id)) {
      if (info.extent.width == 0 || info.extent.height == 0) {
        info.setExtent(cur_ext);
      }
      spdlog::debug(
        "allocating image: {} format {} samples {}",
        id.id,
        (int)info.format,
        (int)info.samples
      );
      ASSIGN_OR_RETURN(this->images[id], Image::init(this->renderer, info));
    }
  }
  std::unordered_map<ImageId, Image*> table;
  table[SWAPCHAIN_ID] = swapchain_image;
  for (auto& [id, img] : this->images) {
    table[id] = img.get();
  }
  if (need_recompile) {
    RETURN_IF_ERROR(this->compile());
  }
  cb.reset();
  cb.begin({});
  this->renderer->descriptor_heap->bind(cb);
  for (auto pass : this->compiled_passes) {
    bool uses_swapchain =
      std::ranges::contains(pass->image_writes, SWAPCHAIN_ID)
      || std::ranges::contains(pass->image_reads, SWAPCHAIN_ID);
    ImageTracingState swap_exp {};
    bool need_swap_exp = false;
    if (uses_swapchain) {
      bool is_write = std::ranges::contains(pass->image_writes, SWAPCHAIN_ID);
      bool is_read = std::ranges::contains(pass->image_reads, SWAPCHAIN_ID);
      if (is_write) {
        swap_exp = { vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                     vk::AccessFlagBits2::eColorAttachmentWrite,
                     vk::ImageLayout::eGeneral };
      } else if (is_read) {
        swap_exp = { vk::PipelineStageFlagBits2::eFragmentShader,
                     vk::AccessFlagBits2::eShaderRead,
                     vk::ImageLayout::eGeneral };
      }
      need_swap_exp = true;
    }
    if (!pass->image_barriers.empty() || need_swap_exp) {
      std::vector<vk::ImageMemoryBarrier2> ib;
      for (auto& [id, b] : pass->image_barriers) {
        auto it = table.find(id);
        if (it == table.end()) {
          return absl::InternalError(
            "missing image for barrier: " + std::to_string(id.id)
          );
        }
        b.setImage(it->second->image);
        ib.push_back(b);
      }
      if (need_swap_exp) {
        auto* sw_img = table[SWAPCHAIN_ID];
        auto& cur = this->swapchain_states[sw_img->image];
        bool RAW =
          is_write_access(cur.access) && is_read_access(swap_exp.access);
        bool WAR =
          is_read_access(cur.access) && is_write_access(swap_exp.access);
        bool WAW =
          is_write_access(cur.access) && is_write_access(swap_exp.access);
        if (cur.layout != swap_exp.layout || RAW || WAR || WAW) {
          auto b = vk::ImageMemoryBarrier2()
                     .setImage(sw_img->image)
                     .setSrcStageMask(
                       cur.stage == vk::PipelineStageFlagBits2::eNone
                         ? vk::PipelineStageFlagBits2::eColorAttachmentOutput
                         : cur.stage
                     )
                     .setDstStageMask(swap_exp.stage)
                     .setSrcAccessMask(cur.access)
                     .setDstAccessMask(swap_exp.access)
                     .setOldLayout(cur.layout)
                     .setNewLayout(swap_exp.layout)
                     .setSubresourceRange(
                       { vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 }
                     );
          ib.push_back(b);
          cur = swap_exp;
        }
      }
      vk::DependencyInfo di {};
      di.setImageMemoryBarriers(ib);
      cb.pipelineBarrier2(di);
    }
    {
      RenderContext rctx(
        cb,
        this->renderer,
        pass,
        this->renderer->swapchain->extent,
        table
      );
      auto info_res = pass->build_rendering_info(rctx);
      if (!info_res.ok()) {
        return info_res.status();
      }
      auto info = std::move(*info_res);
      cb.beginRendering(info);
      cb.setViewport(
        0,
        vk::Viewport(
          0,
          0,
          float(this->renderer->swapchain->extent.width),
          float(this->renderer->swapchain->extent.height),
          0,
          1
        )
      );
      cb.setScissor(0, vk::Rect2D({ 0, 0 }, this->renderer->swapchain->extent));
      if (pass->pipeline) {
        RETURN_IF_ERROR(rctx.bind_pipeline(pass->pipeline));
      }
      RETURN_IF_ERROR(pass->ctx_callback(rctx));
      cb.endRendering();
    }
  }
  auto* sw = table[SWAPCHAIN_ID];
  {
    auto& cur = this->swapchain_states[sw->image];
    ImageTracingState exp_present { vk::PipelineStageFlagBits2::eBottomOfPipe,
                                    vk::AccessFlagBits2::eNone,
                                    vk::ImageLayout::ePresentSrcKHR };
    if (
      cur.layout != exp_present.layout || cur.stage != exp_present.stage
      || cur.access != exp_present.access
    ) {
      auto b =
        vk::ImageMemoryBarrier2()
          .setImage(sw->image)
          .setSrcStageMask(
            cur.stage == vk::PipelineStageFlagBits2::eNone
              ? vk::PipelineStageFlagBits2::eTopOfPipe
              : cur.stage
          )
          .setDstStageMask(exp_present.stage)
          .setSrcAccessMask(cur.access)
          .setDstAccessMask(exp_present.access)
          .setOldLayout(cur.layout)
          .setNewLayout(exp_present.layout)
          .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
      cb.pipelineBarrier2(vk::DependencyInfo {}.setImageMemoryBarriers(b));
    }
    cur = exp_present;
    this->current_image_states[SWAPCHAIN_ID] = exp_present;
  }
  cb.end();
  return absl::OkStatus();
}

} // namespace hierro

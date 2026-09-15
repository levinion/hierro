#include "hierro/renderer/render_graph.hpp"
#include "hierro/renderer/format.hpp"
#include "hierro/renderer/texture.hpp"
#include "hierro/types.hpp"
#include <algorithm>
#include <format>
#include <spdlog/spdlog.h>
#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/device.hpp"
#include "hierro/status.hpp"
#include "renderer/vk_result.hpp"

namespace hierro {

std::unique_ptr<RenderGraph> RenderGraph::init(Renderer& renderer_) {
  return std::make_unique<RenderGraph>(renderer_);
}

bool RenderGraph::is_initialized(ImageId id) const {
  return this->initialized_images_.contains(id);
}

Pass& RenderGraph::add_pass(std::string name) {
  auto pass = Pass::init(std::move(name));
  pass->renderer_ = this->renderer_;
  this->passes_.emplace_back(std::move(pass));
  return *this->passes_.back();
}

RenderGraph::RegisteredImage* RenderGraph::find(ImageId id) {
  auto it = this->registered_.find(id);
  return it == this->registered_.end() ? nullptr : &it->second;
}

const RenderGraph::RegisteredImage* RenderGraph::find(ImageId id) const {
  auto it = this->registered_.find(id);
  return it == this->registered_.end() ? nullptr : &it->second;
}

Image* RenderGraph::image_of(ImageId id) {
  auto* entry = this->find(id);
  if (!entry) {
    return nullptr;
  }
  return entry->borrowed ? entry->borrowed : entry->owned.get();
}

std::string RenderGraph::describe(ImageId id) const {
  if (id == SWAPCHAIN_ID) {
    return "swapchain";
  }
  auto* entry = this->find(id);
  if (!entry) {
    return "image" + std::to_string(id.id);
  }
  return entry->name + "(id=" + std::to_string(id.id) + ")";
}

ImageId RenderGraph::register_owned(vk::ImageCreateInfo info) {
  ImageId id { this->next_image_id_++ };
  RegisteredImage entry;
  entry.name = "target" + std::to_string(id.id);
  entry.info = info;
  this->registered_.emplace(id, std::move(entry));
  return id;
}

ImageId RenderGraph::add_texture(std::string_view name, Texture& texture) {
  ImageId id { this->next_image_id_++ };
  RegisteredImage entry;
  entry.name = std::string(name);
  entry.info = vk::ImageCreateInfo().setFormat(texture.image->format);
  entry.borrowed = texture.image.get();
  entry.texture = &texture;
  this->registered_.emplace(id, std::move(entry));
  return id;
}

ImageId RenderGraph::add_target(vk::Format vk_fmt, vk::ImageUsageFlags usage) {
  hierro::Extent2D ext = this->renderer_->get_extent();
  return this->register_owned(
    vk::ImageCreateInfo()
      .setImageType(vk::ImageType::e2D)
      .setExtent({ ext.width, ext.height, 1 })
      .setMipLevels(1)
      .setFormat(vk_fmt)
      .setTiling(vk::ImageTiling::eOptimal)
      .setUsage(usage)
      .setArrayLayers(1)
      .setSamples(vk::SampleCountFlagBits::e1)
      .setSharingMode(vk::SharingMode::eExclusive)
      .setInitialLayout(vk::ImageLayout::eUndefined)
  );
}

ImageId RenderGraph::add_color_target(Format format) {
  vk::Format vk_fmt = to_vk(format);
  if (vk_fmt == vk::Format::eUndefined) {
    vk_fmt = this->renderer_->get_color_format();
  }
  return this->add_target(
    vk_fmt,
    vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled
      | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst
  );
}

ImageId RenderGraph::add_storage_target(Format format) {
  vk::Format vk_fmt = to_vk(format);
  if (vk_fmt == vk::Format::eUndefined) {
    vk_fmt = vk::Format::eR16G16B16A16Sfloat;
  }
  return this->add_target(
    vk_fmt,
    vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled
      | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst
  );
}

ImageId RenderGraph::add_storage_target(Format format, hierro::Extent2D extent) {
  if (extent.width == 0 || extent.height == 0) {
    return this->add_storage_target(format);
  }
  vk::Format vk_fmt = to_vk(format);
  if (vk_fmt == vk::Format::eUndefined) {
    vk_fmt = vk::Format::eR16G16B16A16Sfloat;
  }
  ImageId id = this->register_owned(
    vk::ImageCreateInfo()
      .setImageType(vk::ImageType::e2D)
      .setExtent({ extent.width, extent.height, 1 })
      .setMipLevels(1)
      .setFormat(vk_fmt)
      .setTiling(vk::ImageTiling::eOptimal)
      .setUsage(
        vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled
        | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst
      )
      .setArrayLayers(1)
      .setSamples(vk::SampleCountFlagBits::e1)
      .setSharingMode(vk::SharingMode::eExclusive)
      .setInitialLayout(vk::ImageLayout::eUndefined)
  );
  this->registered_.at(id).fixed_extent = true;
  return id;
}

ImageId RenderGraph::add_depth_target(Format format) {
  return this->add_target(
    to_vk(format),
    vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled
  );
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

std::optional<vk::ImageMemoryBarrier2> RenderGraph::transition_barrier(
  const ImageTracingState& cur,
  const ImageTracingState& exp,
  vk::Image image,
  vk::ImageAspectFlags aspect,
  vk::PipelineStageFlags2 fallback_src_stage
) {
  bool RAW = is_write_access(cur.access) && is_read_access(exp.access);
  bool WAR = is_read_access(cur.access) && is_write_access(exp.access);
  bool WAW = is_write_access(cur.access) && is_write_access(exp.access);
  if (cur.layout == exp.layout && !RAW && !WAR && !WAW) {
    return std::nullopt;
  }
  return vk::ImageMemoryBarrier2()
    .setImage(image)
    .setSrcStageMask(
      cur.stage == vk::PipelineStageFlagBits2::eNone ? fallback_src_stage : cur.stage
    )
    .setDstStageMask(exp.stage)
    .setSrcAccessMask(cur.access)
    .setDstAccessMask(exp.access)
    .setOldLayout(cur.layout)
    .setNewLayout(exp.layout)
    .setSubresourceRange({ aspect, 0, 1, 0, 1 });
}

hierro::Status RenderGraph::compile() {
  if (this->passes_.empty()) {
    return hierro::Ok();
  }
  this->compiled_passes_.clear();
  this->compiled_passes_.reserve(this->passes_.size());
  for (auto& [id, entry] : this->registered_) {
    if (!this->current_image_states_.contains(id)) {
      this->current_image_states_[id] = {};
    }
  }
  for (auto& pass : this->passes_) {
    pass->image_barriers_.clear();
    std::unordered_map<ImageId, ImageTracingState> exp_img;

    // Compute passes can't touch SWAPCHAIN_ID (no storage usage, no present).
    if (pass->is_compute_) {
      auto uses_swap = std::ranges::contains(pass->image_reads_, SWAPCHAIN_ID)
        || std::ranges::contains(pass->image_writes_, SWAPCHAIN_ID);
      if (uses_swap) {
        return hierro::InvalidArgument(
          "pass '" + pass->name + "' is compute but touches SWAPCHAIN_ID"
        );
      }
    }
    vk::PipelineStageFlags2 read_stage = pass->is_compute_
      ? vk::PipelineStageFlagBits2::eComputeShader
      : vk::PipelineStageFlagBits2::eFragmentShader;

    for (auto id : pass->image_reads_) {
      if (this->registered_.contains(id) || id == SWAPCHAIN_ID) {
        exp_img[id] = { read_stage, vk::AccessFlagBits2::eShaderRead, vk::ImageLayout::eGeneral };
      } else {
        return hierro::InvalidArgument(
          "pass '" + pass->name + "' reads " + this->describe(id) + " which was not registered"
        );
      }
    }
    for (auto id : pass->image_writes_) {
      if (auto* entry = this->find(id)) {
        if (entry->borrowed) {
          return hierro::InvalidArgument(
            "pass '" + pass->name + "' writes '" + entry->name + "' (imported, read-only)"
          );
        }
        bool is_depth = is_depth_vk_format(entry->info.format);
        if (is_depth) {
          exp_img[id] = { vk::PipelineStageFlagBits2::eEarlyFragmentTests
                            | vk::PipelineStageFlagBits2::eLateFragmentTests,
                          vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                          vk::ImageLayout::eGeneral };
        } else if (pass->is_compute_) {
          exp_img[id] = { vk::PipelineStageFlagBits2::eComputeShader,
                          vk::AccessFlagBits2::eShaderWrite,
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
        return hierro::InvalidArgument(
          "pass '" + pass->name + "' writes " + this->describe(id) + " which was not registered"
        );
      }
    }
    for (auto& [id, entry] : this->registered_) {
      auto itc = this->current_image_states_.find(id);
      if (itc == this->current_image_states_.end()) {
        continue;
      }
      auto ite = exp_img.find(id);
      if (ite == exp_img.end()) {
        continue;
      }
      vk::Format format = entry.borrowed ? entry.borrowed->format : entry.info.format;
      bool is_depth = is_depth_vk_format(format);
      auto aspect = is_depth ? vk::ImageAspectFlagBits::eDepth : vk::ImageAspectFlagBits::eColor;
      auto& cur = itc->second;
      auto& exp = ite->second;
      if (
        auto b =
          transition_barrier(cur, exp, vk::Image {}, aspect, vk::PipelineStageFlagBits2::eTopOfPipe)
      ) {
        pass->image_barriers_.emplace_back(id, *b);
        cur = exp;
      }
    }
    // NB: SWAPCHAIN_ID barriers live in execute() via swapchain_states_
    // (keyed by vk::Image); nothing to record here.
    this->compiled_passes_.push_back(pass.get());
  }
  return hierro::Ok();
}

hierro::Status RenderGraph::execute(vk::raii::CommandBuffer& cb, Image* swapchain_image) {
  hierro::Extent2D ext = this->renderer_->get_extent();
  vk::Extent3D cur_ext { ext.width, ext.height, 1 };
  for (auto& [id, entry] : this->registered_) {
    if (entry.borrowed) {
      continue; // imported textures are never reallocated or initialized here
    }
    auto& info = entry.info;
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
      if (entry.owned->format != info.format) {
        reason += std::format("format {} vs {} ", (int)entry.owned->format, (int)info.format);
        need_realloc = true;
      }
      if (need_realloc) {
        spdlog::debug("realloc {} reason: {}", this->describe(id), reason);
        entry.owned.reset();
        this->current_image_states_[id] = {};
        this->initialized_images_.erase(id);
        this->renderer_->invalidate_desc(id);
      }
    }
    if (!entry.owned) {
      if (!entry.fixed_extent && (info.extent.width == 0 || info.extent.height == 0)) {
        info.setExtent(cur_ext);
      }
      spdlog::debug("allocating {} format {}", this->describe(id), (int)info.format);
      ASSIGN_OR_RETURN(entry.owned, Image::init(*this->renderer_, info));
      this->renderer_->device->set_name(entry.owned->image, "rt:" + entry.name);
      this->renderer_->device->set_name(*entry.owned->image_view, "rt:" + entry.name + ".view");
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
  // One compile per frame, after the realloc loop reset per-image states.
  RETURN_IF_ERROR(this->compile());
  VK_RETURN_IF_ERROR(cb.reset());
  VK_RETURN_IF_ERROR(cb.begin({}));
  this->renderer_->descriptor_heap->bind(cb);
  for (auto pass : this->compiled_passes_) {
    bool uses_swapchain = std::ranges::contains(pass->image_writes_, SWAPCHAIN_ID)
      || std::ranges::contains(pass->image_reads_, SWAPCHAIN_ID);
    if (uses_swapchain && !swapchain_image) {
      return hierro::FailedPrecondition(
        "pass '" + pass->name
        + "' writes/reads SWAPCHAIN_ID but renderer is headless "
          "(no swapchain image). Render to a normal ImageId instead."
      );
    }
    ImageTracingState swap_exp {};
    bool need_swap_exp = false;
    if (uses_swapchain) {
      bool is_write = std::ranges::contains(pass->image_writes_, SWAPCHAIN_ID);
      bool is_read = std::ranges::contains(pass->image_reads_, SWAPCHAIN_ID);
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
    if (!pass->image_barriers_.empty() || need_swap_exp) {
      std::vector<vk::ImageMemoryBarrier2> ib;
      for (auto& [id, b] : pass->image_barriers_) {
        auto it = table.find(id);
        if (it == table.end()) {
          return hierro::Internal("missing image for barrier: " + this->describe(id));
        }
        b.setImage(it->second->image);
        ib.push_back(b);
      }
      if (need_swap_exp) {
        auto* sw_img = table[SWAPCHAIN_ID];
        auto& cur = this->swapchain_states_[sw_img->image];
        if (
          auto b = transition_barrier(
            cur,
            swap_exp,
            sw_img->image,
            vk::ImageAspectFlagBits::eColor,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput
          )
        ) {
          ib.push_back(*b);
          cur = swap_exp;
        }
      }
      vk::DependencyInfo di {};
      di.setImageMemoryBarriers(ib);
      cb.pipelineBarrier2(di);
    }
    {
      RenderContext rctx(cb, *this->renderer_, ext, table);
      if (pass->is_compute_) {
        if (pass->pipeline) {
          RETURN_IF_ERROR(rctx.bind_pipeline(pass->pipeline));
        }
        // Clear-only passes may omit on_execute().
        if (pass->ctx_callback_) {
          RETURN_IF_ERROR(pass->ctx_callback_(rctx));
        }
        this->mark_initialized(pass);
        continue;
      }
      auto info_res = pass->build_rendering_info(rctx);
      if (!info_res.has_value()) {
        return std::unexpected(info_res.error());
      }
      auto info = std::move(*info_res);
      cb.beginRendering(info);
      cb.setViewport(0, vk::Viewport(0, 0, float(ext.width), float(ext.height), 0, 1));
      cb.setScissor(0, vk::Rect2D({ 0, 0 }, vk::Extent2D { ext.width, ext.height }));
      if (pass->pipeline) {
        RETURN_IF_ERROR(rctx.bind_pipeline(pass->pipeline));
      }
      if (pass->ctx_callback_) {
        RETURN_IF_ERROR(pass->ctx_callback_(rctx));
      }
      cb.endRendering();
      this->mark_initialized(pass);
    }
  }
  if (!swapchain_image) {
    VK_RETURN_IF_ERROR(cb.end());
    return hierro::Ok();
  }
  auto* sw = table[SWAPCHAIN_ID];
  {
    auto& cur = this->swapchain_states_[sw->image];
    ImageTracingState exp_present { vk::PipelineStageFlagBits2::eBottomOfPipe,
                                    vk::AccessFlagBits2::eNone,
                                    vk::ImageLayout::ePresentSrcKHR };
    if (
      auto b = transition_barrier(
        cur,
        exp_present,
        sw->image,
        vk::ImageAspectFlagBits::eColor,
        vk::PipelineStageFlagBits2::eTopOfPipe
      )
    ) {
      cb.pipelineBarrier2(vk::DependencyInfo {}.setImageMemoryBarriers(*b));
    }
    cur = exp_present;
  }
  VK_RETURN_IF_ERROR(cb.end());
  return hierro::Ok();
}

} // namespace hierro

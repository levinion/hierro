#include "hierro/renderer/render_graph.hpp"
#include <spdlog/spdlog.h>
#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/device.hpp"
#include "hierro/status.hpp"

namespace hierro {

std::unique_ptr<RenderGraph> RenderGraph::init(Renderer* renderer) {
  return std::make_unique<RenderGraph>(renderer);
}

Pass* RenderGraph::add_pass(std::string&& name) {
  auto pass = Pass::init(name);
  passes.emplace_back(std::move(pass));
  return passes.back().get();
}

ImageId RenderGraph::add_texture(vk::ImageCreateInfo info) {
  ImageId id { next_image_id++ };
  image_infos[id] = info;
  return id;
}

BufferId RenderGraph::add_buffer(vk::BufferCreateInfo info) {
  BufferId id { next_buffer_id++ };
  buffer_infos[id] = info;
  return id;
}

ImageId RenderGraph::add_color_target(
  vk::Format format,
  vk::SampleCountFlagBits samples
) {
  if (format == vk::Format::eUndefined)
    format = renderer->swapchain->surface_format.format;
  auto info = vk::ImageCreateInfo()
                .setImageType(vk::ImageType::e2D)
                .setExtent(
                  { renderer->swapchain->extent.width,
                    renderer->swapchain->extent.height,
                    1 }
                )
                .setMipLevels(1)
                .setFormat(format)
                .setTiling(vk::ImageTiling::eOptimal)
                .setUsage(
                  vk::ImageUsageFlagBits::eColorAttachment
                  | vk::ImageUsageFlagBits::eSampled
                )
                .setArrayLayers(1)
                .setSamples(samples)
                .setSharingMode(vk::SharingMode::eExclusive)
                .setInitialLayout(vk::ImageLayout::eUndefined);
  return add_texture(info);
}

ImageId RenderGraph::add_depth_target(
  vk::Format format,
  vk::SampleCountFlagBits samples
) {
  if (samples == vk::SampleCountFlagBits::e1)
    samples = renderer->msaa_samples;
  auto info = vk::ImageCreateInfo()
                .setImageType(vk::ImageType::e2D)
                .setExtent(
                  { renderer->swapchain->extent.width,
                    renderer->swapchain->extent.height,
                    1 }
                )
                .setMipLevels(1)
                .setFormat(format)
                .setTiling(vk::ImageTiling::eOptimal)
                .setUsage(vk::ImageUsageFlagBits::eDepthStencilAttachment)
                .setArrayLayers(1)
                .setSamples(samples)
                .setSharingMode(vk::SharingMode::eExclusive)
                .setInitialLayout(vk::ImageLayout::eUndefined);
  return add_texture(info);
}

bool RenderGraph::has_image(ImageId id) const {
  return image_infos.contains(id) || id == SWAPCHAIN_ID;
}

void RenderGraph::clear() {
  passes.clear();
  compiled_passes.clear();
  image_infos.clear();
  buffer_infos.clear();
}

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

absl::Status RenderGraph::compile() {
  if (passes.empty())
    return absl::OkStatus();
  compiled_passes.clear();
  compiled_passes.reserve(passes.size());
  for (auto& [id, info] : image_infos)
    if (!current_image_states.contains(id))
      current_image_states[id] = {};
  if (!current_image_states.contains(SWAPCHAIN_ID))
    current_image_states[SWAPCHAIN_ID] = {};

  for (auto& pass : passes) {
    pass->barriers.reset();
    std::unordered_map<ImageId, ImageTracingState> exp_img;
    std::unordered_map<BufferId, vk::BufferMemoryBarrier2> exp_buf;

    for (auto id : pass->image_reads) {
      if (image_infos.contains(id) || id == SWAPCHAIN_ID) {
        exp_img[id] = { vk::PipelineStageFlagBits2::eFragmentShader,
                        vk::AccessFlagBits2::eShaderRead,
                        vk::ImageLayout::eGeneral };
      } else {
        return absl::InternalError(
          std::format("Resource {} read without registering", id.id)
        );
      }
    }
    for (auto id : pass->buffer_reads) {
      // TODO buffers
    }
    for (auto id : pass->image_writes) {
      if (image_infos.contains(id)) {
        auto& info = image_infos[id];
        bool is_depth = info.format == vk::Format::eD32Sfloat
          || info.format == vk::Format::eD16Unorm
          || info.format == vk::Format::eD32SfloatS8Uint;
        if (is_depth)
          exp_img[id] = { vk::PipelineStageFlagBits2::eEarlyFragmentTests
                            | vk::PipelineStageFlagBits2::eLateFragmentTests,
                          vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                          vk::ImageLayout::eGeneral };
        else
          exp_img[id] = { vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::AccessFlagBits2::eColorAttachmentWrite,
                          vk::ImageLayout::eGeneral };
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
    for (auto& [id, info] : image_infos) {
      auto itc = current_image_states.find(id);
      if (itc == current_image_states.end())
        continue;
      auto ite = exp_img.find(id);
      if (ite == exp_img.end())
        continue;
      auto& cur = itc->second;
      auto& exp = ite->second;
      bool RAW = is_write_access(cur.access) && is_read_access(exp.access);
      bool WAR = is_read_access(cur.access) && is_write_access(exp.access);
      bool WAW = is_write_access(cur.access) && is_write_access(exp.access);
      if (cur.layout != exp.layout || RAW || WAR || WAW) {
        bool is_depth = info.format == vk::Format::eD32Sfloat
          || info.format == vk::Format::eD16Unorm
          || info.format == vk::Format::eD32SfloatS8Uint;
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
        pass->barriers.image_barriers.emplace_back(id, b);
        cur = exp;
      }
    }
    if (exp_img.contains(SWAPCHAIN_ID)) {
      (void)current_image_states[SWAPCHAIN_ID];
    }
    compiled_passes.push_back(pass.get());
  }
  return absl::OkStatus();
}

absl::Status RenderGraph::execute(vk::raii::CommandBuffer& cb, Context* ctx) {
  vk::Extent3D cur_ext { renderer->swapchain->extent.width,
                         renderer->swapchain->extent.height,
                         1 };
  for (auto& [id, info] : image_infos) {
    auto it = images.find(id);
    if (it != images.end()) {
      if (
        info.extent.width != cur_ext.width
        || info.extent.height != cur_ext.height
      ) {
        info.setExtent(cur_ext);
        images.erase(it);
        current_image_states[id] = {};
      }
    }
    if (!images.contains(id)) {
      if (info.extent.width == 0 || info.extent.height == 0)
        info.setExtent(cur_ext);
      spdlog::info("allocating image: {}", id.id);
      ASSIGN_OR_RETURN(images[id], Image::init(renderer, info));
    }
    ctx->set_image(id, images[id].get());
  }
  for (auto& [id, info] : buffer_infos) {
    if (!buffers.contains(id)) {
      spdlog::info("allocating buffer: {}", id.id);
      ASSIGN_OR_RETURN(buffers[id], Buffer::init(renderer, info));
    }
    ctx->set_buffer(id, buffers[id].get());
  }
  cb.reset();
  cb.begin({});
  renderer->descriptor_heap->bind(cb);
  for (auto pass : compiled_passes) {
    bool uses_swapchain =
      std::ranges::contains(pass->image_writes, SWAPCHAIN_ID)
      || std::ranges::contains(pass->image_reads, SWAPCHAIN_ID);
    ImageTracingState swap_exp {};
    bool need_swap_exp = false;
    if (uses_swapchain) {
      bool is_write = std::ranges::contains(pass->image_writes, SWAPCHAIN_ID);
      bool is_read = std::ranges::contains(pass->image_reads, SWAPCHAIN_ID);
      if (is_write)
        swap_exp = { vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                     vk::AccessFlagBits2::eColorAttachmentWrite,
                     vk::ImageLayout::eGeneral };
      else if (is_read)
        swap_exp = { vk::PipelineStageFlagBits2::eFragmentShader,
                     vk::AccessFlagBits2::eShaderRead,
                     vk::ImageLayout::eGeneral };
      need_swap_exp = true;
    }
    if (
      !pass->barriers.image_barriers.empty()
      || !pass->barriers.buffer_barriers.empty() || need_swap_exp
    ) {
      std::vector<vk::ImageMemoryBarrier2> ib;
      std::vector<vk::BufferMemoryBarrier2> bb;
      for (auto& [id, b] : pass->barriers.image_barriers) {
        ASSIGN_OR_RETURN(auto img, ctx->get_image(id));
        b.setImage(img->image);
        ib.push_back(b);
      }
      if (need_swap_exp) {
        ASSIGN_OR_RETURN(auto sw_img, ctx->get_image(SWAPCHAIN_ID));
        auto& cur = swapchain_states[sw_img->image];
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
                         ? vk::PipelineStageFlagBits2::eTopOfPipe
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
      for (auto& [id, b] : pass->barriers.buffer_barriers) {
        ASSIGN_OR_RETURN(auto buf, ctx->get_buffer(id));
        b.setBuffer(buf->buffer);
        bb.push_back(b);
      }
      vk::DependencyInfo di {};
      di.setImageMemoryBarriers(ib).setBufferMemoryBarriers(bb);
      cb.pipelineBarrier2(di);
    }
    RETURN_IF_ERROR(pass->callback(cb, ctx));
  }
  ASSIGN_OR_RETURN(auto sw, ctx->get_image(SWAPCHAIN_ID));
  {
    auto& cur = swapchain_states[sw->image];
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
    current_image_states[SWAPCHAIN_ID] = exp_present;
  }
  cb.end();
  return absl::OkStatus();
}

} // namespace hierro

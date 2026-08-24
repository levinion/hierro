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
  this->passes.emplace_back(std::move(pass));
  return this->passes.back().get();
}

void RenderGraph::add_texture(
  std::string&& name,
  vk::ImageCreateInfo image_info
) {
  this->image_infos[name] = image_info;
}

void RenderGraph::add_buffer(
  std::string&& name,
  vk::BufferCreateInfo buffer_info
) {
  this->buffer_infos[name] = buffer_info;
}

bool is_write_access(vk::AccessFlags2 access) {
  return (
           access
           & (vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eDepthStencilAttachmentWrite | vk::AccessFlagBits2::eShaderWrite | vk::AccessFlagBits2::eTransferWrite)
         )
    != vk::AccessFlagBits2::eNone;
}

bool is_read_access(vk::AccessFlags2 access) {
  return (
           access
           & (vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eTransferRead | vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentRead)
         )
    != vk::AccessFlagBits2::eNone;
}

absl::Status RenderGraph::compile() {
  if (this->passes.empty())
    return absl::OkStatus();

  this->compiled_passes.clear();
  this->compiled_passes.reserve(this->passes.size());

  std::unordered_map<std::string, vk::BufferMemoryBarrier2>
    current_buffer_states;

  // init persistent states on first use
  for (auto& [name, image_info] : this->image_infos) {
    if (!this->current_image_states.contains(name))
      this->current_image_states[name] = ImageTracingState();
  }
  if (!this->current_image_states.contains("swapchain"))
    this->current_image_states["swapchain"] = ImageTracingState();

  for (auto& pass : this->passes) {
    pass->barriers.reset();

    std::unordered_map<std::string, ImageTracingState> expected_image_states;

    for (auto read : pass->reads) {
      if (this->image_infos.contains(read)) {
        expected_image_states[read] =
          ImageTracingState { vk::PipelineStageFlagBits2::eFragmentShader,
                              vk::AccessFlagBits2::eShaderRead,
                              vk::ImageLayout::eGeneral

          };
      } else if (this->buffer_infos.contains(read)) {
        //TODO: handle buffers
      } else {
        return absl::InternalError(
          std::format("Resource {} is used without registering", read)
        );
      }
    }

    for (auto write : pass->writes) {
      if (this->image_infos.contains(write)) {
        auto& image_info = this->image_infos[write];

        auto is_depth = image_info.format == vk::Format::eD32Sfloat
          || image_info.format == vk::Format::eD16Unorm
          || image_info.format == vk::Format::eD32SfloatS8Uint;

        if (is_depth) {
          expected_image_states[write] = {
            vk::PipelineStageFlagBits2::eEarlyFragmentTests
              | vk::PipelineStageFlagBits2::eLateFragmentTests,
            vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
            vk::ImageLayout::eGeneral
          };
        } else {
          expected_image_states[write] = {
            vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            vk::AccessFlagBits2::eColorAttachmentWrite,
            vk::ImageLayout::eGeneral
          };
        }

      } else if (this->buffer_infos.contains(write)) {
        //TODO: handle buffers
      } else if (write == "swapchain") {
        expected_image_states[write] = {
          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
          vk::AccessFlagBits2::eColorAttachmentWrite,
          vk::ImageLayout::eGeneral
        };
      } else {
        return absl::InternalError(
          std::format("Resource {} is used without registering", write)
        );
      }
    }

    for (auto& [name, image_info] : this->image_infos) {
      auto& current_image_state = this->current_image_states[name];
      // expected may not contain this image (not used in pass), skip
      auto it = expected_image_states.find(name);
      if (it == expected_image_states.end())
        continue;
      auto& expected_image_state = it->second;

      bool is_RAW = is_write_access(current_image_state.access)
        && is_read_access(expected_image_state.access);
      bool is_WAR = is_read_access(current_image_state.access)
        && is_write_access(expected_image_state.access);
      bool is_WAW = is_write_access(current_image_state.access)
        && is_write_access(expected_image_state.access);

      if (
        current_image_state.layout != expected_image_state.layout || is_RAW
        || is_WAR || is_WAW
      ) {
        auto is_depth = image_info.format == vk::Format::eD32Sfloat
          || image_info.format == vk::Format::eD16Unorm
          || image_info.format == vk::Format::eD32SfloatS8Uint;

        auto barrier =
          vk::ImageMemoryBarrier2()
            .setSrcStageMask(
              current_image_state.stage == vk::PipelineStageFlagBits2::eNone
                ? vk::PipelineStageFlagBits2::eTopOfPipe
                : current_image_state.stage
            )
            .setDstStageMask(expected_image_state.stage)
            .setSrcAccessMask(current_image_state.access)
            .setDstAccessMask(expected_image_state.access)
            .setOldLayout(current_image_state.layout)
            .setNewLayout(expected_image_state.layout)
            .setSubresourceRange(
              { is_depth ? vk::ImageAspectFlagBits::eDepth
                         : vk::ImageAspectFlagBits::eColor,
                0,
                1,
                0,
                1 }
            );
        pass->barriers.image_barriers.emplace_back(
          std::make_pair(name, std::move(barrier))
        );
        current_image_state = expected_image_state;
      }
    }
    // handle swapchain specially (not in image_infos)
    if (auto it = expected_image_states.find("swapchain");
        it != expected_image_states.end()) {
      auto& current_image_state = this->current_image_states["swapchain"];
      auto& expected_image_state = it->second;
      bool is_RAW = is_write_access(current_image_state.access)
        && is_read_access(expected_image_state.access);
      bool is_WAR = is_read_access(current_image_state.access)
        && is_write_access(expected_image_state.access);
      bool is_WAW = is_write_access(current_image_state.access)
        && is_write_access(expected_image_state.access);
      if (
        current_image_state.layout != expected_image_state.layout || is_RAW
        || is_WAR || is_WAW
      ) {
        auto barrier =
          vk::ImageMemoryBarrier2()
            .setSrcStageMask(
              current_image_state.stage == vk::PipelineStageFlagBits2::eNone
                ? vk::PipelineStageFlagBits2::eTopOfPipe
                : current_image_state.stage
            )
            .setDstStageMask(expected_image_state.stage)
            .setSrcAccessMask(current_image_state.access)
            .setDstAccessMask(expected_image_state.access)
            .setOldLayout(current_image_state.layout)
            .setNewLayout(expected_image_state.layout)
            .setSubresourceRange(
              { vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 }
            );
        pass->barriers.image_barriers.emplace_back(
          std::make_pair(std::string("swapchain"), std::move(barrier))
        );
        current_image_state = expected_image_state;
      }
    }

    this->compiled_passes.push_back(pass.get());
  }

  return absl::OkStatus();
}

absl::Status
RenderGraph::execute(vk::raii::CommandBuffer& command_buffer, Context* ctx) {
  // create resource
  for (auto& [name, image_info] : this->image_infos) {
    if (!this->images.contains(name)) {
      spdlog::info("allocating image: {}", name);
      ASSIGN_OR_RETURN(
        this->images[name],
        Image::init(this->renderer, image_info)
      );
    }
    ctx->set_image(name, this->images[name].get());
  }
  for (auto& [name, buffer_info] : this->buffer_infos) {
    spdlog::info("allocating buffer: {}", name);
    if (!this->buffers.contains(name)) {
      ASSIGN_OR_RETURN(
        this->buffers[name],
        Buffer::init(this->renderer, buffer_info)
      );
    }
    ctx->set_buffer(name, this->buffers[name].get());
  }

  command_buffer.reset();
  command_buffer.begin({});

  this->renderer->descriptor_heap->bind(command_buffer);

  for (auto pass : this->compiled_passes) {
    if (
      !pass->barriers.image_barriers.empty()
      || !pass->barriers.buffer_barriers.empty()
    ) {
      std::vector<vk::ImageMemoryBarrier2> image_barriers;
      std::vector<vk::BufferMemoryBarrier2> buffer_barriers;
      for (auto& [name, barrier] : pass->barriers.image_barriers) {
        ASSIGN_OR_RETURN(auto image, ctx->get_image(name));
        barrier.setImage(image->image);
        image_barriers.emplace_back(std::move(barrier));
      }
      for (auto& [name, barrier] : pass->barriers.buffer_barriers) {
        ASSIGN_OR_RETURN(auto buffer, ctx->get_buffer(name));
        barrier.setBuffer(buffer->buffer);
        buffer_barriers.emplace_back(std::move(barrier));
      }

      vk::DependencyInfo dep_info {};
      dep_info.setImageMemoryBarriers(image_barriers);
      dep_info.setBufferMemoryBarriers(buffer_barriers);
      command_buffer.pipelineBarrier2(dep_info);
    }
    RETURN_IF_ERROR(pass->callback(command_buffer, ctx));
  }

  ASSIGN_OR_RETURN(auto swapchain_image, ctx->get_image("swapchain"));
  auto barrier =
    vk::ImageMemoryBarrier2()
      .setImage(swapchain_image->image)
      .setSrcStageMask(vk::PipelineStageFlagBits2::eColorAttachmentOutput)
      .setDstStageMask(vk::PipelineStageFlagBits2::eBottomOfPipe)
      .setSrcAccessMask(vk::AccessFlagBits2::eColorAttachmentWrite)
      .setDstAccessMask({})
      .setOldLayout(vk::ImageLayout::eGeneral)
      .setNewLayout(vk::ImageLayout::ePresentSrcKHR)
      .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
  vk::DependencyInfo dep_info {};
  dep_info.setImageMemoryBarriers(barrier);
  command_buffer.pipelineBarrier2(dep_info);
  // update persistent state for next frame: swapchain now in PRESENT
  this->current_image_states["swapchain"] = ImageTracingState {
    vk::PipelineStageFlagBits2::eBottomOfPipe,
    vk::AccessFlagBits2::eNone,
    vk::ImageLayout::ePresentSrcKHR
  };

  command_buffer.end();
  return absl::OkStatus();
}

} // namespace hierro

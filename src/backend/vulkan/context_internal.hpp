#pragma once

#include "backend/vulkan/image.hpp"
#include "hierro/renderer/context.hpp"
#include <unordered_map>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {

class Renderer;

struct RenderContext::Impl {
  vk::raii::CommandBuffer* cmd = nullptr;
  Renderer* renderer = nullptr;
  hierro::Extent2D extent;
  std::unordered_map<ImageId, Image*>* images = nullptr;
};

struct RenderContextInternal {
  static std::unique_ptr<RenderContext> create(
    vk::raii::CommandBuffer& command_buffer,
    Renderer& renderer,
    hierro::Extent2D extent,
    std::unordered_map<ImageId, Image*>& images
  );
  static RenderContext::Impl& get(RenderContext& context);
  static const RenderContext::Impl& get(const RenderContext& context);
  static hierro::StatusOr<Image*> get_image(RenderContext& context, ImageId id);
};

} // namespace hierro

#pragma once

#include "hierro/render/vulkan/canvas/canvas_internal.hpp"
#include <vulkan/vulkan.hpp>

namespace hierro {

class OffscreenCanvasImpl final: public CanvasImpl {
public:
  static hierro::StatusOr<std::unique_ptr<OffscreenCanvasImpl>>
  create(uint32_t width, uint32_t height, hierro::Format format = hierro::Format::eR8G8B8A8Srgb);

  hierro::Extent2D extent() const override;
  vk::Format preferred_format() const override;
  hierro::StatusOr<std::vector<const char*>> instance_extensions() const override;
  hierro::StatusOr<vk::raii::SurfaceKHR>
  create_surface(vk::raii::Instance& instance) const override;
  hierro::Status resize(hierro::Extent2D extent) override;

  bool poll() override {
    return true;
  }

  bool consume_resized() override;

  bool is_minimized() const override {
    return false;
  }

  glm::vec2 content_scale() const override {
    return { 1.f, 1.f };
  }

private:
  OffscreenCanvasImpl(uint32_t width, uint32_t height, hierro::Format format);

  hierro::Extent2D extent_;
  hierro::Format format_;
  bool resized_ = false;
};

} // namespace hierro

#pragma once

#include "hierro/renderer/canvas/canvas.hpp"

namespace hierro {

class OffscreenCanvas final: public Canvas {
public:
  static hierro::StatusOr<std::unique_ptr<OffscreenCanvas>>
  create(uint32_t width, uint32_t height, hierro::Format format = hierro::Format::eR8G8B8A8Srgb);

  hierro::Extent2D extent() const override;
  vk::Format preferred_format() const override;
  hierro::StatusOr<std::vector<const char*>> instance_extensions() const override;
  hierro::StatusOr<vk::raii::SurfaceKHR> create_surface(vk::raii::Instance& instance) override;

private:
  OffscreenCanvas(uint32_t width, uint32_t height, hierro::Format format);

  hierro::Extent2D extent_;
  hierro::Format format_;
};

} // namespace hierro

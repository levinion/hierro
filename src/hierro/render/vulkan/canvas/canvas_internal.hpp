#pragma once

#include <memory>
#include <vector>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/render/canvas.hpp"
#include "hierro/core/status.hpp"

namespace hierro {

class CanvasImpl {
public:
  virtual ~CanvasImpl() = default;

  virtual hierro::Extent2D extent() const = 0;
  virtual bool poll() = 0;
  virtual bool consume_resized() = 0;
  virtual bool is_minimized() const = 0;
  virtual hierro::Status resize(hierro::Extent2D extent);

  virtual void drain_input(InputBatch&) {}

  virtual void set_cursor_locked(bool) {}

  virtual glm::vec2 content_scale() const {
    return { 1.f, 1.f };
  }

  virtual hierro::StatusOr<std::vector<const char*>> instance_extensions() const = 0;
  virtual hierro::StatusOr<vk::raii::SurfaceKHR>
  create_surface(vk::raii::Instance& instance) const = 0;
  virtual vk::Format preferred_format() const = 0;
};

struct Canvas::Impl {
  std::unique_ptr<CanvasImpl> impl;
};

struct CanvasInternal {
  static Canvas::Impl& get(Canvas& canvas);
  static const Canvas::Impl& get(const Canvas& canvas);
  static Canvas::Impl& get(Canvas* canvas);
  static const Canvas::Impl& get(const Canvas* canvas);
};

} // namespace hierro

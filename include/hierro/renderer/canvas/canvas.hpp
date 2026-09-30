#pragma once

// Caller-owned; must outlive the Renderer.

#include "hierro/status.hpp"
#include "hierro/types.hpp"
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace hierro {

struct CanvasSpec;

class Canvas {
public:
  static hierro::StatusOr<std::unique_ptr<Canvas>> create(const CanvasSpec& spec);

  virtual ~Canvas() = default;

  // Windowed size is a hint; headless size is fixed.
  virtual hierro::Extent2D extent() const = 0;

  // Windowed format is negotiated; headless format is exact.
  virtual vk::Format preferred_format() const = 0;

  // Surface extensions for windowed, empty for headless.
  virtual hierro::StatusOr<std::vector<const char*>> instance_extensions() const = 0;

  // Null surface when headless.
  virtual hierro::StatusOr<vk::raii::SurfaceKHR> create_surface(vk::raii::Instance& instance) = 0;

  // Headless always true; callers must bound headless loops.
  virtual bool poll() {
    return true;
  }

  // Windowed only; headless always false.
  virtual bool consume_resized() {
    return false;
  }

  // True while a window has no drawable framebuffer area. Headless canvases never minimize.
  virtual bool is_minimized() const {
    return false;
  }
};

struct CanvasSpec {
  struct Windowed {
    uint32_t width = 800;
    uint32_t height = 600;
    std::string title = "Hierro";
  };

  struct Headless {
    uint32_t width = 800;
    uint32_t height = 600;
    hierro::Format format = hierro::Format::eR8G8B8A8Srgb;
  };

  std::variant<Windowed, Headless> spec = Windowed {};

  static CanvasSpec windowed(uint32_t w = 800, uint32_t h = 600, std::string_view t = "Hierro") {
    return CanvasSpec { Windowed { w, h, std::string(t) } };
  }

  static CanvasSpec
  headless(uint32_t w = 800, uint32_t h = 600, hierro::Format f = hierro::Format::eR8G8B8A8Srgb) {
    return CanvasSpec { Headless { w, h, f } };
  }
};

} // namespace hierro

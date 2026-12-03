#pragma once

#include "hierro/core/input.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <string_view>
#include <variant>

namespace hierro {

struct CanvasSpec;

// Backend-independent presentation target.
class Canvas {
public:
  static hierro::StatusOr<std::unique_ptr<Canvas>> create(const CanvasSpec& spec);

  ~Canvas();
  Canvas(const Canvas&) = delete;
  Canvas& operator=(const Canvas&) = delete;
  Canvas(Canvas&&) noexcept;
  Canvas& operator=(Canvas&&) noexcept;

  hierro::Extent2D extent() const;
  bool poll();
  bool consume_resized();
  bool is_minimized() const;
  // Headless canvases only; useful for deterministic resize tests.
  hierro::Status resize(hierro::Extent2D extent);
  // Moves pending platform input events into the batch.
  void drain_input(InputBatch& out);
  void set_cursor_locked(bool locked);
  glm::vec2 content_scale() const;

private:
  friend struct CanvasInternal;
  struct Impl;
  Canvas();
  std::unique_ptr<Impl> impl_;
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

  static CanvasSpec
  offscreen(uint32_t w = 800, uint32_t h = 600, hierro::Format f = hierro::Format::eR8G8B8A8Srgb) {
    return headless(w, h, f);
  }
};

} // namespace hierro

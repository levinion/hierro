#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/renderer/canvas.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/resource_manager.hpp"
#include <cstdint>
#include <memory>
#include <string_view>

namespace hierro {

struct WindowResized {
  uint32_t width = 0;
  uint32_t height = 0;
};

// Single resource so renderer always tears down before canvas.
struct RenderDevice {
  std::unique_ptr<Canvas> canvas;
  std::unique_ptr<Renderer> renderer;
  Extent2D last_extent {};

  Canvas& get_canvas() {
    return *this->canvas;
  }

  Renderer& get_renderer() {
    return *this->renderer;
  }

  RenderGraph& graph() {
    return this->renderer->graph();
  }

  ResourceManager& resources() {
    return this->renderer->resources();
  }
};

class RenderPlugin final: public Plugin {
public:
  explicit RenderPlugin(CanvasSpec spec = CanvasSpec::windowed());

  std::string_view name() const override;
  hierro::Status build(App& app) override;

private:
  CanvasSpec spec_;
};

} // namespace hierro

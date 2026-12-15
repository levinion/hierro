#pragma once

#include "hierro/render/renderer.hpp"
#include "hierro/render/resource_manager.hpp"
#include <memory>

namespace hierro {

struct RenderDevice {
  std::unique_ptr<Renderer> renderer;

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

} // namespace hierro

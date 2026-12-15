#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/render/renderer.hpp"
#include "hierro/render/resource_manager.hpp"
#include "hierro/render/texture_asset.hpp"
#include <cstdint>
#include <memory>
#include <string_view>

namespace hierro {

struct RenderConfig {
  uint32_t width = 800;
  uint32_t height = 600;
  Format headless_format = Format::eR8G8B8A8Srgb;
  // When true, the host drives frames itself (external targets/interop) and
  // RenderPlugin does not register the automatic Stage::Render submit system.
  bool external_frame_driver = false;
};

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

class RenderPlugin final: public Plugin {
public:
  explicit RenderPlugin(RenderConfig config = {});

  std::string_view name() const override;
  std::vector<PluginId> after_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  RenderConfig config_;
};

} // namespace hierro

#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/render/app/render_device.hpp"
#include "hierro/render/app/render_targets.hpp"
#include "hierro/render/app/texture_asset.hpp"
#include <cstdint>
#include <memory>
#include <string_view>

namespace hierro {

namespace render_startup_sets {
  struct Prepare {};      // shadows, light culling, secondary camera
  struct MainRenderer {}; // forward / deferred / raytrace main pass
  struct PostMain {};     // skybox, gtao, hiz, occlusion culling, materials
  struct PostProcess {};  // post process / bloom / tonemap
  struct Ui {};           // ui overlay & backdrop blur
} // namespace render_startup_sets

struct RenderConfig {
  uint32_t width = 800;
  uint32_t height = 600;
  Format headless_format = Format::eR8G8B8A8Srgb;
  // When true, the host drives frames itself (external targets/interop) and
  // RenderPlugin does not register the automatic Stage::Render submit system.
  bool external_frame_driver = false;
  float headless_content_scale = 1.f;
};

class RenderPlugin final: public Plugin {
public:
  explicit RenderPlugin(RenderConfig config = {});

  std::string_view name() const override;
  std::vector<PluginId> after_plugins() const override;
  hierro::Status build(App& app) override;

private:
  RenderConfig config_;
};

} // namespace hierro

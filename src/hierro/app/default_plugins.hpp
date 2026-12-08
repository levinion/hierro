#pragma once

#include "hierro/core/log.hpp"
#include "hierro/core/plugin_group.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/window/window.hpp"
#include <cstdint>
#include <string_view>
#include <utility>

namespace hierro {

enum class MainRendererMode : uint8_t { Forward, Deferred, RayTrace };
enum class AntiAliasingMode : uint8_t { None, Msaa4x, Taa };
enum class OcclusionCullingMode : uint8_t { None = 0, HardwareQuery = 1, HiZ = 2 };

class DefaultPluginsConfig {
public:
  DefaultPluginsConfig& window(WindowConfig config) {
    this->window_config_ = std::move(config);
    this->windowed_ = true;
    return *this;
  }

  DefaultPluginsConfig& headless(uint32_t width, uint32_t height) {
    this->windowed_ = false;
    this->render_config_.width = width;
    this->render_config_.height = height;
    return *this;
  }

  DefaultPluginsConfig& renderer(MainRendererMode mode) {
    this->renderer_ = mode;
    return *this;
  }

  DefaultPluginsConfig& aa(AntiAliasingMode mode) {
    this->aa_ = mode;
    return *this;
  }

  DefaultPluginsConfig& occlusion(OcclusionCullingMode mode) {
    this->occlusion_ = mode;
    return *this;
  }

  DefaultPluginsConfig& frustum_culling(bool enabled) {
    this->frustum_culling_ = enabled;
    return *this;
  }

  DefaultPluginsConfig& shadows(uint32_t cascades = 3, bool debug = false) {
    this->shadows_ = true;
    this->shadow_cascades_ = cascades;
    this->debug_shadows_ = debug;
    return *this;
  }

  DefaultPluginsConfig& no_shadows() {
    this->shadows_ = false;
    return *this;
  }

  DefaultPluginsConfig& clustered_lights(bool enabled) {
    this->clustered_lights_ = enabled;
    return *this;
  }

  DefaultPluginsConfig& transparent_pbr(bool enabled) {
    this->transparent_pbr_ = enabled;
    return *this;
  }

  DefaultPluginsConfig& skybox(bool enabled) {
    this->skybox_ = enabled;
    return *this;
  }

  DefaultPluginsConfig& post_process(bool enabled, bool bloom = true) {
    this->post_process_ = enabled;
    this->bloom_ = bloom;
    return *this;
  }

  DefaultPluginsConfig& ssr(bool enabled, bool rt_fallback = false) {
    this->ssr_ = enabled;
    this->ssr_rt_fallback_ = rt_fallback;
    return *this;
  }

  DefaultPluginsConfig& ssgi(bool enabled, bool rt_fallback = false) {
    this->ssgi_ = enabled;
    this->ssgi_rt_fallback_ = rt_fallback;
    return *this;
  }

  DefaultPluginsConfig& ui(bool enabled = true) {
    this->ui_ = enabled;
    return *this;
  }

  DefaultPluginsConfig& ao(bool enabled = true) {
    this->ao_ = enabled;
    return *this;
  }

  DefaultPluginsConfig& screen_space_shadows(bool enabled = true) {
    this->screen_space_shadows_ = enabled;
    return *this;
  }

  DefaultPluginsConfig& debug_ui(bool enabled = true) {
    this->debug_ui_ = enabled;
    return *this;
  }

  DefaultPluginsConfig& log(LogConfig config) {
    this->log_config_ = std::move(config);
    return *this;
  }

  PluginGroupBuilder build() const;

private:
  WindowConfig window_config_ {};
  bool windowed_ = true;
  RenderConfig render_config_ {};
  MainRendererMode renderer_ = MainRendererMode::Forward;
  AntiAliasingMode aa_ = AntiAliasingMode::None;
  OcclusionCullingMode occlusion_ = OcclusionCullingMode::HardwareQuery;
  bool shadows_ = true;
  uint32_t shadow_cascades_ = 4;
  bool debug_shadows_ = false;
  bool frustum_culling_ = true;
  bool clustered_lights_ = true;
  bool transparent_pbr_ = true;
  bool skybox_ = true;
  bool post_process_ = true;
  bool bloom_ = true;
  bool ssr_ = false;
  bool ssgi_ = false;
  bool ssr_rt_fallback_ = false;
  bool ssgi_rt_fallback_ = false;
  bool ui_ = true;
  bool debug_ui_ = true;
  bool ao_ = true;
  bool screen_space_shadows_ = true;
  LogConfig log_config_ {};
};

class DefaultPlugins final: public PluginGroup {
public:
  static DefaultPluginsConfig configure();
  static PluginGroupBuilder build_default();

  std::string_view name() const override {
    return "default_plugins";
  }

  PluginGroupBuilder build() const override {
    return build_default();
  }
};

} // namespace hierro

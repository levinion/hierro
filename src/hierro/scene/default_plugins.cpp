#include "hierro/scene/default_plugins.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/time.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/directional_shadow_plugin.hpp"
#include "hierro/scene/forward_pbr_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/skybox_plugin.hpp"
#include "hierro/scene/transform_plugin.hpp"
#include "hierro/window/window_plugin.hpp"
#include <utility>

namespace hierro {

DefaultPlugins::DefaultPlugins(DefaultPluginsConfig config) : config_(std::move(config)) {}

std::string_view DefaultPlugins::name() const {
  return "default_plugins";
}

bool DefaultPlugins::is_group() const {
  return true;
}

hierro::Status DefaultPlugins::build(App& app) {
  if (!app.has_plugin<TimePlugin>()) {
    app.add_plugin<TimePlugin>(this->config_.fixed_delta);
  }
  if (this->config_.enable_input && !app.has_plugin<InputPlugin>()) {
    app.add_plugin<InputPlugin>();
  }
  if (this->config_.windowed && !app.has_plugin<WindowPlugin>()) {
    app.add_plugin<WindowPlugin>(this->config_.window);
  }
  if (!app.has_plugin<RenderPlugin>()) {
    app.add_plugin<RenderPlugin>(this->config_.render);
  }
  if (!app.has_plugin<ScenePlugin>()) {
    app.add_plugin<ScenePlugin>();
  }
  if (!app.has_plugin<TransformPlugin>()) {
    app.add_plugin<TransformPlugin>();
  }
  if (this->config_.enable_shadows && !app.has_plugin<DirectionalShadowPlugin>()) {
    app.add_plugin<DirectionalShadowPlugin>();
  }
  if (this->config_.enable_forward_pbr && !app.has_plugin<ForwardPbrPlugin>()) {
    app.add_plugin<ForwardPbrPlugin>();
  }
  if (this->config_.enable_skybox && !app.has_plugin<SkyboxPlugin>()) {
    app.add_plugin<SkyboxPlugin>();
  }
  return hierro::Ok();
}

} // namespace hierro

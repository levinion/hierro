#include "hierro/scene/default_plugins.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/time.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/mesh_render_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/window/window_plugin.hpp"
#include <utility>

namespace hierro {

DefaultPlugins::DefaultPlugins(
  bool windowed,
  WindowConfig window_config,
  RenderConfig render_config,
  std::optional<float> fixed_delta,
  bool enable_mesh_render,
  bool enable_input
) :
  windowed_(windowed),
  window_config_(std::move(window_config)),
  render_config_(std::move(render_config)),
  fixed_delta_(fixed_delta),
  enable_mesh_render_(enable_mesh_render),
  enable_input_(enable_input) {}

std::string_view DefaultPlugins::name() const {
  return "default_plugins";
}

hierro::Status DefaultPlugins::build(App& app) {
  if (!app.has_plugin<TimePlugin>()) {
    app.add_plugin<TimePlugin>(this->fixed_delta_);
  }
  if (this->enable_input_ && !app.has_plugin<InputPlugin>()) {
    app.add_plugin<InputPlugin>();
  }
  if (this->windowed_ && !app.has_plugin<WindowPlugin>()) {
    app.add_plugin<WindowPlugin>(this->window_config_);
  }
  if (!app.has_plugin<RenderPlugin>()) {
    app.add_plugin<RenderPlugin>(this->render_config_);
  }
  if (!app.has_plugin<ScenePlugin>()) {
    app.add_plugin<ScenePlugin>();
  }
  if (this->enable_mesh_render_ && !app.has_plugin<MeshRenderPlugin>()) {
    app.add_plugin<MeshRenderPlugin>();
  }
  return hierro::Ok();
}

} // namespace hierro

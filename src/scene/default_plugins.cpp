#include "hierro/scene/default_plugins.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/time.hpp"
#include "hierro/renderer/render_plugin.hpp"
#include "hierro/scene/mesh_render_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <utility>

namespace hierro {

DefaultPlugins::DefaultPlugins(
  CanvasSpec spec,
  std::optional<float> fixed_delta,
  bool enable_mesh_render
) :
  spec_(std::move(spec)),
  fixed_delta_(fixed_delta),
  enable_mesh_render_(enable_mesh_render) {}

std::string_view DefaultPlugins::name() const {
  return "default_plugins";
}

hierro::Status DefaultPlugins::build(App& app) {
  if (!app.has_plugin<TimePlugin>()) {
    app.add_plugin<TimePlugin>(this->fixed_delta_);
  }
  if (!app.has_plugin<RenderPlugin>()) {
    app.add_plugin<RenderPlugin>(this->spec_);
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

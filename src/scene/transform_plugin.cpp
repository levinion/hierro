#include "hierro/scene/transform_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/scene/scene.hpp"

namespace hierro {

std::string_view TransformPlugin::name() const {
  return "transform";
}

hierro::Status TransformPlugin::build(App& app) {
  app.add_system(Stage::PostUpdate, [](World& world) -> hierro::Status {
    update_world_transforms(world.registry());
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro

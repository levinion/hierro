#include "test_runner.hpp"

#include <array>

int suite_scene_extract();
int suite_animation();
int suite_culling();
int suite_render_plugins();
int suite_picking();
int suite_raytrace();
int suite_effects3d();
int suite_deferred_effects();

int main(int argc, char** argv) {
  const std::array<test::Suite, 8> suites {{
    { "scene_extract", suite_scene_extract },
    { "animation", suite_animation },
    { "culling", suite_culling },
    { "render_plugins", suite_render_plugins },
    { "picking", suite_picking },
    { "raytrace", suite_raytrace },
    { "effects3d", suite_effects3d },
    { "deferred_effects", suite_deferred_effects },
  }};
  return test::run_suites(suites, argc, argv);
}

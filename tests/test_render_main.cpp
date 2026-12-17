#include "test_runner.hpp"

#include <array>

int suite_present_mode();
int suite_staging();
int suite_readback();
int suite_compute();
int suite_graphics();
int suite_graph();
int suite_preserve();
int suite_resize();
int suite_life();
int suite_resources();
int suite_texture_regions();
int suite_deferred_release();
int suite_region_readback();
int suite_packed_region_update();
int suite_render_plugin_modes();
int suite_canvas_2d();

int main(int argc, char** argv) {
  const std::array<test::Suite, 16> suites {{
    { "present_mode", suite_present_mode },
    { "staging", suite_staging },
    { "readback", suite_readback },
    { "compute", suite_compute },
    { "graphics", suite_graphics },
    { "graph", suite_graph },
    { "preserve", suite_preserve },
    { "resize", suite_resize },
    { "life", suite_life },
    { "resources", suite_resources },
    { "texture_regions", suite_texture_regions },
    { "deferred_release", suite_deferred_release },
    { "region_readback", suite_region_readback },
    { "packed_region_update", suite_packed_region_update },
    { "render_plugin_modes", suite_render_plugin_modes },
    { "canvas_2d", suite_canvas_2d },
  }};
  return test::run_suites(suites, argc, argv);
}

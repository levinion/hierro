#include "test_runner.hpp"

#include <array>

int suite_native_interop();
int suite_ray_query();
int suite_external_image_import();
int suite_cubemap_sampling();
int suite_external_interop();

int main(int argc, char** argv) {
  const std::array<test::Suite, 5> suites {{
    { "native_interop", suite_native_interop },
    { "ray_query", suite_ray_query },
    { "external_image_import", suite_external_image_import },
    { "cubemap_sampling", suite_cubemap_sampling },
    { "external_interop", suite_external_interop },
  }};
  return test::run_suites(suites, argc, argv);
}

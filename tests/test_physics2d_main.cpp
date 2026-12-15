#include "test_runner.hpp"

#include <array>

int suite_physics2d();

int main(int argc, char** argv) {
  const std::array<test::Suite, 1> suites {{
    { "physics2d", suite_physics2d },
  }};
  return test::run_suites(suites, argc, argv);
}

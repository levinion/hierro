#include "test_runner.hpp"

#include <array>

int suite_app_loop();

int main(int argc, char** argv) {
  const std::array<test::Suite, 1> suites {{
    { "app_loop", suite_app_loop },
  }};
  return test::run_suites(suites, argc, argv);
}

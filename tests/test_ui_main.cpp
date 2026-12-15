#include "test_runner.hpp"

#include <array>

int suite_ui();
int suite_asset_loaders();

int main(int argc, char** argv) {
  const std::array<test::Suite, 2> suites {{
    { "ui", suite_ui },
    { "asset_loaders", suite_asset_loaders },
  }};
  return test::run_suites(suites, argc, argv);
}

#include "test_runner.hpp"

#include <array>

int suite_app_core();
int suite_core_qol();
int suite_schedule();
int suite_schedule_labels();

int main(int argc, char** argv) {
  const std::array<test::Suite, 4> suites {{
    { "app_core", suite_app_core },
    { "core_qol", suite_core_qol },
    { "schedule", suite_schedule },
    { "schedule_labels", suite_schedule_labels },
  }};
  return test::run_suites(suites, argc, argv);
}

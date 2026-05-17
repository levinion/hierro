#include <hierro/hierro.hpp>
#include <print>
#include "absl/status/status_macros.h"

int main() {
  ASSIGN_OR_EXIT(auto app, hierro::Application::init());
  if (auto status = app->run(); !status.ok()) {
    std::println("{}", status.ToString());
  }
}

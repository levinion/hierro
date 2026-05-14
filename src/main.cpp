#include <hierro/hierro.hpp>
#include <print>

int main() {
  hierro::Renderer app;
  if (auto status = app.run(); !status.ok()) {
    std::println("{}", status.ToString());
  }
}

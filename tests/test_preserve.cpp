// preserve() keeps previous contents (first use still clears); the
// declared-blue history pass must read back red to prove the clear ran.
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include <cstdint>
#include <vector>

#include "check.hpp"

namespace {

bool is_solid(const std::vector<uint8_t>& px, uint8_t r, uint8_t g, uint8_t b) {
  for (size_t i = 0; i < px.size(); i += 4) {
    if (px[i] != r || px[i + 1] != g || px[i + 2] != b || px[i + 3] != 255) {
      return false;
    }
  }
  return !px.empty();
}

hierro::Status run() {
  constexpr uint32_t W = 32, H = 32;

  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(W, H)));
  ASSIGN_OR_RETURN(auto r, hierro::Renderer::init(*canvas));
  hierro::RenderGraph& g = r->graph();

  auto color = g.add_color_target();
  auto fresh = g.add_color_target();

  auto& base = g.add_pass("base").write(color);
  base.clear_color(1.f, 0.f, 0.f, 1.f);
  base.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });

  auto& history = g.add_pass("history").write(color);
  history.preserve().clear_color(0.f, 0.f, 1.f, 1.f);
  history.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });

  auto& first = g.add_pass("first").write(fresh);
  first.preserve().clear_color(0.f, 1.f, 0.f, 1.f);
  first.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });

  RETURN_IF_ERROR(r->render_frame());
  ASSIGN_OR_RETURN(auto c0, r->readback<uint8_t>(color));
  ASSIGN_OR_RETURN(auto f0, r->readback<uint8_t>(fresh));
  test::check(is_solid(c0, 255, 0, 0), "preserve keeps red (skips blue clear)");
  test::check(is_solid(f0, 0, 255, 0), "first use clears green");

  RETURN_IF_ERROR(r->render_frame());
  ASSIGN_OR_RETURN(auto c1, r->readback<uint8_t>(color));
  ASSIGN_OR_RETURN(auto f1, r->readback<uint8_t>(fresh));
  test::check(is_solid(c1, 255, 0, 0), "second frame still red");
  test::check(is_solid(f1, 0, 255, 0), "second frame still green");
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run());
  return test::report();
}

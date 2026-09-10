// Headless app loop (windowed needs a display; covered by examples).
#include "hierro/app/app.hpp"
#include "hierro/status.hpp"
#include <utility>

#include "check.hpp"

namespace {

hierro::Status run_spec_validation() {
  auto zero = hierro::Canvas::create(hierro::CanvasSpec::headless(0, 32));
  test::check(
    !zero.has_value() && zero.error().code == hierro::Code::InvalidArgument,
    "zero extent rejected"
  );
  auto empty_title = hierro::Canvas::create(hierro::CanvasSpec::windowed(800, 600, ""));
  test::check(
    !empty_title.has_value() && empty_title.error().code == hierro::Code::InvalidArgument,
    "empty title rejected"
  );
  return hierro::Ok();
}

hierro::Status run() {
  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(32, 32)));
  ASSIGN_OR_RETURN(auto app, hierro::Application::init(std::move(canvas)));
  hierro::Renderer& r = app->renderer();
  hierro::RenderGraph& g = app->graph();
  auto color = g.add_color_target();
  auto& pass = g.add_pass("clear").write(color);
  pass.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });

  test::check(app->poll(), "headless poll() true");

  int n = 0;
  bool frames_ok = true;
  while (app->poll() && n < 5) {
    if (!app->render_frame().has_value()) {
      frames_ok = false;
      break;
    }
    auto snap = r.snapshot(color);
    if (!snap.has_value() || snap->pixels.size() != 32 * 32 * 4) {
      frames_ok = false;
      break;
    }
    n++;
  }
  test::check(frames_ok && n == 5, "bounded 5-frame headless loop");
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_spec_validation());
  EXIT_IF_ERROR(run());
  return test::report();
}

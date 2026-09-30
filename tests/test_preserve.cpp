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
  auto depth = g.add_depth_target();
  auto depth_color = g.add_color_target();
  auto control_depth = g.add_depth_target();
  auto control_color = g.add_color_target();

  auto& base = g.add_pass("base").write(color);
  base.clear_color(1.f, 0.f, 0.f, 1.f);
  base.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });

  auto& history = g.add_pass("history").write(color);
  history.preserve().clear_color(0.f, 0.f, 1.f, 1.f);
  history.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });

  auto& first = g.add_pass("first").write(fresh);
  first.preserve().clear_color(0.f, 1.f, 0.f, 1.f);
  first.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });

  g.add_pass("depth_color_base").write(depth_color).clear_color(1.f, 0.f, 0.f, 1.f);
  // First use clears to 0.25; subsequent frames must load the previous depth.
  auto& depth_base = g.add_pass("depth_base").write(depth);
  depth_base.preserve().clear_depth(0.25f);
  g.add_pass("depth_preserve").write(depth).preserve().clear_depth(1.0f);

  const auto draw_probe = [](hierro::RenderContext& ctx) -> hierro::Status {
    ctx.draw(3);
    return hierro::Ok();
  };
  auto& depth_probe = g.add_pass("depth_probe").write(depth_color, depth);
  depth_probe.preserve();
  RETURN_IF_ERROR(depth_probe.attach_pipeline("shaders/depth_preserve.spv"));
  depth_probe.on_execute(draw_probe);

  // Positive control: the same shader and draw must turn red into green when
  // the depth buffer is 1.0. A missing draw cannot pass the rejection test.
  auto& control = g.add_pass("depth_control").write(control_color, control_depth);
  control.clear_color(1.f, 0.f, 0.f, 1.f).clear_depth(1.0f);
  RETURN_IF_ERROR(control.attach_pipeline("shaders/depth_preserve.spv"));
  control.on_execute(draw_probe);

  RETURN_IF_ERROR(r->render_frame());
  ASSIGN_OR_RETURN(auto c0, r->readback<uint8_t>(color));
  ASSIGN_OR_RETURN(auto f0, r->readback<uint8_t>(fresh));
  test::check(is_solid(c0, 255, 0, 0), "preserve keeps red (skips blue clear)");
  test::check(is_solid(f0, 0, 255, 0), "first use clears green");
  ASSIGN_OR_RETURN(auto d0, r->readback<uint8_t>(depth_color));
  ASSIGN_OR_RETURN(auto positive0, r->readback<uint8_t>(control_color));
  test::check(is_solid(d0, 255, 0, 0), "stored depth 0.25 rejects a fragment at depth 0.5");
  test::check(is_solid(positive0, 0, 255, 0), "control depth 1.0 permits the same green draw");

  // If depth_base clears again instead of loading, 1.0 will admit the green
  // fragment. The second frame can only stay red by retaining the first depth.
  depth_base.clear_depth(1.0f);
  RETURN_IF_ERROR(r->render_frame());
  ASSIGN_OR_RETURN(auto c1, r->readback<uint8_t>(color));
  ASSIGN_OR_RETURN(auto f1, r->readback<uint8_t>(fresh));
  test::check(is_solid(c1, 255, 0, 0), "second frame still red");
  test::check(is_solid(f1, 0, 255, 0), "second frame still green");
  ASSIGN_OR_RETURN(auto d1, r->readback<uint8_t>(depth_color));
  ASSIGN_OR_RETURN(auto positive1, r->readback<uint8_t>(control_color));
  test::check(is_solid(d1, 255, 0, 0), "depth 0.25 survives across frames without reinitialization");
  test::check(is_solid(positive1, 0, 255, 0), "second-frame positive control draws green");
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run());
  return test::report();
}

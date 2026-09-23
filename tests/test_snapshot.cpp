#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/render_graph.hpp"
#include "hierro/status.hpp"

#include "check.hpp"

namespace {

hierro::Status run() {
  {
    auto bad = hierro::Canvas::create(hierro::CanvasSpec::headless(0, 64));
    test::check(
      !bad.has_value() && bad.error().code == hierro::Code::InvalidArgument,
      "headless(0, 64) rejected"
    );
  }

  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(64, 64)));
  ASSIGN_OR_RETURN(auto r, hierro::Renderer::init(*canvas));
  test::check(r->is_headless(), "is_headless");
  test::check(r->get_extent().width == 64 && r->get_extent().height == 64, "extent 64x64");

  hierro::RenderGraph& g = r->graph();
  auto color = g.add_color_target(hierro::Format::eR8G8B8A8Srgb);
  auto& pass = g.add_pass("clear").write(color).clear_color(1.f, 0.f, 0.f, 1.f);
  pass.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });

  RETURN_IF_ERROR(r->render_frame());
  ASSIGN_OR_RETURN(auto snap, r->snapshot(color));
  test::check(snap.width == 64 && snap.height == 64, "snapshot extent");
  test::check(
    snap.pixels.size() == 64 * 64 * 4 && snap.pixels[0] == 255 && snap.pixels[1] == 0
      && snap.pixels[2] == 0 && snap.pixels[3] == 255,
    "snapshot pixels are clear-red"
  );

  RETURN_IF_ERROR(r->render_frame());
  ASSIGN_OR_RETURN(auto raw, r->readback<uint8_t>(color));
  test::check(raw.size() == 64 * 64 * 4 && raw[0] == 255, "render_frame + readback");
  const hierro::ImageId twice[] = { color, color };
  ASSIGN_OR_RETURN(auto planes, r->readback_all<uint8_t>(twice));
  test::check(
    planes.size() == 2 && planes[0] == raw && planes[1] == raw,
    "readback_all permits duplicate image IDs"
  );

  auto& bad_pass = g.add_pass("bad").write_swapchain();
  bad_pass.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });
  auto st = r->render_frame();
  test::check(
    !st.has_value() && st.error().code == hierro::Code::FailedPrecondition,
    "swapchain target in headless rejected"
  );

  return hierro::Ok();
}

hierro::Status run_depth_reject() {
  ASSIGN_OR_RETURN(auto canvas32, hierro::Canvas::create(hierro::CanvasSpec::headless(32, 32)));
  ASSIGN_OR_RETURN(auto r, hierro::Renderer::init(*canvas32));
  hierro::RenderGraph& g = r->graph();
  auto depth = g.add_depth_target(hierro::Format::eD32Sfloat);
  auto& pass = g.add_pass("clear-depth").write(depth).clear_depth(1.f);
  pass.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });
  RETURN_IF_ERROR(r->render_frame());
  auto px = r->readback<uint8_t>(depth);
  test::check(
    !px.has_value() && px.error().code == hierro::Code::Unsupported,
    "depth readback rejected"
  );
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run());
  EXIT_IF_ERROR(run_depth_reject());
  return test::report();
}

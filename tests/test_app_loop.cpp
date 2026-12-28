#include "hierro/hierro.hpp"
#include <cstdint>

#include "check.hpp"

namespace {

struct LoopState {
  hierro::ImageId color = hierro::ImageId{};
};

hierro::Status run_spec_validation() {
  auto zero = hierro::Renderer::init_headless({ 0, 32 });
  test::check(
    !zero.has_value() && zero.error().code == hierro::Code::InvalidArgument,
    "zero extent rejected"
  );
  auto empty_title = hierro::Window::create(hierro::WindowConfig { 800, 600, "" });
  test::check(
    !empty_title.has_value() && empty_title.error().code == hierro::Code::InvalidArgument,
    "empty title rejected"
  );
  return hierro::Ok();
}

hierro::Status setup_loop(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("app loop test requires RenderPlugin");
  }
  auto& graph = render->graph();
  auto color = graph.add_color_target();
  auto& pass = graph.add_pass("clear").write(color);
  pass.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });
  world.insert_resource<LoopState>(LoopState { color });
  return hierro::Ok();
}

hierro::Status run() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>()
    .add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 32, 32 })
    .add_system(hierro::Stage::Startup, setup_loop);
  HIERRO_RETURN_IF_ERROR(app.finish());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::Internal("app loop test has no RenderDevice");
  }

  bool frames_ok = true;
  for (int n = 0; n < 5; ++n) {
    if (!app.update().has_value()) {
      frames_ok = false;
      break;
    }
    const auto& state = app.world().resource<LoopState>();
    auto readback = render->get_renderer().readback_image(state.color);
    if (!readback.has_value() || readback->pixels.size() != 32 * 32 * 4) {
      frames_ok = false;
      break;
    }
  }
  test::check(frames_ok, "bounded 5-frame offscreen update loop");

  app.world().resource<hierro::Events<hierro::AppExit>>().send(hierro::AppExit { 0 });
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(app.should_exit(), "AppExit event is observable after update");
  return hierro::Ok();
}

} // namespace

int suite_app_loop() {
  HIERRO_EXIT_IF_ERROR(run_spec_validation());
  HIERRO_EXIT_IF_ERROR(run());
  return 0;
}

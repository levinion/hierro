#include "hierro/core.hpp"
#include <cmath>
#include <functional>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "check.hpp"

namespace {

struct CountingPlugin final: hierro::Plugin {
  int* builds = nullptr;

  explicit CountingPlugin(int* count) : builds(count) {}

  std::string_view name() const override {
    return "counting";
  }

  hierro::Status build(hierro::App&) override {
    if (this->builds) {
      ++*this->builds;
    }
    return hierro::Ok();
  }
};

struct FailingPlugin final: hierro::Plugin {
  std::string_view name() const override {
    return "failing";
  }

  hierro::Status build(hierro::App&) override {
    return hierro::InvalidArgument("plugin build failed");
  }
};

hierro::Status run_stage_order() {
  hierro::App app;
  std::vector<std::string> order;
  auto add = [&](hierro::Stage stage, std::string name) {
    app.add_system(stage, [&order, name = std::move(name)](hierro::World&) -> hierro::Status {
      order.push_back(name);
      return hierro::Ok();
    });
  };
  add(hierro::Stage::Startup, "startup");
  add(hierro::Stage::First, "first");
  add(hierro::Stage::PreUpdate, "pre");
  add(hierro::Stage::Update, "update");
  add(hierro::Stage::PostUpdate, "post");
  add(hierro::Stage::RenderExtract, "extract");
  add(hierro::Stage::Render, "render");
  add(hierro::Stage::Last, "last");

  RETURN_IF_ERROR(app.update());
  const std::vector<std::string> first_expected { "startup", "first",   "pre",    "update",
                                                  "post",    "extract", "render", "last" };
  test::check(order == first_expected, "Startup runs once before the first frame stages");

  RETURN_IF_ERROR(app.update());
  const std::vector<std::string> second_expected { "first",   "pre",    "update", "post",
                                                   "extract", "render", "last" };
  auto expected = first_expected;
  expected.insert(expected.end(), second_expected.begin(), second_expected.end());
  test::check(
    order == expected,
    "Startup is skipped and frame stages stay ordered on subsequent updates"
  );
  return hierro::Ok();
}

hierro::Status run_resources_and_events() {
  hierro::App app;
  app.insert_resource<int>(42);
  test::check(app.world().has_resource<int>(), "insert_resource registers a resource");
  test::check(app.world().try_resource<int>() != nullptr, "try_resource finds a resource");
  test::check(app.world().resource<int>() == 42, "resource returns the stored value");
  test::check(
    app.world().ensure_resource<int>(7) == 42,
    "ensure_resource preserves an existing resource"
  );

  app.add_event<int>();
  int sent = 0;
  std::vector<int> seen;
  std::vector<size_t> previous_sizes;
  std::vector<size_t> current_sizes;
  app.add_system(hierro::Stage::Update, [&](hierro::World& world) -> hierro::Status {
    world.resource<hierro::Events<int>>().send(++sent);
    return hierro::Ok();
  });
  app.add_system(hierro::Stage::Render, [&](hierro::World& world) -> hierro::Status {
    auto& events = world.resource<hierro::Events<int>>();
    previous_sizes.push_back(events.previous().size());
    current_sizes.push_back(events.current().size());
    seen.clear();
    events.for_each([&](int value) { seen.push_back(value); });
    return hierro::Ok();
  });

  RETURN_IF_ERROR(app.update());
  test::check(seen == std::vector<int>({ 1 }), "current-frame events are visible downstream");
  test::check(previous_sizes == std::vector<size_t>({ 0 }), "first frame has no previous events");
  test::check(current_sizes == std::vector<size_t>({ 1 }), "first frame current event count");

  RETURN_IF_ERROR(app.update());
  test::check(
    seen == std::vector<int>({ 1, 2 }),
    "previous and current events are visible on the next frame"
  );
  test::check(previous_sizes == std::vector<size_t>({ 0, 1 }), "previous buffer is promoted");
  test::check(current_sizes == std::vector<size_t>({ 1, 1 }), "current buffer remains per-frame");

  RETURN_IF_ERROR(app.update());
  test::check(seen == std::vector<int>({ 2, 3 }), "events expire after surviving one full frame");

  app.world().remove_resource<int>();
  test::check(!app.world().has_resource<int>(), "remove_resource removes a resource");

  hierro::App void_app;
  bool void_system_called = false;
  std::function<void(hierro::World&)> void_system = [&](hierro::World&) {
    void_system_called = true;
  };
  void_app.add_system(hierro::Stage::Update, std::move(void_system));
  RETURN_IF_ERROR(void_app.update());
  test::check(void_system_called, "void systems are wrapped into successful systems");
  return hierro::Ok();
}

struct Position {
  int x = 0;
};

struct Velocity {
  int dx = 0;
};

hierro::Status run_require_and_each() {
  hierro::App app;
  app.insert_resource<int>(7);
  ASSIGN_OR_RETURN(auto* resource, app.world().require_resource<int>());
  test::check(resource && *resource == 7, "require_resource returns an existing resource");

  auto missing = app.world().require_resource<float>("float resource is missing");
  test::check(
    !missing && missing.error().code == hierro::Code::FailedPrecondition,
    "require_resource reports a missing resource"
  );

  app.world().spawn(Position { 1 }, Velocity { 2 });
  app.world().spawn(Position { 3 }, Velocity { 4 });
  int total = 0;
  app.world().each<Position, Velocity>([&](Position& position, Velocity& velocity) {
    total += position.x + velocity.dx;
  });
  test::check(total == 10, "world.each visits matching entities");
  return hierro::Ok();
}

hierro::Status run_input_plugin() {
  hierro::App app;
  app.add_plugin<hierro::InputPlugin>();

  auto& keys = app.world().resource<hierro::Events<hierro::KeyEvent>>();
  keys.send(hierro::KeyEvent { hierro::Key::W, hierro::ButtonState::Pressed, true });
  RETURN_IF_ERROR(app.update());
  const auto& input = app.world().resource<hierro::Input>();
  test::check(input.pressed(hierro::Key::W), "first pressed event reaches Input");
  test::check(
    input.just_pressed(hierro::Key::W),
    "first repeat=true press still reports just_pressed"
  );

  RETURN_IF_ERROR(app.update());
  test::check(input.pressed(hierro::Key::W), "held key remains pressed without new events");
  test::check(!input.just_pressed(hierro::Key::W), "just_pressed clears after one frame");

  auto& motions = app.world().resource<hierro::Events<hierro::MouseMotionEvent>>();
  motions.send(hierro::MouseMotionEvent { 1.f, 2.f, 10.f, 20.f });
  motions.send(hierro::MouseMotionEvent { 3.f, 4.f, 13.f, 24.f });
  RETURN_IF_ERROR(app.update());
  test::check(
    input.mouse_delta() == glm::vec2(4.f, 6.f),
    "mouse motion deltas accumulate within a frame"
  );
  test::check(
    input.mouse_position() == glm::vec2(13.f, 24.f),
    "mouse position follows motion events"
  );
  RETURN_IF_ERROR(app.update());
  test::check(input.mouse_delta() == glm::vec2(0.f), "mouse delta resets on the next frame");

  keys.send(hierro::KeyEvent { hierro::Key::W, hierro::ButtonState::Released, false });
  RETURN_IF_ERROR(app.update());
  test::check(input.just_released(hierro::Key::W), "released event is visible once");
  test::check(!input.pressed(hierro::Key::W), "released key is no longer pressed");
  return hierro::Ok();
}

hierro::Status run_plugins_and_errors() {
  int builds = 0;
  hierro::App app;
  test::check(!app.has_plugin<CountingPlugin>(), "has_plugin is false before registration");
  app.add_plugin<CountingPlugin>(&builds);
  test::check(app.has_plugin<CountingPlugin>(), "has_plugin is true after registration");
  app.add_plugin<CountingPlugin>(&builds);
  auto duplicate = app.update();
  test::check(
    !duplicate && duplicate.error().code == hierro::Code::InvalidArgument,
    "duplicate plugin registration fails update"
  );
  test::check(builds == 1, "duplicate plugin is not built twice");

  hierro::App failing_app;
  failing_app.add_plugin<FailingPlugin>();
  auto build_error = failing_app.update();
  test::check(
    !build_error && build_error.error().code == hierro::Code::InvalidArgument,
    "plugin build errors propagate through update"
  );

  hierro::App error_app;
  error_app.add_system(hierro::Stage::Update, [](hierro::World&) -> hierro::Status {
    return hierro::Internal("system failure");
  });
  auto update_error = error_app.update();
  test::check(
    !update_error && update_error.error().code == hierro::Code::Internal,
    "system errors short-circuit update"
  );
  auto run_error = error_app.run();
  test::check(
    !run_error && run_error.error().code == hierro::Code::Internal,
    "system errors short-circuit run"
  );
  return hierro::Ok();
}

hierro::Status run_time_and_exit() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_system(hierro::Stage::Last, [](hierro::World& world) -> hierro::Status {
    const auto& time = world.resource<hierro::Time>();
    if (time.frame_count == 5) {
      world.resource<hierro::Events<hierro::AppExit>>().send(hierro::AppExit { 0 });
    }
    return hierro::Ok();
  });

  RETURN_IF_ERROR(app.run());
  const auto& time = app.world().resource<hierro::Time>();
  test::check(time.frame_count == 5, "TimePlugin advances five frames");
  test::check(std::abs(time.elapsed_seconds - 0.08) < 0.0001, "fixed delta accumulates exactly");
  test::check(time.fixed_delta.has_value(), "Time records the fixed delta option");
  test::check(app.should_exit(), "AppExit event makes should_exit true");
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_stage_order());
  EXIT_IF_ERROR(run_resources_and_events());
  EXIT_IF_ERROR(run_require_and_each());
  EXIT_IF_ERROR(run_input_plugin());
  EXIT_IF_ERROR(run_plugins_and_errors());
  EXIT_IF_ERROR(run_time_and_exit());
  return test::report();
}

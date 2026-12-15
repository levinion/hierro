#include "hierro/core.hpp"
#include <string>
#include <utility>
#include <vector>

#include "check.hpp"

namespace {

struct FrameSync {};
struct BetweenSync {};
struct AfterSync {};
struct CompositorExtract {};
struct ManualSchedule {};

struct FrameSet {};
struct ManualSet {};

hierro::Status run_custom_schedule_order() {
  hierro::App app;
  std::vector<std::string> order;
  const auto push = [&order](std::string name) {
    return [&order, name = std::move(name)](hierro::World&) { order.push_back(name); };
  };

  app.add_system(hierro::Stage::Update, push("update"));
  app.add_system(hierro::Stage::PostUpdate, push("post"));
  app.add_system(hierro::Stage::Last, push("last"));

  app.configure_set<FrameSync, FrameSet>();
  app.add_system<FrameSync>(push("sync")).in_set<FrameSet>();
  app.add_system<BetweenSync>(push("between"));
  app.add_system<AfterSync>(push("after_sync"));
  app.add_system<CompositorExtract>(push("extract"));

  auto& main = app.main_schedule_order();
  hierro::MainScheduleOrder probe;
  test::check(
    probe.insert_after<hierro::Stage::Update, FrameSync>(),
    "MainScheduleOrder accepts a Stage as a non-type template anchor"
  );
  test::check(
    probe.insert_before<hierro::Stage::Last, AfterSync>(),
    "MainScheduleOrder accepts a Stage as a non-type template anchor for insert_before"
  );
  test::check(
    main.insert_after(hierro::Stage::PostUpdate, hierro::schedule_id<FrameSync>()),
    "MainScheduleOrder inserts a custom label after a Stage"
  );
  test::check(
    !main.insert_after(hierro::Stage::PostUpdate, hierro::schedule_id<FrameSync>()),
    "MainScheduleOrder rejects duplicate labels"
  );
  test::check(
    main.insert_before<FrameSync, BetweenSync>(),
    "MainScheduleOrder::insert_before<Anchor, NewLabel>()"
  );
  test::check(
    main.insert_after<FrameSync, AfterSync>(),
    "MainScheduleOrder::insert_after<Anchor, NewLabel>()"
  );
  test::check(
    main.insert_before(hierro::Stage::Last, hierro::schedule_id<CompositorExtract>()),
    "MainScheduleOrder inserts a custom label before a Stage"
  );
  test::check(
    !main.insert_after(
      hierro::schedule_id<ManualSchedule>(),
      hierro::schedule_id<AfterSync>()
    ),
    "MainScheduleOrder rejects missing anchors"
  );
  test::check(main.contains(hierro::schedule_id<FrameSync>()), "custom schedule is registered");

  HIERRO_RETURN_IF_ERROR(app.update());
  const std::vector<std::string> expected {
    "update", "post", "between", "sync", "after_sync", "extract", "last",
  };
  test::check(order == expected, "custom schedules execute in MainScheduleOrder order");

  order.clear();
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(order == expected, "custom schedule order is stable across frames");
  return hierro::Ok();
}

hierro::Status run_manual_schedule_and_sets() {
  hierro::App app;
  std::vector<std::string> order;
  const auto push = [&order](std::string name) {
    return [&order, name = std::move(name)](hierro::World&) { order.push_back(name); };
  };

  app.configure_set<ManualSchedule, ManualSet>();
  app.add_system<ManualSchedule>(push("set_member")).in_set<ManualSet>().named("set_member");
  app.add_system<ManualSchedule>(push("before_set")).before<ManualSet>().named("before_set");

  // ManualSchedule is not part of the per-frame order.
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(order.empty(), "custom schedules do not run unless ordered or invoked");

  HIERRO_RETURN_IF_ERROR(app.run_schedule<ManualSchedule>());
  test::check(
    order == std::vector<std::string>({ "before_set", "set_member" }),
    "configure_set<Label, Tag>() applies to a custom schedule"
  );

  order.clear();
  HIERRO_RETURN_IF_ERROR(app.run_schedule(hierro::schedule_id<ManualSchedule>()));
  test::check(
    order == std::vector<std::string>({ "before_set", "set_member" }),
    "run_schedule(ScheduleId) runs a custom schedule explicitly"
  );
  return hierro::Ok();
}

hierro::Status run_custom_runner_and_shutdown() {
  hierro::App app;
  int runner_calls = 0;
  int updates = 0;
  int startups = 0;
  int shutdowns = 0;
  app.add_system(hierro::Stage::Startup, [&startups](hierro::World&) { ++startups; });
  app.add_system(hierro::Stage::Shutdown, [&shutdowns](hierro::World&) { ++shutdowns; });
  app.set_runner([&](hierro::App& target) -> hierro::Status {
    ++runner_calls;
    HIERRO_RETURN_IF_ERROR(target.update());
    ++updates;
    return hierro::Ok();
  });

  HIERRO_RETURN_IF_ERROR(app.run());
  test::check(runner_calls == 1, "set_runner takes control of App::run()");
  test::check(updates == 1, "custom runner drives App::update()");
  test::check(startups == 1, "Startup runs once before the first frame");
  test::check(shutdowns == 1, "Shutdown runs once when the custom runner exits");

  HIERRO_RETURN_IF_ERROR(app.shutdown());
  test::check(shutdowns == 1, "App::shutdown() is idempotent");
  return hierro::Ok();
}

hierro::Status run_failing_runner_still_shuts_down() {
  hierro::App app;
  int shutdowns = 0;
  app.add_system(hierro::Stage::Shutdown, [&shutdowns](hierro::World&) { ++shutdowns; });
  app.set_runner([](hierro::App&) -> hierro::Status {
    return hierro::Internal("runner failed");
  });

  const auto status = app.run();
  test::check(
    !status && status.error().code == hierro::Code::Internal,
    "custom runner errors propagate"
  );
  test::check(shutdowns == 1, "Shutdown still runs when a custom runner fails");
  return hierro::Ok();
}

hierro::Status run_default_loop_shutdown() {
  hierro::App app;
  int shutdowns = 0;
  app.add_system(hierro::Stage::Update, [](hierro::World& world) {
    world.resource<hierro::Events<hierro::AppExit>>().send(hierro::AppExit { 0 });
  });
  app.add_system(hierro::Stage::Shutdown, [&shutdowns](hierro::World&) { ++shutdowns; });

  HIERRO_RETURN_IF_ERROR(app.run());
  test::check(shutdowns == 1, "default App::run() loop runs Shutdown on exit");

  HIERRO_RETURN_IF_ERROR(app.shutdown());
  test::check(shutdowns == 1, "explicit shutdown after the default loop is idempotent");
  return hierro::Ok();
}

hierro::Status run_standalone_schedule_labels() {
  hierro::World world;
  int calls = 0;
  hierro::Schedule schedule;
  schedule.set_parallel(false);
  schedule.add_system<FrameSync>([&calls](hierro::World&) { ++calls; });
  HIERRO_RETURN_IF_ERROR(schedule.run_schedule<FrameSync>(world));
  test::check(calls == 1, "Schedule::run_schedule<Label>() runs a custom schedule");
  test::check(
    schedule.main_order().contains(hierro::stage_schedule_id(hierro::Stage::Update)),
    "Schedule exposes the default MainScheduleOrder"
  );
  return hierro::Ok();
}

} // namespace

int suite_schedule_labels() {
  HIERRO_EXIT_IF_ERROR(run_custom_schedule_order());
  HIERRO_EXIT_IF_ERROR(run_manual_schedule_and_sets());
  HIERRO_EXIT_IF_ERROR(run_custom_runner_and_shutdown());
  HIERRO_EXIT_IF_ERROR(run_failing_runner_still_shuts_down());
  HIERRO_EXIT_IF_ERROR(run_default_loop_shutdown());
  HIERRO_EXIT_IF_ERROR(run_standalone_schedule_labels());
  return 0;
}

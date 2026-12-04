#include "hierro/core.hpp"
#include "hierro/core/state.hpp"
#include "hierro/core/system_param.hpp"
#include <atomic>
#include <mutex>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "check.hpp"

namespace {

struct Counter {
  int value = 0;
};

struct OtherCounter {
  int value = 0;
};

struct Position {
  int x = 0;
};

struct Velocity {
  int dx = 0;
};

struct SetA {};

struct SetB {};

struct ScheduleOrder {
  std::vector<std::string> values;
};

hierro::Status run_typed_params() {
  hierro::World world;
  world.insert_resource<int>(7);
  world.insert_resource<float>(2.f);
  auto entity = world.spawn(Position { 1 }, Velocity { 2 });
  hierro::Schedule schedule;
  schedule.set_parallel(false);

  schedule.add_system(
    hierro::Stage::Update,
    [](
      hierro::Res<int> read,
      hierro::ResMut<float> write,
      hierro::TryRes<double> optional,
      hierro::Query<hierro::Read<Position>, hierro::Write<Velocity>> query,
      hierro::Commands& commands
    ) -> hierro::Status {
      write.get()[0] += float(*read);
      if (!optional.get()) {
        commands.push([](hierro::World& target) { target.insert_resource<int>(13); });
      }
      query.each([](const Position& position, Velocity& velocity) { velocity.dx += position.x; });
      return hierro::Ok();
    }
  );
  RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(world.resource<float>() == 9.f, "typed Res/ResMut access");
  test::check(world.resource<int>() == 13, "Commands are flushed at stage end");
  test::check(
    world.registry().get<Velocity>(entity).dx == 3,
    "Query<Read, Write> mutates matching components"
  );

  hierro::World empty_world;
  hierro::Schedule missing;
  missing.add_system(hierro::Stage::Update, [](hierro::Res<int>) {});
  auto status = missing.run_stage(hierro::Stage::Update, empty_world);
  test::check(!status, "missing Res returns an error instead of crashing");
  return hierro::Ok();
}

hierro::Status run_commands_structural() {
  hierro::World world;
  auto entity = world.spawn(Position { 1 });
  hierro::Commands commands;
  commands.emplace<Velocity>(entity, 2);
  commands.flush(world);
  test::check(
    world.registry().get<Velocity>(entity).dx == 2,
    "Commands::emplace applies after flush"
  );
  commands.remove<Position>(entity);
  commands.flush(world);
  test::check(!world.registry().all_of<Position>(entity), "Commands::remove applies after flush");
  commands.despawn(entity);
  commands.flush(world);
  test::check(!world.registry().valid(entity), "Commands::despawn applies after flush");

  bool invoked = false;
  commands.push([&invoked](hierro::World&) { invoked = true; });
  commands.flush(world);
  test::check(invoked && commands.empty(), "Commands::push and empty");
  return hierro::Ok();
}

hierro::Status run_set_topology_and_cycle() {
  std::vector<std::string> order;
  hierro::Schedule schedule;
  schedule.set_parallel(false);
  schedule.configure_set<SetA>(hierro::Stage::Update).after<SetB>();
  schedule
    .add_system(
      hierro::Stage::Update,
      [&order](hierro::Commands& commands) {
        commands.push([&order](hierro::World&) { order.push_back("a"); });
      }
    )
    .in_set<SetA>()
    .named("a");
  schedule
    .add_system(
      hierro::Stage::Update,
      [&order](hierro::Commands& commands) {
        commands.push([&order](hierro::World&) { order.push_back("b"); });
      }
    )
    .in_set<SetB>()
    .named("b");
  hierro::World world;
  RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(order == std::vector<std::string>({ "b", "a" }), "SystemSet after topology");

  hierro::Schedule cycle;
  cycle.add_system(hierro::Stage::Update, [](hierro::World&) {})
    .named("first")
    .after_system("second");
  cycle.add_system(hierro::Stage::Update, [](hierro::World&) {})
    .named("second")
    .after_system("first");
  auto cycle_status = cycle.compile();
  test::check(
    !cycle_status && cycle_status.error().code == hierro::Code::InvalidArgument,
    "system dependency cycles are rejected"
  );
  return hierro::Ok();
}

hierro::Status run_conditions_and_states() {
  bool skipped = false;
  bool downstream = false;
  hierro::Schedule schedule;
  schedule.set_parallel(false);
  schedule.add_system(hierro::Stage::Update, [&skipped](hierro::World&) { skipped = true; })
    .named("skipped")
    .run_if([] { return false; });
  schedule.add_system(
            hierro::Stage::Update,
            [&downstream](hierro::World&) { downstream = true; }
  ).after_system("skipped");
  hierro::World world;
  RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(!skipped && downstream, "run_if skips a system without blocking downstream");

  enum class GameState { Menu, Playing };
  std::vector<std::string> transitions;
  hierro::App app;
  app.init_state(GameState::Menu);
  app.add_on_exit(GameState::Menu, [&transitions] { transitions.push_back("exit_menu"); });
  app.add_on_enter(GameState::Playing, [&transitions] { transitions.push_back("enter_playing"); });
  app.add_system(hierro::Stage::Update, [](hierro::World& world) -> hierro::Status {
    auto* next = world.try_resource<hierro::NextState<GameState>>();
    if (next) {
      next->set(GameState::Playing);
    }
    return hierro::Ok();
  });
  RETURN_IF_ERROR(app.update());
  RETURN_IF_ERROR(app.update());
  test::check(
    transitions == std::vector<std::string>({ "exit_menu", "enter_playing" }),
    "States execute OnExit then OnEnter"
  );

  bool in_playing = false;
  app.add_system(
       hierro::Stage::Update,
       [&](hierro::World&) { in_playing = true; }
  ).run_if(hierro::in_state(GameState::Playing));
  RETURN_IF_ERROR(app.update());
  test::check(in_playing, "in_state gates systems on the current state");
  return hierro::Ok();
}

hierro::Status run_fixed_update() {
  hierro::World world;
  world.insert_resource<hierro::Time>();
  int steps = 0;
  hierro::Schedule schedule;
  schedule.set_parallel(false);
  schedule.add_system(hierro::Stage::FixedUpdate, [&steps](hierro::World&) { ++steps; });
  world.resource<hierro::Time>().delta_seconds = 0.05f;
  RETURN_IF_ERROR(schedule.run_frame(world));
  test::check(steps == 3, "FixedUpdate runs floor(delta/step) steps");
  steps = 0;
  world.resource<hierro::Time>().delta_seconds = 0.5f;
  RETURN_IF_ERROR(schedule.run_frame(world));
  test::check(steps == 4, "FixedUpdate respects max_steps_per_frame");
  return hierro::Ok();
}

hierro::Status run_parallel_execution() {
  hierro::TaskPool pool(2);
  hierro::World world;
  world.insert_resource<Counter>();
  world.insert_resource<OtherCounter>();
  std::mutex mutex;
  std::vector<std::thread::id> ids;
  hierro::Schedule schedule;
  schedule.set_task_pool(&pool);
  schedule.set_parallel(true);
  schedule.add_system(hierro::Stage::Update, [&](hierro::ResMut<Counter>) -> hierro::Status {
    {
      std::lock_guard lock(mutex);
      ids.push_back(std::this_thread::get_id());
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return hierro::Ok();
  });
  schedule.add_system(hierro::Stage::Update, [&](hierro::ResMut<OtherCounter>) -> hierro::Status {
    {
      std::lock_guard lock(mutex);
      ids.push_back(std::this_thread::get_id());
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return hierro::Ok();
  });
  const auto main_thread = std::this_thread::get_id();
  bool main_thread_ok = false;
  schedule
    .add_system(
      hierro::Stage::Update,
      [&](hierro::Commands&) { main_thread_ok = std::this_thread::get_id() == main_thread; }
    )
    .main_thread();
  RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(ids.size() == 2, "parallel schedule runs both systems");
  test::check(ids[0] != ids[1], "independent systems execute on different workers");
  test::check(main_thread_ok, "main_thread systems run on the calling thread");

  std::vector<int> order;
  hierro::World conflict_world;
  conflict_world.insert_resource<Counter>();
  hierro::Schedule conflict_schedule;
  conflict_schedule.set_task_pool(&pool);
  conflict_schedule.set_parallel(true);
  conflict_schedule.add_system(hierro::Stage::Update, [&](hierro::ResMut<Counter> counter) {
    order.push_back(1);
    counter->value = 1;
  });
  conflict_schedule.add_system(hierro::Stage::Update, [&](hierro::ResMut<Counter> counter) {
    order.push_back(2);
    counter->value = 2;
  });
  RETURN_IF_ERROR(conflict_schedule.run_stage(hierro::Stage::Update, conflict_world));
  test::check(order == std::vector<int>({ 1, 2 }), "write-write systems keep registration order");

  hierro::World error_world;
  hierro::Schedule error_schedule;
  error_schedule.set_task_pool(&pool);
  error_schedule.set_parallel(true);
  error_schedule.add_system(hierro::Stage::Update, []() -> hierro::Status {
    return hierro::Internal("parallel failure");
  });
  auto error_status = error_schedule.run_stage(hierro::Stage::Update, error_world);
  test::check(
    !error_status && error_status.error().code == hierro::Code::Internal,
    "parallel system errors propagate"
  );
  return hierro::Ok();
}

hierro::Status run_async() {
  hierro::TaskPool pool(2);
  auto task = pool.spawn_async([]() { return 42; });
  for (int i = 0; i < 1000 && !task.ready(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  test::check(task.ready(), "spawn_async completes in the background");
  auto value = task.try_take();
  test::check(value.has_value() && *value == 42, "AsyncTask::try_take returns the result once");
  test::check(!task.try_take().has_value(), "AsyncTask::try_take consumes the result");

  hierro::TaskPool inline_pool(0);
  bool ran = false;
  inline_pool.submit([&ran] { ran = true; });
  test::check(ran && inline_pool.worker_count() == 0, "zero-worker TaskPool runs inline");
  auto inline_task = inline_pool.spawn_async([] { return 7; });
  test::check(
    inline_task.ready() && inline_task.try_take() == 7,
    "zero-worker spawn_async completes synchronously"
  );
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_typed_params());
  EXIT_IF_ERROR(run_commands_structural());
  EXIT_IF_ERROR(run_set_topology_and_cycle());
  EXIT_IF_ERROR(run_conditions_and_states());
  EXIT_IF_ERROR(run_fixed_update());
  EXIT_IF_ERROR(run_parallel_execution());
  EXIT_IF_ERROR(run_async());
  return test::report();
}

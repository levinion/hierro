#include "hierro/core.hpp"
#include "hierro/core/parallel.hpp"
#include "hierro/core/state.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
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

hierro::Status run_world_access() {
  hierro::World world;
  world.insert_resource<int>(7);
  world.insert_resource<float>(2.f);
  const auto entity = world.spawn(Position { 1 }, Velocity { 2 });
  hierro::Schedule schedule;
  schedule.set_parallel(false);
  schedule
    .add_system(
      hierro::Stage::Update,
      [](hierro::World& target, hierro::Commands& commands) -> hierro::Status {
        auto* read = target.try_resource<int>();
        auto* write = target.try_resource<float>();
        if (!read || !write) {
          return hierro::FailedPrecondition("test resources are missing");
        }
        *write += float(*read);
        if (!target.try_resource<double>()) {
          commands.push([](hierro::World& next) { next.insert_resource<int>(13); });
        }
        target.registry().view<Position, Velocity>().each(
          [](const Position& position, Velocity& velocity) { velocity.dx += position.x; }
        );
        return hierro::Ok();
      }
    )
    .reads<int, Position>()
    .writes<float, Velocity>();
  RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(world.resource<float>() == 9.f, "explicit world reads/writes update resources");
  test::check(world.resource<int>() == 13, "Commands are flushed at stage end");
  test::check(
    world.registry().get<Velocity>(entity).dx == 3,
    "raw EnTT views mutate matching components"
  );
  return hierro::Ok();
}

hierro::Status run_commands_structural() {
  hierro::World world;
  const auto entity = world.spawn(Position { 1 });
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
      [&order](hierro::World&, hierro::Commands& commands) {
        commands.push([&order](hierro::World&) { order.push_back("a"); });
      }
    )
    .in_set<SetA>()
    .named("a");
  schedule
    .add_system(
      hierro::Stage::Update,
      [&order](hierro::World&, hierro::Commands& commands) {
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
    .run_if([](const hierro::World&) { return false; });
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
  app.add_system(hierro::Stage::Update, [](hierro::World& target) -> hierro::Status {
    auto* next = target.try_resource<hierro::NextState<GameState>>();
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
  schedule
    .add_system(
      hierro::Stage::Update,
      [&](hierro::World& target) -> hierro::Status {
        {
          std::lock_guard lock(mutex);
          ids.push_back(std::this_thread::get_id());
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        target.resource<Counter>().value = 1;
        return hierro::Ok();
      }
    )
    .writes<Counter>();
  schedule
    .add_system(
      hierro::Stage::Update,
      [&](hierro::World& target) -> hierro::Status {
        {
          std::lock_guard lock(mutex);
          ids.push_back(std::this_thread::get_id());
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        target.resource<OtherCounter>().value = 1;
        return hierro::Ok();
      }
    )
    .writes<OtherCounter>();
  const auto main_thread = std::this_thread::get_id();
  bool main_thread_ok = false;
  schedule
    .add_system(
      hierro::Stage::Update,
      [&](hierro::World&, hierro::Commands&) {
        main_thread_ok = std::this_thread::get_id() == main_thread;
      }
    )
    .main_thread();
  RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(ids.size() == 2, "explicit independent systems run in one wavefront");
  test::check(ids[0] != ids[1], "independent systems execute on different workers");
  test::check(main_thread_ok, "main_thread systems run on the calling thread");

  std::vector<int> order;
  hierro::World conflict_world;
  conflict_world.insert_resource<Counter>();
  hierro::Schedule conflict_schedule;
  conflict_schedule.set_task_pool(&pool);
  conflict_schedule.set_parallel(true);
  conflict_schedule
    .add_system(
      hierro::Stage::Update,
      [&](hierro::World& target) {
        order.push_back(1);
        target.resource<Counter>().value = 1;
      }
    )
    .writes<Counter>();
  conflict_schedule
    .add_system(
      hierro::Stage::Update,
      [&](hierro::World& target) {
        order.push_back(2);
        target.resource<Counter>().value = 2;
      }
    )
    .writes<Counter>();
  RETURN_IF_ERROR(conflict_schedule.run_stage(hierro::Stage::Update, conflict_world));
  test::check(order == std::vector<int>({ 1, 2 }), "write-write systems keep registration order");

  std::vector<int> default_order;
  hierro::Schedule default_schedule;
  default_schedule.set_task_pool(&pool);
  default_schedule.set_parallel(true);
  default_schedule.add_system(hierro::Stage::Update, [&](hierro::World&) {
    default_order.push_back(1);
  });
  default_schedule.add_system(hierro::Stage::Update, [&](hierro::World&) {
    default_order.push_back(2);
  });
  hierro::World default_world;
  RETURN_IF_ERROR(default_schedule.run_stage(hierro::Stage::Update, default_world));
  test::check(
    default_order == std::vector<int>({ 1, 2 }),
    "systems without explicit access declarations remain exclusive and serial"
  );

  hierro::World error_world;
  hierro::Schedule error_schedule;
  error_schedule.set_task_pool(&pool);
  error_schedule.set_parallel(true);
  error_schedule.add_system(hierro::Stage::Update, [](hierro::World&) -> hierro::Status {
    return hierro::Internal("parallel failure");
  });
  auto error_status = error_schedule.run_stage(hierro::Stage::Update, error_world);
  test::check(
    !error_status && error_status.error().code == hierro::Code::Internal,
    "parallel system errors propagate"
  );
  return hierro::Ok();
}

hierro::Status run_parallel_primitives() {
  hierro::TaskPool pool(4);
  std::vector<uint32_t> values(4096, 0);
  pool.parallel_for(values.size(), 32, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      values[i] = static_cast<uint32_t>(i + 1);
    }
  });
  bool all_values = true;
  for (size_t i = 0; i < values.size(); ++i) {
    all_values = all_values && values[i] == i + 1;
  }
  test::check(all_values, "parallel_for covers every range exactly once");

  hierro::TaskPool inline_pool(0);
  std::vector<int> small(8, 0);
  inline_pool.parallel_for(small.size(), 32, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      small[i] = 1;
    }
  });
  test::check(
    std::all_of(small.begin(), small.end(), [](int value) { return value == 1; }),
    "parallel_for falls back to the calling thread for small batches"
  );

  hierro::World world;
  for (int i = 0; i < 4096; ++i) {
    world.spawn(Position { 0 });
  }
  auto view = world.registry().view<Position>();
  hierro::parallel_each(&pool, view, 32, [](entt::entity, Position& position) { ++position.x; });
  size_t updated = 0;
  world.registry().view<Position>().each([&](const Position& position) {
    if (position.x == 1) {
      ++updated;
    }
  });
  test::check(updated == 4096, "parallel_each updates every matching entity without gaps");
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
  EXIT_IF_ERROR(run_world_access());
  EXIT_IF_ERROR(run_commands_structural());
  EXIT_IF_ERROR(run_set_topology_and_cycle());
  EXIT_IF_ERROR(run_conditions_and_states());
  EXIT_IF_ERROR(run_fixed_update());
  EXIT_IF_ERROR(run_parallel_execution());
  EXIT_IF_ERROR(run_parallel_primitives());
  EXIT_IF_ERROR(run_async());
  return test::report();
}

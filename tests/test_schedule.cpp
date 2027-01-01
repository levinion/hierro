#include "hierro/core.hpp"
#include "hierro/core/base/parallel.hpp"
#include "hierro/core/ecs/state.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "check.hpp"

namespace {

struct Position {
  int x = 0;
};

struct Velocity {
  int dx = 0;
};

struct SetA {};

struct SetB {};

struct GrandParentSet {};

struct ParentSet {};

struct ChildSet {};

struct OtherSet {};

hierro::Status run_world_access() {
  hierro::World world;
  world.insert_resource<int>(7);
  world.insert_resource<float>(2.f);
  const auto entity = world.spawn(Position { 1 }, Velocity { 2 });
  hierro::Schedule schedule;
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
    );
  HIERRO_RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(world.resource<float>() == 9.f, "world mutations update resources");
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
  HIERRO_RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(order == std::vector<std::string>({ "b", "a" }), "SystemSet after topology");

  hierro::Schedule cycle;
  auto first = cycle.add_system(hierro::Stage::Update, [](hierro::World&) {}).named("first");
  auto second = cycle.add_system(hierro::Stage::Update, [](hierro::World&) {}).named("second");
  first.after(second.id());
  second.after(first.id());
  auto cycle_status = cycle.compile();
  test::check(
    !cycle_status && cycle_status.error().code == hierro::Code::InvalidArgument
      && cycle_status.error().message == "system dependency cycle detected",
    "system dependency cycles are rejected"
  );
  return hierro::Ok();
}

hierro::Status run_typed_system_ordering() {
  std::vector<std::string> before_order;
  {
    hierro::Schedule schedule;
    auto second =
      schedule.add_system(hierro::Stage::Update, [&before_order](hierro::World&) {
        before_order.push_back("second");
      })
        .named("second");
    auto first =
      schedule.add_system(hierro::Stage::Update, [&before_order](hierro::World&) {
        before_order.push_back("first");
      })
        .named("first");
    first.before(second.id());
    hierro::World world;
    HIERRO_RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
    test::check(
      before_order == std::vector<std::string>({ "first", "second" }),
      "SystemId::before orders a system before another"
    );
  }

  std::vector<std::string> after_order;
  {
    hierro::Schedule schedule;
    auto first =
      schedule.add_system(hierro::Stage::Update, [&after_order](hierro::World&) {
        after_order.push_back("first");
      })
        .named("first");
    auto second =
      schedule.add_system(hierro::Stage::Update, [&after_order](hierro::World&) {
        after_order.push_back("second");
      })
        .named("second");
    first.after(second.id());
    hierro::World world;
    HIERRO_RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
    test::check(
      after_order == std::vector<std::string>({ "second", "first" }),
      "SystemId::after orders a system after another"
    );
  }

  std::vector<std::string> chain_order;
  {
    hierro::Schedule schedule;
    hierro::World world;
    const auto entity = world.spawn();
    schedule
      .add_system(
        hierro::Stage::Update,
        [&chain_order, entity](hierro::World&, hierro::Commands& commands) {
          chain_order.push_back("a");
          commands.emplace<Position>(entity, 7);
        }
      )
      .then([&chain_order, entity](hierro::World& target) {
        chain_order.push_back(
          target.registry().all_of<Position>(entity) ? "b" : "b_missing"
        );
      })
      .then([&chain_order](hierro::World&) { chain_order.push_back("c"); });
    HIERRO_RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
    test::check(
      chain_order == std::vector<std::string>({ "a", "b", "c" }),
      "then chains systems and flushes Commands between them"
    );
  }
  return hierro::Ok();
}

hierro::Status run_nested_sets() {
  std::vector<std::string> order;
  bool enabled = true;
  int child_runs = 0;
  hierro::Schedule schedule;
  schedule.configure_set<GrandParentSet>(hierro::Stage::Update)
    .before<OtherSet>()
    .run_if([&enabled](const hierro::World&) { return enabled; });
  schedule.configure_set<ParentSet>(hierro::Stage::Update).in_set<GrandParentSet>();
  schedule.configure_set<ChildSet>(hierro::Stage::Update).in_set<ParentSet>();
  schedule.configure_set<OtherSet>(hierro::Stage::Update);
  schedule
    .add_system(hierro::Stage::Update, [&order](hierro::World&) { order.push_back("other"); })
    .in_set<OtherSet>();
  schedule
    .add_system(
      hierro::Stage::Update,
      [&order, &child_runs](hierro::World&) {
        order.push_back("child");
        ++child_runs;
      }
    )
    .in_set<ChildSet>();

  hierro::World world;
  HIERRO_RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(
    order == std::vector<std::string>({ "child", "other" }),
    "nested in_set inherits parent set ordering"
  );
  test::check(child_runs == 1, "nested in_set runs a child system when inherited run_if passes");

  enabled = false;
  order.clear();
  HIERRO_RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(
    order == std::vector<std::string>({ "other" }) && child_runs == 1,
    "nested in_set inherits parent set run_if"
  );

  hierro::Schedule cycle;
  cycle.configure_set<SetA>(hierro::Stage::Update).in_set<SetB>();
  cycle.configure_set<SetB>(hierro::Stage::Update).in_set<SetA>();
  auto status = cycle.compile();
  test::check(
    !status && status.error().code == hierro::Code::InvalidArgument
      && status.error().message == "system set hierarchy cycle detected",
    "system set hierarchy cycles are rejected"
  );
  return hierro::Ok();
}

hierro::Status run_conditions_and_states() {
  bool skipped = false;
  bool downstream = false;
  hierro::Schedule schedule;
  auto skipped_system =
    schedule.add_system(hierro::Stage::Update, [&skipped](hierro::World&) { skipped = true; })
      .named("skipped")
      .run_if([](const hierro::World&) { return false; });
  schedule
    .add_system(
      hierro::Stage::Update,
      [&downstream](hierro::World&) { downstream = true; }
    )
    .after(skipped_system.id());
  hierro::World world;
  HIERRO_RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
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
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    transitions == std::vector<std::string>({ "exit_menu", "enter_playing" }),
    "States execute OnExit then OnEnter"
  );

  bool in_playing = false;
  app.add_system(
       hierro::Stage::Update,
       [&](hierro::World&) { in_playing = true; }
  ).run_if(hierro::in_state(GameState::Playing));
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(in_playing, "in_state gates systems on the current state");
  return hierro::Ok();
}

hierro::Status run_fixed_update() {
  hierro::World world;
  world.insert_resource<hierro::Time>();
  int steps = 0;
  hierro::Schedule schedule;
  schedule.add_system(hierro::Stage::FixedUpdate, [&steps](hierro::World&) { ++steps; });
  world.resource<hierro::Time>().delta_seconds = 0.05f;
  HIERRO_RETURN_IF_ERROR(schedule.run_frame(world));
  test::check(steps == 3, "FixedUpdate runs floor(delta/step) steps");
  steps = 0;
  world.resource<hierro::Time>().delta_seconds = 0.5f;
  HIERRO_RETURN_IF_ERROR(schedule.run_frame(world));
  test::check(steps == 4, "FixedUpdate respects max_steps_per_frame");
  return hierro::Ok();
}

hierro::Status run_serial_error_propagation() {
  hierro::World world;
  hierro::Schedule schedule;
  schedule.add_system(hierro::Stage::Update, [](hierro::World&) -> hierro::Status {
    return hierro::Internal("system failure");
  });
  auto status = schedule.run_stage(hierro::Stage::Update, world);
  test::check(
    !status && status.error().code == hierro::Code::Internal,
    "system errors propagate"
  );
  return hierro::Ok();
}


hierro::Status run_change_tick_pruning() {
  struct Tracked {
    int value = 0;
  };

  hierro::World world;
  auto& tracker = world.enable_change_tracking<Tracked>();
  const auto entity = world.spawn(Tracked { 1 });
  world.registry().remove<Tracked>(entity);
  hierro::ChangeCursor cursor;
  test::check(
    tracker.any_removed_since(cursor),
    "removed components are visible to a change cursor"
  );

  std::vector<uint64_t> observed_ticks;
  hierro::Schedule schedule;
  const auto observe_tick = [&observed_ticks](hierro::World& world) {
    observed_ticks.push_back(world.change_tick());
  };
  schedule.add_system(hierro::Stage::Update, observe_tick);
  schedule.add_system(hierro::Stage::Update, observe_tick);

  HIERRO_RETURN_IF_ERROR(schedule.run_frame(world));
  HIERRO_RETURN_IF_ERROR(schedule.run_frame(world));
  test::check(
    observed_ticks.size() == 4 && observed_ticks[0] < observed_ticks[1]
      && observed_ticks[1] < observed_ticks[2] && observed_ticks[2] < observed_ticks[3],
    "Schedule::run_frame advances a change tick before each system"
  );
  test::check(
    tracker.any_removed_since(cursor),
    "recent removals survive while the frame tick window is still open"
  );

  HIERRO_RETURN_IF_ERROR(schedule.run_frame(world));
  test::check(
    !tracker.any_removed_since(cursor),
    "stale removed entries are pruned once frame ticks advance past them"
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

int suite_schedule() {
  HIERRO_EXIT_IF_ERROR(run_world_access());
  HIERRO_EXIT_IF_ERROR(run_commands_structural());
  HIERRO_EXIT_IF_ERROR(run_set_topology_and_cycle());
  HIERRO_EXIT_IF_ERROR(run_typed_system_ordering());
  HIERRO_EXIT_IF_ERROR(run_nested_sets());
  HIERRO_EXIT_IF_ERROR(run_conditions_and_states());
  HIERRO_EXIT_IF_ERROR(run_fixed_update());
  HIERRO_EXIT_IF_ERROR(run_change_tick_pruning());
  HIERRO_EXIT_IF_ERROR(run_serial_error_propagation());
  HIERRO_EXIT_IF_ERROR(run_parallel_primitives());
  HIERRO_EXIT_IF_ERROR(run_async());
  return 0;
}

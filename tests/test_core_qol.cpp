#include "hierro/core.hpp"
#include <cmath>
#include <cstdint>
#include <vector>

#include "check.hpp"

namespace {

struct RequiredA {
  int value = 0;
};

struct RequiredB {
  int value = 0;
};

struct EntityTag {
  int value = 0;
};

enum class QolState { A, B };

struct ValueEvent {
  int value = 0;
};

struct NestedEvent {
  int value = 0;
};

struct RegistrationEvent {};

bool approx(float a, float b) {
  return std::fabs(a - b) < 0.0001f;
}

hierro::Status run_required_components() {
  hierro::World world;
  const auto existing_entity = world.spawn(RequiredA { 4 });
  world.register_required<RequiredA, RequiredB>();
  world.register_required<RequiredA, RequiredB>();

  const auto auto_entity = world.spawn(RequiredA { 1 });
  test::check(
    world.registry().all_of<RequiredB>(auto_entity),
    "register_required inserts the default required component"
  );
  test::check(
    world.registry().get<RequiredB>(auto_entity).value == 0,
    "register_required inserts a value-initialized required component"
  );
  test::check(
    world.registry().all_of<RequiredB>(existing_entity),
    "register_required backfills required components on existing entities"
  );

  const auto b_first = world.spawn(RequiredB { 42 }, RequiredA { 2 });
  const auto a_first = world.spawn(RequiredA { 3 }, RequiredB { 42 });
  test::check(
    world.registry().get<RequiredB>(b_first).value == 42,
    "World::spawn preserves an explicit required component passed before its dependent"
  );
  test::check(
    world.registry().get<RequiredB>(a_first).value == 42,
    "World::spawn preserves an explicit required component passed after its dependent"
  );
  return hierro::Ok();
}

hierro::Status run_time_and_timer() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.25f);
  RETURN_IF_ERROR(app.update());

  auto& time = app.world().resource<hierro::Time>();
  test::check(approx(time.unscaled_delta_seconds, 0.25f), "Time records the unscaled delta");
  test::check(approx(time.delta_seconds, 0.25f), "Time defaults to a 1.0 time scale");
  test::check(time.time_scale == 1.f && !time.paused, "Time defaults are backward compatible");

  time.time_scale = 0.5f;
  RETURN_IF_ERROR(app.update());
  test::check(approx(time.delta_seconds, 0.125f), "Time scales delta_seconds");
  test::check(approx(time.unscaled_delta_seconds, 0.25f), "Time keeps the unscaled delta separate");

  time.time_scale = -2.f;
  RETURN_IF_ERROR(app.update());
  test::check(time.delta_seconds == 0.f, "Time clamps a negative time scale to zero");

  time.time_scale = 1.f;
  const double elapsed_before_pause = time.elapsed_seconds;
  const double unscaled_before_pause = time.unscaled_elapsed_seconds;
  time.paused = true;
  RETURN_IF_ERROR(app.update());
  test::check(time.delta_seconds == 0.f, "Paused Time reports a zero scaled delta");
  test::check(
    time.elapsed_seconds == elapsed_before_pause,
    "Paused Time freezes scaled elapsed time"
  );
  test::check(
    time.unscaled_elapsed_seconds > unscaled_before_pause,
    "Paused Time keeps advancing unscaled elapsed time"
  );

  auto once = hierro::Timer::from_seconds(1.f);
  once.tick(0.5f);
  test::check(
    !once.just_finished() && !once.finished() && approx(once.fraction(), 0.5f),
    "Once timer reports progress before its duration"
  );
  once.tick(0.5f);
  test::check(
    once.just_finished() && once.finished() && once.times_finished_this_tick() == 1,
    "Once timer just_finished fires on the finishing tick"
  );
  once.tick(0.25f);
  test::check(
    !once.just_finished() && once.finished() && once.times_finished_this_tick() == 0,
    "Once timer stays finished without firing again"
  );
  once.reset();
  test::check(
    !once.finished() && !once.just_finished() && once.times_finished_this_tick() == 0
      && once.fraction() == 0.f,
    "Timer::reset clears the Once timer state"
  );

  auto repeating = hierro::Timer::from_seconds(0.5f, hierro::TimerMode::Repeating);
  repeating.tick(1.2f);
  test::check(
    repeating.times_finished_this_tick() >= 2,
    "Repeating timer reports multiple completions in one tick"
  );
  test::check(
    repeating.just_finished() && repeating.finished(),
    "Repeating timer flags the tick that crossed its duration"
  );
  test::check(
    approx(repeating.fraction(), 0.4f),
    "Repeating timer wraps its fraction after complete cycles"
  );
  return hierro::Ok();
}

hierro::Status run_state_scoped() {
  hierro::App app;
  app.add_state(QolState::A);
  auto& world = app.world();

  const auto scoped_root = world.spawn(hierro::StateScoped<QolState> { QolState::A });
  const auto scoped_child = world.spawn(hierro::StateScoped<QolState> { QolState::A });
  const auto unscoped_child = world.spawn();
  world.set_parent(scoped_child, scoped_root);
  world.set_parent(unscoped_child, scoped_root);
  const auto keep_new_state = world.spawn(hierro::StateScoped<QolState> { QolState::B });
  const auto keep_unscoped = world.spawn();

  std::vector<int> transitions;
  bool exit_saw_scoped = false;
  bool enter_saw_scoped_gone = false;
  app.add_on_exit(QolState::A, [&](hierro::World& target) -> hierro::Status {
    exit_saw_scoped = target.registry().valid(scoped_root);
    transitions.push_back(1);
    return hierro::Ok();
  });
  app.add_on_enter(QolState::B, [&](hierro::World& target) -> hierro::Status {
    enter_saw_scoped_gone = !target.registry().valid(scoped_root);
    transitions.push_back(2);
    return hierro::Ok();
  });

  world.resource<hierro::NextState<QolState>>().set(QolState::B);
  RETURN_IF_ERROR(app.update());

  test::check(
    transitions == std::vector<int> { 1, 2 },
    "StateScoped transition runs OnExit before OnEnter"
  );
  test::check(exit_saw_scoped, "StateScoped entities exist during OnExit");
  test::check(enter_saw_scoped_gone, "StateScoped cleanup runs before OnEnter");
  test::check(
    !world.registry().valid(scoped_root) && !world.registry().valid(scoped_child),
    "StateScoped recursively despawns the outgoing state subtree"
  );
  test::check(
    !world.registry().valid(unscoped_child),
    "StateScoped recursive cleanup includes unscoped descendants"
  );
  test::check(
    world.registry().valid(keep_new_state),
    "StateScoped preserves entities belonging to the incoming state"
  );
  test::check(
    world.registry().valid(keep_unscoped),
    "StateScoped preserves unrelated unscoped entities"
  );
  return hierro::Ok();
}

hierro::Status run_entity_mut_and_children() {
  hierro::World world;
  std::vector<entt::entity> children;
  std::vector<entt::entity> grandchildren;

  auto root =
    world.spawn_empty().insert(EntityTag { 1 }).with_children([&](hierro::ChildBuilder& parent) {
      children.push_back(parent.spawn(EntityTag { 2 }).id());
      children.push_back(parent.spawn().insert(EntityTag { 3 }).id());
    });

  test::check(
    world.registry().valid(root.id()) && world.registry().all_of<EntityTag>(root.id()),
    "EntityMut::insert attaches components to a spawned entity"
  );
  test::check(
    world.registry().get<EntityTag>(root.id()).value == 1,
    "EntityMut::insert writes component values"
  );
  test::check(
    children.size() == 2 && world.registry().get<hierro::Children>(root.id()).entities.size() == 2,
    "ChildBuilder::with_children attaches spawned children"
  );

  if (children.size() == 2) {
    test::check(
      world.registry().get<hierro::Parent>(children[0]).entity == root.id()
        && world.registry().get<hierro::Parent>(children[1]).entity == root.id(),
      "ChildBuilder::spawn records bidirectional hierarchy links"
    );
    world.entity(children[0]).with_children([&](hierro::ChildBuilder& parent) {
      grandchildren.push_back(parent.spawn(EntityTag { 4 }).id());
    });
    test::check(
      grandchildren.size() == 1
        && world.registry().get<hierro::Parent>(grandchildren[0]).entity == children[0],
      "EntityMut::with_children can build deeper subtrees"
    );
  }

  const auto removable = world.spawn(EntityTag { 5 });
  world.entity(removable).remove<EntityTag>();
  test::check(
    !world.registry().all_of<EntityTag>(removable),
    "EntityMut::remove removes a component"
  );

  root.despawn_recursive();
  test::check(!world.registry().valid(root.id()), "EntityMut::despawn_recursive removes the root");
  for (const auto child : children) {
    test::check(!world.registry().valid(child), "despawn_recursive removes child entities");
  }
  for (const auto grandchild : grandchildren) {
    test::check(!world.registry().valid(grandchild), "despawn_recursive removes grandchildren");
  }
  return hierro::Ok();
}

hierro::Status run_observers() {
  hierro::World world;
  std::vector<int> ordered;
  std::vector<entt::entity> targets;
  world.observe<ValueEvent>([&](hierro::World&, const ValueEvent& event) {
    ordered.push_back(event.value);
  });
  world.observe<ValueEvent>([&](hierro::World&, entt::entity target, const ValueEvent& event) {
    ordered.push_back(event.value + 10);
    targets.push_back(target);
  });

  const auto target = world.spawn();
  world.trigger(ValueEvent { 1 });
  world.trigger(target, ValueEvent { 2 });
  test::check(
    ordered == std::vector<int> { 1, 11, 2, 12 },
    "observe/trigger dispatches both signatures in registration order"
  );
  test::check(
    targets.size() == 2 && targets[0] == entt::null && targets[1] == target,
    "trigger forwards entt::null or the explicit target entity"
  );

  int nested_value = 0;
  bool nested_triggered = false;
  world.observe<NestedEvent>([&](hierro::World&, const NestedEvent& event) {
    nested_value += event.value;
  });
  world.observe<ValueEvent>([&](hierro::World& w, const ValueEvent& event) {
    if (!nested_triggered && event.value == 5) {
      nested_triggered = true;
      w.trigger(NestedEvent { event.value + 1 });
    }
  });
  world.trigger(ValueEvent { 5 });
  test::check(
    nested_triggered && nested_value == 6,
    "observers can trigger nested events synchronously"
  );

  int dynamic_hits = 0;
  world.observe<RegistrationEvent>([&](hierro::World& w, const RegistrationEvent&) {
    w.observe<RegistrationEvent>([&](hierro::World&, const RegistrationEvent&) { ++dynamic_hits; });
  });
  world.trigger(RegistrationEvent {});
  test::check(
    dynamic_hits == 0,
    "an observer registered during dispatch is excluded from the current snapshot"
  );
  world.trigger(RegistrationEvent {});
  test::check(
    dynamic_hits == 1,
    "an observer registered during dispatch participates in the next dispatch"
  );
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_required_components());
  EXIT_IF_ERROR(run_time_and_timer());
  EXIT_IF_ERROR(run_state_scoped());
  EXIT_IF_ERROR(run_entity_mut_and_children());
  EXIT_IF_ERROR(run_observers());
  return test::report();
}

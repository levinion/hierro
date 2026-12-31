#include "hierro/core.hpp"
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include "check.hpp"

namespace {

struct RequiredA {
  int value = 0;
};

struct RequiredB {
  int value = 0;
};

struct RequiredC {
  int value = 0;
};

struct EntityTag {
  int value = 0;
};

struct FacadePosition {
  int x = 0;
};

struct FacadeVelocity {
  int dx = 0;
};

struct FacadeTracked {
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

  world.register_required<RequiredB, RequiredC>();
  const auto transitive = world.spawn(RequiredA { 5 });
  test::check(
    world.registry().all_of<RequiredB, RequiredC>(transitive),
    "register_required resolves transitive requirements during spawn"
  );
  const auto explicit_transitive = world.spawn(RequiredC { 77 }, RequiredA { 6 });
  test::check(
    world.registry().get<RequiredC>(explicit_transitive).value == 77,
    "transitive requirements never overwrite explicit component values"
  );

  hierro::App app;
  app.add_plugin<hierro::TransformPlugin>();
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto& app_world = app.world();
  const auto transform_entity =
    app_world.spawn(hierro::Transform::from_xyz(1.f, 2.f, 3.f));
  test::check(
    app_world.registry().all_of<hierro::GlobalTransform>(transform_entity),
    "TransformPlugin attaches GlobalTransform on Transform spawn"
  );
  test::check(
    app_world.registry().get<hierro::Transform>(transform_entity).position
      == glm::vec3(1.f, 2.f, 3.f),
    "Transform -> GlobalTransform requirement preserves explicit Transform values"
  );
  const auto visible_entity = app_world.spawn(hierro::Visibility::Hidden);
  test::check(
    app_world.registry().all_of<hierro::InheritedVisibility>(visible_entity),
    "TransformPlugin attaches InheritedVisibility on Visibility spawn"
  );
  return hierro::Ok();
}

hierro::Status run_transform_propagation() {
  hierro::App app;
  app.add_plugin<hierro::TransformPlugin>();
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto& world = app.world();

  const auto root = world.spawn(hierro::Transform::from_xyz(1.f, 0.f, 0.f));
  const auto child = world.spawn(hierro::Transform::from_xyz(2.f, 0.f, 0.f));
  const auto grandchild = world.spawn(hierro::Transform::from_xyz(3.f, 0.f, 0.f));
  const auto leaf = world.spawn(hierro::Transform::from_xyz(4.f, 0.f, 0.f));
  world.set_parent(child, root);
  world.set_parent(grandchild, child);
  world.set_parent(leaf, grandchild);

  HIERRO_RETURN_IF_ERROR(app.update());
  const auto global_x = [&](entt::entity entity) {
    return world.get<hierro::GlobalTransform>(entity).matrix[3].x;
  };
  test::check(
    approx(global_x(root), 1.f) && approx(global_x(child), 3.f)
      && approx(global_x(grandchild), 6.f) && approx(global_x(leaf), 10.f),
    "incremental transform propagation composes a multi-level chain"
  );

  world.modify<hierro::Transform>(root, [](hierro::Transform& transform) {
    transform.position = { 5.f, 0.f, 0.f };
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    approx(global_x(root), 5.f) && approx(global_x(child), 7.f)
      && approx(global_x(grandchild), 10.f) && approx(global_x(leaf), 14.f),
    "moving a chain root updates every descendant in one frame"
  );

  const auto cycle_a = world.spawn(hierro::Transform::from_xyz(1.f, 0.f, 0.f));
  const auto cycle_b = world.spawn(hierro::Transform::from_xyz(2.f, 0.f, 0.f));
  world.registry().emplace_or_replace<hierro::Parent>(
    cycle_a,
    hierro::Parent { cycle_b }
  );
  world.registry().emplace_or_replace<hierro::Parent>(
    cycle_b,
    hierro::Parent { cycle_a }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    world.registry().all_of<hierro::GlobalTransform>(cycle_a)
      && world.registry().all_of<hierro::GlobalTransform>(cycle_b),
    "incremental transform propagation terminates on Parent cycles"
  );

  hierro::update_world_transforms(world.registry());
  test::check(
    world.registry().all_of<hierro::GlobalTransform>(cycle_a)
      && world.registry().all_of<hierro::GlobalTransform>(cycle_b),
    "full transform propagation terminates on Parent cycles"
  );
  return hierro::Ok();
}

hierro::Status run_time_and_timer() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.25f);
  HIERRO_RETURN_IF_ERROR(app.update());

  auto& time = app.world().resource<hierro::Time>();
  test::check(approx(time.unscaled_delta_seconds, 0.25f), "Time records the unscaled delta");
  test::check(approx(time.delta_seconds, 0.25f), "Time defaults to a 1.0 time scale");
  test::check(time.time_scale == 1.f && !time.paused, "Time defaults are backward compatible");

  time.time_scale = 0.5f;
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(approx(time.delta_seconds, 0.125f), "Time scales delta_seconds");
  test::check(approx(time.unscaled_delta_seconds, 0.25f), "Time keeps the unscaled delta separate");

  time.time_scale = -2.f;
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(time.delta_seconds == 0.f, "Time clamps a negative time scale to zero");

  time.time_scale = 1.f;
  const double elapsed_before_pause = time.elapsed_seconds;
  const double unscaled_before_pause = time.unscaled_elapsed_seconds;
  time.paused = true;
  HIERRO_RETURN_IF_ERROR(app.update());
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
  HIERRO_RETURN_IF_ERROR(app.update());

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
    "an observer registered during dispatch is excluded from the current readback"
  );
  world.trigger(RegistrationEvent {});
  test::check(
    dynamic_hits == 1,
    "an observer registered during dispatch participates in the next dispatch"
  );

  int nested_registration_hits = 0;
  bool nested_registration_done = false;
  world.observe<NestedEvent>([&](hierro::World& w, const NestedEvent&) {
    if (nested_registration_done) {
      return;
    }
    nested_registration_done = true;
    w.observe<NestedEvent>([&](hierro::World&, const NestedEvent&) {
      ++nested_registration_hits;
    });
  });
  world.observe<NestedEvent>([&](hierro::World& w, const NestedEvent& event) {
    if (event.value == 2) {
      w.observe<NestedEvent>([&](hierro::World&, const NestedEvent&) {
        ++nested_registration_hits;
      });
    }
  });
  world.trigger(NestedEvent { 1 });
  world.trigger(NestedEvent { 0 });
  test::check(
    nested_registration_hits == 1,
    "nested observers registered during dispatch fire only after unwinding"
  );
  world.trigger(NestedEvent { 2 });
  test::check(
    nested_registration_hits == 2,
    "observers registered by nested triggers participate in later dispatches"
  );
  return hierro::Ok();
}

hierro::Status run_world_facade() {
  hierro::World world;
  const auto entity = world.spawn(FacadePosition { 3 }, FacadeVelocity { 4 });

  test::check(world.valid(entity), "World::valid reports live entities");
  test::check(world.has<FacadePosition>(entity), "World::has checks one component");
  test::check(
    world.has<FacadePosition, FacadeVelocity>(entity),
    "World::has checks several components"
  );
  test::check(!world.has<FacadePosition, int>(entity), "World::has rejects missing components");
  test::check(
    world.any_of<FacadeVelocity, int>(entity),
    "World::any_of checks alternative components"
  );
  test::check(!world.any_of<int, float>(entity), "World::any_of rejects absent components");

  const hierro::World& const_world = world;
  test::check(const_world.valid(entity), "const World::valid reports live entities");
  test::check(const_world.has<FacadePosition>(entity), "const World::has checks components");
  test::check(
    const_world.any_of<FacadeVelocity>(entity),
    "const World::any_of checks components"
  );
  test::check(
    const_world.get<FacadePosition>(entity).x == 3,
    "const World::get reads components"
  );
  const FacadePosition* const_position = const_world.try_get<FacadePosition>(entity);
  test::check(
    const_position != nullptr && const_position->x == 3,
    "const World::try_get reads components"
  );
  test::check(
    const_world.try_get<int>(entity) == nullptr,
    "const World::try_get is null for missing components"
  );

  const auto dormant = world.spawn(FacadePosition { 9 });
  world.despawn(dormant);
  test::check(!world.valid(dormant), "World::valid rejects despawned entities");
  test::check(!world.has<FacadePosition>(dormant), "World::has is false for despawned entities");
  test::check(
    !world.any_of<FacadePosition>(dormant),
    "World::any_of is false for despawned entities"
  );
  test::check(
    world.try_get<FacadePosition>(dormant) == nullptr,
    "World::try_get is null for despawned entities"
  );
  test::check(
    world.try_get<FacadePosition>(entt::null) == nullptr,
    "World::try_get is null for invalid entities"
  );

  const auto mutated = world.spawn();
  auto& emplaced = world.emplace<FacadePosition>(mutated, 7);
  test::check(
    emplaced.x == 7 && world.has<FacadePosition>(mutated),
    "World::emplace adds components"
  );
  auto& replaced = world.emplace_or_replace<FacadePosition>(mutated, 11);
  test::check(
    replaced.x == 11 && world.get<FacadePosition>(mutated).x == 11,
    "World::emplace_or_replace replaces components"
  );
  auto& inserted = world.emplace_or_replace<FacadeVelocity>(mutated, 2);
  test::check(
    inserted.dx == 2 && world.has<FacadeVelocity>(mutated),
    "World::emplace_or_replace adds missing components"
  );
  world.remove<FacadePosition, FacadeVelocity>(mutated);
  test::check(
    !world.has<FacadePosition>(mutated) && !world.has<FacadeVelocity>(mutated),
    "World::remove removes components"
  );
  world.remove<FacadePosition>(mutated);
  world.remove<FacadePosition>(entt::null);

  world.view<FacadePosition, FacadeVelocity>().each(
    [](FacadePosition& position, FacadeVelocity& velocity) { position.x += velocity.dx; }
  );
  test::check(
    world.get<FacadePosition>(entity).x == 7,
    "World::view mutates matching components"
  );

  int const_view_count = 0;
  bool const_view_ok = true;
  const_world.view<FacadePosition, FacadeVelocity>().each(
    [&](const FacadePosition& position, const FacadeVelocity& velocity) {
      const_view_ok = const_view_ok && position.x == 7 && velocity.dx == 4;
      ++const_view_count;
    }
  );
  test::check(
    const_view_count == 1 && const_view_ok,
    "const World::view exposes const components"
  );

  hierro::World tracked_world;
  auto& tracker = tracked_world.enable_change_tracking<FacadeTracked>();
  hierro::ChangeCursor cursor;
  const auto tracked_entity = tracked_world.spawn();
  tracked_world.advance_change_tick();
  tracked_world.emplace<FacadeTracked>(tracked_entity, 1);
  test::check(
    tracker.is_added(tracked_entity, cursor),
    "ChangeTracker observes World::emplace construction"
  );
  test::check(
    tracker.is_changed(tracked_entity, cursor),
    "ChangeTracker observes World::emplace changes"
  );
  tracker.advance(cursor);
  tracked_world.advance_change_tick();
  tracked_world.emplace_or_replace<FacadeTracked>(tracked_entity, 2);
  test::check(
    !tracker.is_added(tracked_entity, cursor),
    "World::emplace_or_replace does not re-add existing components"
  );
  test::check(
    tracker.is_changed(tracked_entity, cursor),
    "ChangeTracker observes World::emplace_or_replace updates"
  );
  tracker.advance(cursor);
  tracked_world.advance_change_tick();
  tracked_world.remove<FacadeTracked>(tracked_entity);
  test::check(
    tracker.any_removed_since(cursor),
    "ChangeTracker observes World::remove destruction"
  );
  tracker.advance(cursor);
  tracked_world.advance_change_tick();
  tracked_world.emplace_or_replace<FacadeTracked>(tracked_entity, 3);
  test::check(
    tracker.is_added(tracked_entity, cursor),
    "ChangeTracker observes World::emplace_or_replace construction"
  );
  return hierro::Ok();
}

hierro::Status run_entity_mut_facade() {
  hierro::World world;
  const auto entity = world.spawn(FacadePosition { 2 }, FacadeVelocity { 5 });
  auto view = world.entity(entity);

  test::check(view.valid(), "EntityMut::valid reports live entities");
  test::check(view.has<FacadePosition>(), "EntityMut::has checks components");
  test::check(!view.has<int>(), "EntityMut::has rejects missing components");
  test::check(view.get<FacadePosition>().x == 2, "EntityMut::get reads components");
  const FacadePosition* const_position = view.try_get<FacadePosition>();
  test::check(
    const_position != nullptr && const_position->x == 2,
    "EntityMut::try_get reads components"
  );
  test::check(
    view.try_get<int>() == nullptr,
    "EntityMut::try_get is null for missing components"
  );

  auto& mutable_position = view.get_mut<FacadePosition>();
  mutable_position.x = 8;
  test::check(
    world.get<FacadePosition>(entity).x == 8,
    "EntityMut::get_mut mutates components"
  );

  FacadePosition* mutable_try = view.try_get_mut<FacadePosition>();
  test::check(mutable_try != nullptr, "EntityMut::try_get_mut returns components");
  if (mutable_try) {
    mutable_try->x = 9;
  }
  test::check(
    world.get<FacadePosition>(entity).x == 9,
    "EntityMut::try_get_mut mutates components"
  );
  test::check(
    view.try_get_mut<int>() == nullptr,
    "EntityMut::try_get_mut is null for missing components"
  );

  const bool modified =
    view.modify<FacadePosition>([](FacadePosition& position) { position.x = 12; });
  test::check(
    modified && world.get<FacadePosition>(entity).x == 12,
    "EntityMut::modify mutates components"
  );
  test::check(
    !view.modify<int>([](int&) {}),
    "EntityMut::modify reports missing components"
  );

  hierro::EntityMut default_entity;
  test::check(!default_entity.valid(), "default EntityMut is invalid");
  test::check(!default_entity.has<FacadePosition>(), "default EntityMut::has is false");
  test::check(
    default_entity.try_get<FacadePosition>() == nullptr,
    "default EntityMut::try_get is null"
  );
  test::check(
    default_entity.try_get_mut<FacadePosition>() == nullptr,
    "default EntityMut::try_get_mut is null"
  );
  test::check(
    !default_entity.modify<FacadePosition>([](FacadePosition&) {}),
    "default EntityMut::modify is a no-op"
  );

  world.despawn(entity);
  test::check(!view.valid(), "EntityMut::valid rejects despawned entities");
  test::check(!view.has<FacadePosition>(), "EntityMut::has is false for despawned entities");
  test::check(
    view.try_get<FacadePosition>() == nullptr,
    "EntityMut::try_get is null for despawned entities"
  );
  test::check(
    view.try_get_mut<FacadePosition>() == nullptr,
    "EntityMut::try_get_mut is null for despawned entities"
  );
  test::check(
    !view.modify<FacadePosition>([](FacadePosition&) {}),
    "EntityMut::modify is a no-op for despawned entities"
  );
  return hierro::Ok();
}

hierro::Status run_entity_ref() {
  hierro::World world;
  const auto entity = world.spawn(FacadePosition { 4 }, FacadeVelocity { 6 });
  const hierro::World& const_world = world;

  const hierro::EntityRef ref = const_world.entity(entity);
  test::check(ref.id() == entity, "const World::entity returns an EntityRef for the entity");
  test::check(ref.valid(), "EntityRef::valid reports live entities");
  test::check(static_cast<bool>(ref), "EntityRef converts to true when valid");
  test::check(ref.has<FacadePosition>(), "EntityRef::has checks components");
  test::check(
    ref.has<FacadePosition, FacadeVelocity>(),
    "EntityRef::has checks several components"
  );
  test::check(!ref.has<int>(), "EntityRef::has rejects missing components");
  test::check(ref.get<FacadePosition>().x == 4, "EntityRef::get reads components");
  const FacadePosition* const_position = ref.try_get<FacadePosition>();
  test::check(
    const_position != nullptr && const_position->x == 4,
    "EntityRef::try_get reads components"
  );
  test::check(
    ref.try_get<int>() == nullptr,
    "EntityRef::try_get is null for missing components"
  );

  bool if_ref_resolved = false;
  if (auto live_ref = const_world.entity(entity)) {
    if_ref_resolved =
      live_ref.id() == entity && live_ref.get<FacadePosition>().x == 4
      && live_ref.has<FacadeVelocity>();
  }
  test::check(
    if_ref_resolved,
    "EntityRef supports if (auto ref = const_world.entity(entity))"
  );

  hierro::EntityRef converted = world.entity(entity);
  test::check(
    converted.valid() && converted.get<FacadePosition>().x == 4,
    "EntityMut implicitly converts to EntityRef"
  );
  test::check(
    static_cast<bool>(world.entity(entity)),
    "EntityMut converts explicitly to bool"
  );

  hierro::EntityMut default_mut;
  test::check(!static_cast<bool>(default_mut), "default EntityMut converts to false");
  hierro::EntityRef default_ref;
  test::check(!default_ref.valid(), "default EntityRef is invalid");
  test::check(!static_cast<bool>(default_ref), "default EntityRef converts to false");
  test::check(!default_ref.has<FacadePosition>(), "default EntityRef::has is false");
  test::check(
    default_ref.try_get<FacadePosition>() == nullptr,
    "default EntityRef::try_get is null"
  );

  world.despawn(entity);
  test::check(!ref.valid(), "EntityRef::valid rejects despawned entities");
  test::check(!static_cast<bool>(ref), "EntityRef converts to false after despawn");
  test::check(!ref.has<FacadePosition>(), "EntityRef::has is false for despawned entities");
  test::check(
    ref.try_get<FacadePosition>() == nullptr,
    "EntityRef::try_get is null for despawned entities"
  );
  bool dead_if_ref_resolved = false;
  if (auto dead_ref = const_world.entity(entity)) {
    dead_if_ref_resolved = true;
  }
  test::check(
    !dead_if_ref_resolved,
    "if (auto ref = const_world.entity(entity)) is false after despawn"
  );
  return hierro::Ok();
}

hierro::Status run_entity_ids() {
  hierro::World world;
  const auto entity = world.spawn();
  const auto id = hierro::entity_to_id(entity);
  test::check(
    hierro::entity_from_id(id) == entity,
    "entity_to_id/entity_from_id round-trip a live entity"
  );

  const auto null_id = hierro::entity_to_id(entt::null);
  test::check(
    hierro::entity_from_id(null_id) == entt::null,
    "entity_to_id/entity_from_id round-trip entt::null"
  );
  const auto null_entity = entt::entity(entt::null);
  test::check(
    entt::to_integral(hierro::entity_from_id(null_id)) == entt::to_integral(null_entity),
    "entity_from_id preserves the exact entt::null representation"
  );
  test::check(id != null_id, "a live entity id differs from entt::null");
  return hierro::Ok();
}

hierro::Status run_read_to_string() {
  const auto unique = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  const auto base = std::filesystem::temp_directory_path();
  const auto text_path = base / ("hierro_read_to_string_" + unique + ".txt");
  const auto empty_path = base / ("hierro_read_to_string_empty_" + unique + ".txt");
  const auto missing_path = base / ("hierro_read_to_string_missing_" + unique + ".txt");

  std::string payload = "line one\n\r\nembedded";
  payload.push_back('\0');
  payload += "nul\n";
  bool written = false;
  {
    std::ofstream text(text_path, std::ios::binary | std::ios::trunc);
    text.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    std::ofstream empty(empty_path, std::ios::binary | std::ios::trunc);
    written = static_cast<bool>(text) && static_cast<bool>(empty);
  }
  test::check(written, "read_to_string fixtures were written");

  const auto contents = hierro::read_to_string(text_path);
  test::check(
    contents.has_value() && *contents == payload,
    "read_to_string reads a file's bytes verbatim"
  );
  const auto empty_contents = hierro::read_to_string(empty_path);
  test::check(
    empty_contents.has_value() && empty_contents->empty(),
    "read_to_string accepts an empty file"
  );
  const auto missing_contents = hierro::read_to_string(missing_path);
  test::check(
    !missing_contents && missing_contents.error().code == hierro::Code::IoError,
    "read_to_string returns IoError for a missing file"
  );

  std::error_code remove_error;
  std::filesystem::remove(text_path, remove_error);
  std::filesystem::remove(empty_path, remove_error);
  std::filesystem::remove(missing_path, remove_error);
  return hierro::Ok();
}

hierro::Status run_easing_curve() {
  const auto linear = hierro::EasingCurve::linear();
  test::check(approx(linear.sample(0.f), 0.f), "EasingCurve::linear starts at zero");
  test::check(approx(linear.sample(0.25f), 0.25f), "EasingCurve::linear is the identity at 0.25");
  test::check(approx(linear.sample(0.5f), 0.5f), "EasingCurve::linear is the identity at 0.5");
  test::check(approx(linear.sample(0.75f), 0.75f), "EasingCurve::linear is the identity at 0.75");
  test::check(approx(linear.sample(1.f), 1.f), "EasingCurve::linear ends at one");
  test::check(linear.sample(-0.5f) == 0.f, "EasingCurve::sample clamps below zero");
  test::check(linear.sample(1.5f) == 1.f, "EasingCurve::sample clamps above one");
  test::check(
    linear.sample(std::numeric_limits<float>::quiet_NaN()) == 0.f,
    "EasingCurve::sample maps NaN to zero"
  );
  test::check(
    linear.sample(std::nextafter(1.0f, 0.0f)) <= 1.0f,
    "EasingCurve::sample handles values just below one"
  );

  const auto identity = hierro::EasingCurve::cubic_bezier(0.f, 0.f, 1.f, 1.f);
  bool identity_matches = true;
  for (int i = 0; i <= 16; ++i) {
    const float t = static_cast<float>(i) / 16.f;
    identity_matches = identity_matches && approx(identity.sample(t), linear.sample(t));
  }
  test::check(identity_matches, "cubic_bezier(0,0,1,1) matches linear");

  const auto ease_in_out = hierro::EasingCurve::cubic_bezier(0.42f, 0.f, 0.58f, 1.f);
  test::check(approx(ease_in_out.sample(0.f), 0.f), "cubic_bezier starts at zero");
  test::check(approx(ease_in_out.sample(0.5f), 0.5f), "cubic_bezier hits the midpoint");
  test::check(approx(ease_in_out.sample(1.f), 1.f), "cubic_bezier ends at one");
  bool monotonic = true;
  float previous = ease_in_out.sample(0.f);
  for (int i = 1; i <= 128; ++i) {
    const float value = ease_in_out.sample(static_cast<float>(i) / 128.f);
    monotonic = monotonic && value + 1e-5f >= previous;
    previous = value;
  }
  test::check(monotonic, "cubic_bezier ease-in-out is monotonically non-decreasing");

  const auto overshoot = hierro::EasingCurve::cubic_bezier(0.2f, 0.8f, 0.4f, 1.5f);
  test::check(overshoot.sample(0.8f) > 1.f, "cubic_bezier preserves overshoot values");
  test::check(
    approx(overshoot.sample(0.f), 0.f) && approx(overshoot.sample(1.f), 1.f),
    "cubic_bezier overshoot curve keeps exact endpoints"
  );

  const std::array<float, 3> samples { 0.f, 1.f, 2.f };
  const auto resampled =
    hierro::EasingCurve::from_samples(std::span<const float>(samples));
  test::check(approx(resampled.sample(0.f), 0.f), "from_samples preserves the first value");
  test::check(approx(resampled.sample(0.5f), 1.f), "from_samples interpolates the midpoint");
  test::check(approx(resampled.sample(1.f), 2.f), "from_samples preserves the last value");

  const std::array<float, 1> single_sample { 4.f };
  const auto fallback =
    hierro::EasingCurve::from_samples(std::span<const float>(single_sample));
  test::check(
    approx(fallback.sample(0.25f), 0.25f),
    "from_samples falls back to linear with fewer than two samples"
  );

  const auto custom = hierro::EasingCurve::from_function([](float t) { return t * t; });
  test::check(
    approx(custom.sample(0.f), 0.f) && approx(custom.sample(0.5f), 0.25f)
      && approx(custom.sample(1.f), 1.f),
    "from_function bakes a custom curve"
  );

  test::check(
    approx(hierro::EasingCurve::ease_in_quad().sample(0.5f), 0.25f),
    "ease_in_quad preset"
  );
  test::check(
    approx(hierro::EasingCurve::ease_out_quad().sample(0.5f), 0.75f),
    "ease_out_quad preset"
  );
  test::check(
    approx(hierro::EasingCurve::ease_in_out_quad().sample(0.5f), 0.5f),
    "ease_in_out_quad preset"
  );
  test::check(
    approx(hierro::EasingCurve::ease_in_cubic().sample(0.5f), 0.125f),
    "ease_in_cubic preset"
  );
  test::check(
    approx(hierro::EasingCurve::ease_out_cubic().sample(0.5f), 0.875f),
    "ease_out_cubic preset"
  );
  test::check(
    approx(hierro::EasingCurve::ease_in_out_cubic().sample(0.5f), 0.5f),
    "ease_in_out_cubic preset"
  );
  test::check(
    approx(hierro::EasingCurve::ease_out_expo().sample(0.5f), 0.96875f),
    "ease_out_expo preset"
  );
  test::check(
    approx(hierro::EasingCurve::ease_in_out_sine().sample(0.5f), 0.5f),
    "ease_in_out_sine preset"
  );
  return hierro::Ok();
}

hierro::Status run_frame_stats() {
  hierro::FrameStats stats;
  test::check(
    !stats.has_sample && stats.fps_avg == 0.f && stats.fps_min == 0.f
      && stats.fps_max == 0.f && stats.frame_ms == 0.f,
    "FrameStats starts without a sample"
  );

  stats.record(std::numeric_limits<float>::quiet_NaN(), 1);
  stats.record(0.f, 2);
  stats.record(-0.1f, 3);
  stats.record(1e-5f, 4);
  test::check(
    !stats.has_sample && stats.fps_avg == 0.f,
    "FrameStats ignores non-finite and non-positive deltas"
  );

  stats.record(0.1f, 5);
  test::check(
    stats.has_sample && approx(stats.fps_avg, 10.f) && approx(stats.fps_min, 10.f)
      && approx(stats.fps_max, 10.f) && approx(stats.frame_ms, 100.f),
    "FrameStats updates immediately on the first valid sample"
  );
  stats.record(0.2f, 6);
  stats.record(0.05f, 7);
  test::check(
    approx(stats.fps_avg, 10.f) && approx(stats.frame_ms, 100.f),
    "FrameStats holds cached display values until the refresh interval"
  );
  stats.record(0.15f, 8);
  test::check(
    approx(stats.fps_avg, 8.f) && approx(stats.fps_min, 5.f)
      && approx(stats.fps_max, 20.f) && approx(stats.frame_ms, 125.f),
    "FrameStats computes average, min and max FPS over the refresh window"
  );

  stats.record(0.001f, 8);
  stats.record(0.4f, 9);
  test::check(
    approx(stats.fps_avg, 5.f / 0.9f) && approx(stats.fps_min, 2.5f)
      && approx(stats.fps_max, 20.f) && approx(stats.frame_ms, 180.f),
    "FrameStats ignores duplicate frame counts"
  );
  stats.record(0.5f, 10);
  test::check(
    approx(stats.fps_avg, 2.f / 0.9f) && approx(stats.fps_min, 2.f)
      && approx(stats.fps_max, 2.5f) && approx(stats.frame_ms, 450.f),
    "FrameStats evicts old samples beyond the one-second rolling window"
  );

  hierro::FrameStats single;
  single.record(1.5f, 1);
  test::check(
    single.has_sample && approx(single.fps_avg, 1.f / 1.5f)
      && approx(single.fps_min, 1.f / 1.5f) && approx(single.fps_max, 1.f / 1.5f)
      && approx(single.frame_ms, 1500.f),
    "FrameStats keeps the latest sample even when it exceeds the window"
  );

  hierro::FrameStats cpu_stats;
  cpu_stats.record_cpu_timings(10.f, 2.f, 3.f);
  test::check(
    approx(cpu_stats.cpu_update_ms, 10.f) && approx(cpu_stats.cpu_extract_ms, 2.f)
      && approx(cpu_stats.cpu_render_ms, 3.f),
    "FrameStats assigns first CPU timings directly"
  );
  cpu_stats.record_cpu_timings(20.f, 4.f, 13.f);
  test::check(
    approx(cpu_stats.cpu_update_ms, 11.f) && approx(cpu_stats.cpu_extract_ms, 2.2f)
      && approx(cpu_stats.cpu_render_ms, 4.f),
    "FrameStats smooths CPU timings with a 0.1 EMA"
  );

  hierro::World timing_world;
  timing_world.insert_resource<hierro::FrameStats>();
  hierro::Schedule timing_schedule;
  const auto spin = [](hierro::World&) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
    while (std::chrono::steady_clock::now() < until) {
    }
  };
  timing_schedule.add_system(hierro::Stage::Update, spin);
  timing_schedule.add_system(hierro::Stage::RenderExtract, spin);
  timing_schedule.add_system(hierro::Stage::Render, spin);
  HIERRO_RETURN_IF_ERROR(timing_schedule.run_frame(timing_world));
  const auto& timed = timing_world.resource<hierro::FrameStats>();
  test::check(
    timed.cpu_update_ms > 0.5f && timed.cpu_extract_ms > 0.5f && timed.cpu_render_ms > 0.5f,
    "Schedule records per-stage CPU timings"
  );

  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.25f);
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto& time = app.world().resource<hierro::Time>();
  time.paused = true;
  time.time_scale = 0.5f;
  HIERRO_RETURN_IF_ERROR(app.update());
  auto& clocked = app.world().resource<hierro::FrameStats>();
  test::check(
    time.delta_seconds == 0.f && approx(time.unscaled_delta_seconds, 0.25f)
      && clocked.has_sample && approx(clocked.fps_avg, 4.f)
      && approx(clocked.frame_ms, 250.f),
    "TimePlugin records unscaled frame stats while Time is paused"
  );

  time.paused = false;
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    approx(time.delta_seconds, 0.125f) && approx(time.unscaled_delta_seconds, 0.25f)
      && approx(clocked.fps_avg, 4.f) && approx(clocked.fps_min, 4.f)
      && approx(clocked.fps_max, 4.f) && approx(clocked.frame_ms, 250.f),
    "TimePlugin frame stats ignore time_scale"
  );
  return hierro::Ok();
}

} // namespace

int suite_core_qol() {
  HIERRO_EXIT_IF_ERROR(run_required_components());
  HIERRO_EXIT_IF_ERROR(run_transform_propagation());
  HIERRO_EXIT_IF_ERROR(run_time_and_timer());
  HIERRO_EXIT_IF_ERROR(run_frame_stats());
  HIERRO_EXIT_IF_ERROR(run_state_scoped());
  HIERRO_EXIT_IF_ERROR(run_entity_mut_and_children());
  HIERRO_EXIT_IF_ERROR(run_observers());
  HIERRO_EXIT_IF_ERROR(run_world_facade());
  HIERRO_EXIT_IF_ERROR(run_entity_mut_facade());
  HIERRO_EXIT_IF_ERROR(run_entity_ref());
  HIERRO_EXIT_IF_ERROR(run_entity_ids());
  HIERRO_EXIT_IF_ERROR(run_read_to_string());
  HIERRO_EXIT_IF_ERROR(run_easing_curve());
  return 0;
}

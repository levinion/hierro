#include "hierro/core.hpp"
#ifdef HIERRO_AUDIO
  #include "hierro/audio.hpp"
#endif
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <span>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "check.hpp"

namespace app_core_scene_test {
struct HandlePosition {
  int x = 0;
  int y = 0;
};

struct HandlePositionView : hierro::EntityHandle<HandlePositionView, HandlePosition> {};

struct SceneName {
  std::string value;
};

struct SceneValue {
  int count = 0;
};

struct ObserverEvent {
  int value = 0;
};

struct StopEvent {
  int value = 0;
};

struct PendingEvent {
  int value = 0;
};

struct CleanupEvent {
  int value = 0;
};
} // namespace app_core_scene_test

static_assert(hierro::SystemSetTag<hierro::TransformPropagateSet>);
static_assert(!hierro::SystemSetTag<hierro::TransformPlugin>);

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

struct GroupPluginA final: hierro::Plugin {
  static inline int builds = 0;

  std::string_view name() const override {
    return "group_a";
  }

  hierro::Status build(hierro::App&) override {
    ++builds;
    return hierro::Ok();
  }
};

struct GroupPluginB final: hierro::Plugin {
  static inline int builds = 0;

  std::string_view name() const override {
    return "group_b";
  }

  hierro::Status build(hierro::App&) override {
    ++builds;
    return hierro::Ok();
  }
};

struct GroupPluginC final: hierro::Plugin {
  static inline int builds = 0;

  std::string_view name() const override {
    return "group_c";
  }

  hierro::Status build(hierro::App&) override {
    ++builds;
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

struct EarlyFinishPlugin final: hierro::Plugin {
  std::vector<std::string>* events = nullptr;
  int* observed = nullptr;

  EarlyFinishPlugin(std::vector<std::string>* events_, int* observed_) :
    events(events_),
    observed(observed_) {}

  std::string_view name() const override {
    return "early_finish";
  }

  hierro::Status build(hierro::App&) override {
    this->events->push_back("early_build");
    return hierro::Ok();
  }

  hierro::Status finish(hierro::App& app) override {
    this->events->push_back("early_finish");
    if (const auto* value = app.world().try_resource<int>(); value && this->observed) {
      *this->observed = *value;
    }
    return hierro::Ok();
  }
};

struct LateBuildPlugin final: hierro::Plugin {
  std::vector<std::string>* events = nullptr;

  explicit LateBuildPlugin(std::vector<std::string>* events_) : events(events_) {}

  std::string_view name() const override {
    return "late_build";
  }

  hierro::Status build(hierro::App& app) override {
    this->events->push_back("late_build");
    app.world().insert_resource<int>(42);
    return hierro::Ok();
  }

  hierro::Status finish(hierro::App&) override {
    this->events->push_back("late_finish");
    return hierro::Ok();
  }
};

struct FinishFailPlugin final: hierro::Plugin {
  int* builds = nullptr;
  int* finishes = nullptr;

  FinishFailPlugin(int* builds_, int* finishes_) : builds(builds_), finishes(finishes_) {}

  std::string_view name() const override {
    return "finish_fail";
  }

  hierro::Status build(hierro::App&) override {
    ++*this->builds;
    return hierro::Ok();
  }

  hierro::Status finish(hierro::App&) override {
    ++*this->finishes;
    return hierro::InvalidArgument("plugin finish failed");
  }
};

struct TrailingFinishPlugin final: hierro::Plugin {
  int* builds = nullptr;
  int* finishes = nullptr;

  TrailingFinishPlugin(int* builds_, int* finishes_) : builds(builds_), finishes(finishes_) {}

  std::string_view name() const override {
    return "trailing_finish";
  }

  hierro::Status build(hierro::App&) override {
    ++*this->builds;
    return hierro::Ok();
  }

  hierro::Status finish(hierro::App&) override {
    ++*this->finishes;
    return hierro::Ok();
  }
};

struct TagA {};

struct TagB {};

struct TagC {};

struct TagAfterA {};

struct TagAfterB {};

struct TagCycleA {};

struct TagCycleB {};

struct TagGroup {};

struct TagGroupChild {};

template<typename Tag>
struct TestPlugin final: hierro::Plugin {
  std::string_view label;
  std::vector<hierro::PluginId>* built_order = nullptr;
  std::vector<hierro::PluginId> required_plugins;
  std::vector<hierro::PluginId> after_dependencies;
  std::vector<hierro::PluginId> before_dependencies;

  TestPlugin(
    std::string_view label_,
    std::vector<hierro::PluginId>* built_order_,
    std::vector<hierro::PluginId> requires_,
    std::vector<hierro::PluginId> after_,
    std::vector<hierro::PluginId> before_ = {}
  ) :
    label(label_),
    built_order(built_order_),
    required_plugins(std::move(requires_)),
    after_dependencies(std::move(after_)),
    before_dependencies(std::move(before_)) {}

  std::string_view name() const override {
    return this->label;
  }

  std::vector<hierro::PluginId> requires_plugins() const override {
    return this->required_plugins;
  }

  std::vector<hierro::PluginId> after_plugins() const override {
    return this->after_dependencies;
  }

  std::vector<hierro::PluginId> before_plugins() const override {
    return this->before_dependencies;
  }

  hierro::Status build(hierro::App&) override {
    if (this->built_order) {
      this->built_order->push_back(hierro::plugin_id<Tag>());
    }
    return hierro::Ok();
  }
};

struct TestGroup final: hierro::Plugin {
  bool* expanded = nullptr;

  explicit TestGroup(bool* expanded_) : expanded(expanded_) {}

  std::string_view name() const override {
    return "group";
  }

  bool is_group() const override {
    return true;
  }

  hierro::Status build(hierro::App& app) override {
    if (this->expanded) {
      *this->expanded = true;
    }
    app.add_plugin<TestPlugin<TagGroupChild>>(
      "group_child",
      nullptr,
      std::vector<hierro::PluginId> {},
      std::vector<hierro::PluginId> {}
    );
    return hierro::Ok();
  }
};

hierro::Status run_two_phase_plugin_lifecycle() {
  std::vector<std::string> events;
  int observed = 0;
  hierro::App app;
  app.add_plugin<EarlyFinishPlugin>(&events, &observed);
  app.add_plugin<LateBuildPlugin>(&events);
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(
    events == std::vector<std::string> {
                "early_build",
                "late_build",
                "early_finish",
                "late_finish",
              },
    "all plugin builds run before any plugin finish"
  );
  test::check(
    observed == 42,
    "an earlier plugin can read a resource written by a later plugin during build"
  );

  hierro::App failure_app;
  int builds = 0;
  int finishes = 0;
  int trailing_builds = 0;
  int trailing_finishes = 0;
  failure_app.add_plugin<FinishFailPlugin>(&builds, &finishes);
  failure_app.add_plugin<TrailingFinishPlugin>(&trailing_builds, &trailing_finishes);
  const auto first = failure_app.finish();
  test::check(
    !first && first.error().code == hierro::Code::InvalidArgument
      && first.error().message == "plugin finish failed",
    "plugin finish errors propagate through App::finish"
  );
  test::check(
    builds == 1 && trailing_builds == 1 && finishes == 1 && trailing_finishes == 0,
    "a failing finish aborts remaining finish phases after all builds complete"
  );
  const auto second = failure_app.finish();
  test::check(
    !second && second.error().code == hierro::Code::InvalidArgument
      && second.error().message == "plugin finish failed" && builds == 1 && trailing_builds == 1
      && finishes == 1 && trailing_finishes == 0,
    "finish failure is idempotent and does not rerun plugin phases"
  );
  return hierro::Ok();
}

hierro::Status run_plugin_dependency_topology() {
  std::vector<hierro::PluginId> order;
  hierro::App app;
  app.add_plugin<TestPlugin<TagB>>(
    "B",
    &order,
    std::vector<hierro::PluginId> { hierro::plugin_id<TestPlugin<TagA>>() },
    std::vector<hierro::PluginId> {}
  );
  app.add_plugin<TestPlugin<TagA>>(
    "A",
    &order,
    std::vector<hierro::PluginId> {},
    std::vector<hierro::PluginId> {}
  );
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(
    order == std::vector<hierro::PluginId> {
               hierro::plugin_id<TagA>(),
               hierro::plugin_id<TagB>(),
             },
    "strong dependencies sort before dependents regardless of registration order"
  );

  std::vector<hierro::PluginId> after_order;
  hierro::App after_app;
  after_app.add_plugin<TestPlugin<TagAfterB>>(
    "after_b",
    &after_order,
    std::vector<hierro::PluginId> {},
    std::vector<hierro::PluginId> { hierro::plugin_id<TestPlugin<TagAfterA>>() }
  );
  after_app.add_plugin<TestPlugin<TagAfterA>>(
    "after_a",
    &after_order,
    std::vector<hierro::PluginId> {},
    std::vector<hierro::PluginId> {}
  );
  HIERRO_RETURN_IF_ERROR(after_app.finish());
  test::check(
    after_order == std::vector<hierro::PluginId> {
                    hierro::plugin_id<TagAfterA>(),
                    hierro::plugin_id<TagAfterB>(),
                  },
    "after_plugins soft ordering sorts registered targets first"
  );

  std::vector<hierro::PluginId> before_order;
  hierro::App before_app;
  before_app.add_plugin<TestPlugin<TagAfterA>>(
    "before_a",
    &before_order,
    std::vector<hierro::PluginId> {},
    std::vector<hierro::PluginId> {}
  );
  before_app.add_plugin<TestPlugin<TagAfterB>>(
    "before_b",
    &before_order,
    std::vector<hierro::PluginId> {},
    std::vector<hierro::PluginId> {},
    std::vector<hierro::PluginId> { hierro::plugin_id<TestPlugin<TagAfterA>>() }
  );
  HIERRO_RETURN_IF_ERROR(before_app.finish());
  test::check(
    before_order == std::vector<hierro::PluginId> {
                      hierro::plugin_id<TagAfterB>(),
                      hierro::plugin_id<TagAfterA>(),
                    },
    "before_plugins soft ordering overrides registration order"
  );

  hierro::App soft_missing_app;
  soft_missing_app.add_plugin<TestPlugin<TagC>>(
    "soft_before_missing",
    nullptr,
    std::vector<hierro::PluginId> {},
    std::vector<hierro::PluginId> {},
    std::vector<hierro::PluginId> { hierro::plugin_id<TestPlugin<TagA>>() }
  );
  HIERRO_RETURN_IF_ERROR(soft_missing_app.finish());
  test::check(
    soft_missing_app.has_plugin<TestPlugin<TagC>>(),
    "before_plugins ignores unregistered targets as a soft dependency"
  );

  hierro::App missing_app;
  missing_app.add_plugin<TestPlugin<TagC>>(
    "C",
    nullptr,
    std::vector<hierro::PluginId> { hierro::plugin_id<TestPlugin<TagA>>() },
    std::vector<hierro::PluginId> {}
  );
  auto missing = missing_app.finish();
  test::check(
    !missing && missing.error().code == hierro::Code::FailedPrecondition,
    "missing strong dependency fails finish"
  );

  hierro::App cycle_app;
  cycle_app.add_plugin<TestPlugin<TagCycleA>>(
    "cycle_a",
    nullptr,
    std::vector<hierro::PluginId> { hierro::plugin_id<TestPlugin<TagCycleB>>() },
    std::vector<hierro::PluginId> {}
  );
  cycle_app.add_plugin<TestPlugin<TagCycleB>>(
    "cycle_b",
    nullptr,
    std::vector<hierro::PluginId> { hierro::plugin_id<TestPlugin<TagCycleA>>() },
    std::vector<hierro::PluginId> {}
  );
  auto cycle = cycle_app.finish();
  test::check(
    !cycle && cycle.error().code == hierro::Code::InvalidArgument
      && cycle.error().message == "plugin dependency cycle detected",
    "plugin dependency cycles fail finish"
  );

  bool expanded = false;
  hierro::App group_app;
  group_app.add_plugin<TestGroup>(&expanded);
  HIERRO_RETURN_IF_ERROR(group_app.finish());
  test::check(expanded, "group build expands");
  test::check(
    group_app.has_plugin<TestPlugin<TagGroupChild>>(),
    "group expansion registers child plugins"
  );
  return hierro::Ok();
}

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
  add(hierro::Stage::TransformPropagate, "propagate");
  add(hierro::Stage::RenderExtract, "extract");
  add(hierro::Stage::Render, "render");
  add(hierro::Stage::Last, "last");

  HIERRO_RETURN_IF_ERROR(app.update());
  const std::vector<std::string> first_expected {
    "startup", "first", "pre", "update", "post", "propagate", "extract", "render", "last",
  };
  test::check(order == first_expected, "Startup runs once before the first frame stages");

  HIERRO_RETURN_IF_ERROR(app.update());
  const std::vector<std::string> second_expected {
    "first", "pre", "update", "post", "propagate", "extract", "render", "last",
  };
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

  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(seen == std::vector<int>({ 1 }), "current-frame events are visible downstream");
  test::check(previous_sizes == std::vector<size_t>({ 0 }), "first frame has no previous events");
  test::check(current_sizes == std::vector<size_t>({ 1 }), "first frame current event count");

  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    seen == std::vector<int>({ 1, 2 }),
    "previous and current events are visible on the next frame"
  );
  test::check(previous_sizes == std::vector<size_t>({ 0, 1 }), "previous buffer is promoted");
  test::check(current_sizes == std::vector<size_t>({ 1, 1 }), "current buffer remains per-frame");

  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(seen == std::vector<int>({ 2, 3 }), "events expire after surviving one full frame");

  app.world().remove_resource<int>();
  test::check(!app.world().has_resource<int>(), "remove_resource removes a resource");

  hierro::App void_app;
  bool void_system_called = false;
  std::function<void(hierro::World&)> void_system = [&](hierro::World&) {
    void_system_called = true;
  };
  void_app.add_system(hierro::Stage::Update, std::move(void_system));
  HIERRO_RETURN_IF_ERROR(void_app.update());
  test::check(void_system_called, "void systems are wrapped into successful systems");
  return hierro::Ok();
}

struct Position {
  int x = 0;
};

struct Velocity {
  int dx = 0;
};

struct CommandTag {};

struct CommandMarker {
  int value = 0;
};

struct CommandEvent {
  int value = 0;
};

enum class CoreState : uint8_t { A, B, C };

struct AssetPayload {
  std::string text;
};

hierro::Status run_asset_server() {
  const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto directory =
    std::filesystem::temp_directory_path() / ("hierro_asset_server_" + std::to_string(unique));
  std::error_code error;
  if (!std::filesystem::create_directories(directory, error) || error) {
    return hierro::IoError("failed to create AssetServer test directory");
  }
  const auto text_path = directory / "payload.txt";
  {
    std::ofstream output(text_path);
    output << "first";
  }

  hierro::World world;
  hierro::AssetServer server;
  server.register_loader<AssetPayload>(
    { ".txt" },
    [](const std::filesystem::path& path) -> hierro::StatusOr<AssetPayload> {
      std::ifstream input(path);
      if (!input) {
        return hierro::IoError("failed to open " + path.string());
      }
      std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
      return AssetPayload { std::move(text) };
    }
  );

  auto& assets = world.ensure_resource<hierro::Assets<AssetPayload>>();
  auto& events = world.ensure_resource<hierro::Events<hierro::AssetEvent<AssetPayload>>>();
  const auto handle = server.load<AssetPayload>(world, text_path);
  test::check(handle.valid(), "AssetServer::load returns a stable reserved handle");
  test::check(
    assets.is_reserved(handle) && assets.get(handle) == nullptr,
    "AssetServer exposes a reserved handle before the task completes"
  );
  test::check(
    server.load<AssetPayload>(world, text_path) == handle,
    "AssetServer deduplicates loads by normalized path"
  );
  test::check(
    server.load_state(handle) == hierro::LoadState::Loading,
    "AssetServer starts in the Loading state"
  );

  bool loaded = false;
  for (int attempt = 0; attempt < 2000 && !loaded; ++attempt) {
    server.poll(world);
    loaded = server.load_state(handle) == hierro::LoadState::Loaded;
    if (!loaded) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  test::check(loaded, "AssetServer completes asynchronously in poll()");
  test::check(
    assets.contains(handle) && assets.get(handle)->text == "first",
    "AssetServer commits the decoded payload into Assets<T>"
  );
  bool added_event = false;
  for (const auto& event : events.current()) {
    added_event =
      added_event || (event.handle == handle && event.kind == hierro::AssetEventKind::Added);
  }
  test::check(added_event, "AssetServer emits an Added asset event");

#if HIERRO_ENABLE_HOT_RELOAD
  events.clear();
  {
    std::ofstream output(text_path);
    output << "second";
  }
  auto modified_time = std::filesystem::last_write_time(text_path, error);
  if (!error) {
    std::filesystem::last_write_time(text_path, modified_time + std::chrono::seconds(2), error);
  }
  test::check(!error, "AssetServer hot-reload test updates the file timestamp");
  server.set_hot_reload(true, 0.f);
  bool modified = false;
  for (int attempt = 0; attempt < 2000 && !modified; ++attempt) {
    server.poll(world);
    modified = assets.contains(handle) && assets.get(handle)->text == "second";
    if (!modified) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  test::check(modified, "AssetServer hot-reloads changed files in place");
  test::check(
    server.load<AssetPayload>(world, text_path) == handle,
    "AssetServer hot reload preserves the original handle generation"
  );
  bool modified_event = false;
  for (const auto& event : events.current()) {
    modified_event =
      modified_event || (event.handle == handle && event.kind == hierro::AssetEventKind::Modified);
  }
  test::check(modified_event, "AssetServer emits a Modified asset event on hot reload");
#endif

  const auto missing_path = directory / "missing.txt";
  const auto missing = server.load<AssetPayload>(world, missing_path);
  bool failed = false;
  for (int attempt = 0; attempt < 2000 && !failed; ++attempt) {
    server.poll(world);
    failed = server.load_state(missing) == hierro::LoadState::Failed;
    if (!failed) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  test::check(failed, "AssetServer enters Failed for a missing file");
  test::check(!server.last_error(missing).empty(), "AssetServer records the load error");
  bool failed_event = false;
  for (const auto& event : events.current()) {
    failed_event = failed_event
      || (event.handle == missing && event.kind == hierro::AssetEventKind::Failed
          && event.error == server.last_error(missing));
  }
  test::check(failed_event, "AssetServer emits a Failed asset event with the error");
  const auto stats = server.stats();
  test::check(
    stats.total >= 2 && stats.loaded >= 1 && stats.failed >= 1 && !stats.last_error.empty(),
    "AssetServer stats summarize loaded and failed assets"
  );

  std::filesystem::remove_all(directory, error);
  return hierro::Ok();
}

hierro::Status run_asset_server_overlays() {
  const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto root = std::filesystem::temp_directory_path()
    / ("hierro_asset_overlay_" + std::to_string(unique));
  const auto base = root / "base";
  const auto overlay = root / "overlay";
  std::error_code error;
  if (
    !std::filesystem::create_directories(base, error)
    || !std::filesystem::create_directories(overlay, error)
  ) {
    return hierro::IoError("failed to create AssetServer overlay test directories");
  }
  const auto payload_name = "payload.txt";
  const auto base_file = base / payload_name;
  const auto overlay_file = overlay / payload_name;
  {
    std::ofstream output(base_file);
    output << "base";
  }
  const auto canonical = [](const std::filesystem::path& path) {
    std::error_code canon_error;
    auto value = std::filesystem::weakly_canonical(path, canon_error);
    return canon_error ? path.lexically_normal() : value;
  };

  hierro::World world;
  hierro::AssetServer server;
  server.register_loader<AssetPayload>(
    { ".txt" },
    [](const std::filesystem::path& path) -> hierro::StatusOr<AssetPayload> {
      std::ifstream input(path);
      if (!input) {
        return hierro::IoError("failed to open payload");
      }
      std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
      return AssetPayload { std::move(text) };
    }
  );
  auto& assets = world.ensure_resource<hierro::Assets<AssetPayload>>();
  server.add_root(base);
  server.prepend_root(overlay);
  test::check(
    server.roots().size() == 2 && server.roots()[0] == overlay && server.roots()[1] == base,
    "AssetServer::prepend_root places overlay roots ahead of base roots"
  );
  server.prepend_root(base);
  test::check(
    server.roots()[0] == base && server.roots()[1] == overlay,
    "AssetServer::prepend_root moves an existing root to the front"
  );
  server.prepend_root(overlay);
  test::check(
    server.resolve_path(payload_name) == canonical(base_file),
    "AssetServer resolves relative logical paths through configured roots"
  );
  auto layered = server.resolve_layered_paths(payload_name);
  test::check(
    layered.size() == 1 && layered[0] == canonical(base_file),
    "resolve_layered_paths returns the base layer when no overlay file exists"
  );
  const auto handle = server.load<AssetPayload>(world, payload_name);
  test::check(handle.valid(), "AssetServer loads a logical path through roots");
  test::check(
    server.path_of(handle) == std::optional<std::string>(std::string(payload_name)),
    "AssetServer::path_of returns the original logical path"
  );
  test::check(
    server.load<AssetPayload>(world, base_file) == handle,
    "AssetServer deduplicates relative and absolute paths to the same physical asset"
  );
  bool loaded_base = false;
  for (int attempt = 0; attempt < 2000 && !loaded_base; ++attempt) {
    server.poll(world);
    loaded_base = assets.contains(handle) && assets.get(handle)->text == "base";
    if (!loaded_base) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  test::check(loaded_base, "AssetServer loads the base layer before an overlay exists");

  {
    std::ofstream output(overlay_file);
    output << "overlay";
  }
  test::check(
    server.resolve_path(payload_name) == canonical(overlay_file),
    "prepended overlay roots take priority over base roots"
  );
  layered = server.resolve_layered_paths(payload_name);
  test::check(
    layered.size() == 2 && layered[0] == canonical(base_file)
      && layered[1] == canonical(overlay_file),
    "resolve_layered_paths orders base before overlay layers"
  );

#if HIERRO_ENABLE_HOT_RELOAD
  server.set_hot_reload(true, 0.f);
  bool switched_to_overlay = false;
  for (int attempt = 0; attempt < 2000 && !switched_to_overlay; ++attempt) {
    server.poll(world);
    switched_to_overlay =
      assets.contains(handle) && assets.get(handle)->text == "overlay";
    if (!switched_to_overlay) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  test::check(
    switched_to_overlay,
    "AssetServer hot-reloads to a newly added higher-priority overlay file"
  );
  test::check(
    server.path_of(handle) == std::optional<std::string>(std::string(payload_name))
      && server.load<AssetPayload>(world, payload_name) == handle
      && server.load<AssetPayload>(world, overlay_file) == handle,
    "overlay hot reload keeps the handle, logical path, and physical dedupe mapping"
  );
  std::filesystem::remove(overlay_file, error);
  bool switched_to_base = false;
  for (int attempt = 0; attempt < 2000 && !switched_to_base; ++attempt) {
    server.poll(world);
    switched_to_base = assets.contains(handle) && assets.get(handle)->text == "base";
    if (!switched_to_base) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }
  test::check(
    switched_to_base && server.path_of(handle) == std::optional<std::string>(std::string(payload_name)),
    "AssetServer hot-reloads back to the base layer when an overlay file is removed"
  );
#endif
  std::filesystem::remove_all(root, error);
  return hierro::Ok();
}

hierro::Status run_merge_json_and_layered_scene() {
  hierro::JsonValue target = hierro::JsonValue {
    { "scalar", 1 },
    { "nested", hierro::JsonValue { { "x", 1 }, { "y", 2 } } },
    { "keep", true },
  };
  const hierro::JsonValue patch = hierro::JsonValue {
    { "scalar", 2 },
    { "nested", hierro::JsonValue { { "y", hierro::JsonValue(nullptr) }, { "z", 3 } } },
    { "added", "value" },
  };
  hierro::merge_json(target, patch);
  const auto& nested = target["nested"];
  test::check(
    target["scalar"].get<double>() == 2.0 && target["keep"].get<bool>()
      && target["added"].get<std::string>() == "value" && nested["x"].get<double>() == 1.0
      && !nested.contains("y") && nested["z"].get<double>() == 3.0,
    "merge_json applies RFC 7396 object merge, scalar overwrite, and null deletion"
  );
  hierro::merge_json(target, hierro::JsonValue(7));
  test::check(target.is_number() && target.get<double>() == 7.0, "merge_json replaces non-object targets");
  hierro::merge_json(target, hierro::JsonValue { { "a", 1 } });
  test::check(
    target.is_object() && target["a"].get<double>() == 1.0,
    "merge_json converts a non-object target when the patch is an object"
  );

  using namespace app_core_scene_test;
  hierro::World transient_world;
  auto& transient_types = transient_world.ensure_resource<hierro::TypeRegistry>();
  transient_types.register_component<SceneName>("SceneName");
  const auto keep = transient_world.spawn();
  transient_world.emplace<SceneName>(keep, SceneName { "Keep" });
  const auto transient_root = transient_world.spawn();
  transient_world.emplace<SceneName>(transient_root, SceneName { "TransientRoot" });
  transient_world.emplace<hierro::Transient>(transient_root);
  const auto transient_child = transient_world.spawn();
  transient_world.emplace<SceneName>(transient_child, SceneName { "TransientChild" });
  transient_world.set_parent(transient_child, transient_root);
  const auto transient_under_keep = transient_world.spawn();
  transient_world.emplace<SceneName>(transient_under_keep, SceneName { "TransientChildOfKeep" });
  transient_world.emplace<hierro::Transient>(transient_under_keep);
  const auto child_of_transient = transient_world.spawn();
  transient_world.emplace<SceneName>(child_of_transient, SceneName { "ChildOfTransient" });
  transient_world.set_parent(child_of_transient, transient_under_keep);
  transient_world.set_parent(transient_under_keep, keep);
  const auto transient_scene = hierro::serialize_scene(transient_world);
  bool transient_skipped = transient_scene && transient_scene->is_object();
  if (transient_skipped) {
    const auto& entries = (*transient_scene)["entities"].get<hierro::JsonValue::array_t>();
    transient_skipped = entries.size() == 1
      && entries[0]["components"]["SceneName"]["value"].get<std::string>() == "Keep";
  }
  test::check(
    transient_skipped,
    "serialize_scene skips Transient entities and their entire subtrees"
  );
  std::array<entt::entity, 1> transient_root_span { transient_root };
  auto transient_only =
    hierro::serialize_scene(transient_world, transient_root_span);
  test::check(
    transient_only && transient_only->is_object()
      && transient_only->get<hierro::JsonValue::object_t>()["entities"]
           .get<hierro::JsonValue::array_t>()
           .empty(),
    "serialize_scene with a Transient root exports no entities"
  );

  const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto root = std::filesystem::temp_directory_path()
    / ("hierro_layered_scene_" + std::to_string(unique));
  const auto base = root / "base";
  const auto overlay = root / "overlay";
  std::error_code error;
  if (
    !std::filesystem::create_directories(base, error)
    || !std::filesystem::create_directories(overlay, error)
  ) {
    return hierro::IoError("failed to create layered scene test directories");
  }
  const auto scene_name = "layered.scene.json";
  {
    std::ofstream output(base / scene_name);
    output << R"({"version":1,"entities":[{"parent":null,"components":{"SceneName":{"value":"BaseRoot"},"SceneValue":{"count":1}}},{"parent":0,"components":{"SceneName":{"value":"BaseChild"},"SceneValue":{"count":2}}}]})";
  }
  {
    std::ofstream output(overlay / scene_name);
    output << R"({"version":1,"entities":[{"parent":null,"components":{"SceneName":{"value":"OverlayRoot"},"SceneValue":{"count":10}}},{"parent":0,"components":{"SceneName":{"value":"OverlayChild"},"SceneValue":{"count":20}}}]})";
  }
  hierro::World layered_world;
  auto& layered_server = layered_world.ensure_resource<hierro::AssetServer>();
  layered_server.add_root(base);
  layered_server.prepend_root(overlay);
  auto& layered_types = layered_world.ensure_resource<hierro::TypeRegistry>();
  layered_types.register_component<SceneName>("SceneName");
  layered_types.register_component<SceneValue>("SceneValue");
  const auto loaded = hierro::load_layered_scene(layered_world, scene_name);
  test::check(
    loaded && loaded->size() == 2,
    "load_layered_scene resolves logical scene files through AssetServer roots"
  );
  if (loaded && loaded->size() == 2) {
    test::check(
      layered_world.get<SceneName>((*loaded)[0]).value == "OverlayRoot"
        && layered_world.get<SceneName>((*loaded)[1]).value == "OverlayChild"
        && layered_world.get<SceneValue>((*loaded)[1]).count == 20
        && layered_world.registry().get<hierro::Parent>((*loaded)[1]).entity == (*loaded)[0],
      "load_layered_scene merges base and overlay scene layers from base to overlay"
    );
  }
  hierro::World fallback_world;
  auto& fallback_types = fallback_world.ensure_resource<hierro::TypeRegistry>();
  fallback_types.register_component<SceneName>("SceneName");
  fallback_types.register_component<SceneValue>("SceneValue");
  const auto fallback_loaded =
    hierro::load_layered_scene(fallback_world, overlay / scene_name);
  test::check(
    fallback_loaded && fallback_loaded->size() == 2
      && fallback_world.get<SceneName>((*fallback_loaded)[0]).value == "OverlayRoot",
    "load_layered_scene falls back to direct file loading without AssetServer"
  );
  std::filesystem::remove_all(root, error);
  return hierro::Ok();
}

hierro::Status run_require_and_each() {
  hierro::App app;
  app.insert_resource<int>(7);
  HIERRO_ASSIGN_OR_RETURN(auto* resource, app.world().require_resource<int>());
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
  HIERRO_RETURN_IF_ERROR(app.finish());

  auto& keys = app.world().resource<hierro::Events<hierro::KeyEvent>>();
  keys.send(hierro::KeyEvent { hierro::Key::W, hierro::ButtonState::Pressed, true });
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto& input = app.world().resource<hierro::Input>();
  test::check(input.pressed(hierro::Key::W), "first pressed event reaches Input");
  test::check(
    input.just_pressed(hierro::Key::W),
    "first repeat=true press still reports just_pressed"
  );

  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(input.pressed(hierro::Key::W), "held key remains pressed without new events");
  test::check(!input.just_pressed(hierro::Key::W), "just_pressed clears after one frame");

  auto& motions = app.world().resource<hierro::Events<hierro::MouseMotionEvent>>();
  motions.send(hierro::MouseMotionEvent { 1.f, 2.f, 10.f, 20.f });
  motions.send(hierro::MouseMotionEvent { 3.f, 4.f, 13.f, 24.f });
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    input.mouse_delta() == glm::vec2(4.f, 6.f),
    "mouse motion deltas accumulate within a frame"
  );
  test::check(
    input.mouse_position() == glm::vec2(13.f, 24.f),
    "mouse position follows motion events"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(input.mouse_delta() == glm::vec2(0.f), "mouse delta resets on the next frame");

  keys.send(hierro::KeyEvent { hierro::Key::W, hierro::ButtonState::Released, false });
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(input.just_released(hierro::Key::W), "released event is visible once");
  test::check(!input.pressed(hierro::Key::W), "released key is no longer pressed");
  return hierro::Ok();
}

hierro::Status run_entity_handle() {
  hierro::World world;
  const auto first = world.spawn(app_core_scene_test::HandlePosition { 10, 20 });
  const auto second = world.spawn(app_core_scene_test::HandlePosition { 30, 40 });
  const auto unrelated = world.spawn();
  auto handle = app_core_scene_test::HandlePositionView::from(world, first);
  test::check(
    static_cast<bool>(handle) && handle.entity() == first && handle.world() == &world
      && handle.read() != nullptr && handle.read()->x == 10 && handle.read()->y == 20,
    "EntityHandle validates live entities with the component contract"
  );
  bool callback_ran = false;
  test::check(
    handle.with_data([&](app_core_scene_test::HandlePosition& position) {
      callback_ran = true;
      position.x = 11;
    })
      && callback_ran && handle.data() != nullptr && handle.read()->x == 11,
    "EntityHandle::with_data exposes mutable component access"
  );
  int observed_x = 0;
  bool read_callback_ran = false;
  test::check(
    handle.with_read([&](const app_core_scene_test::HandlePosition& position) {
      read_callback_ran = true;
      observed_x = position.x;
    })
      && read_callback_ran && observed_x == 11,
    "EntityHandle::with_read exposes read-only component access"
  );
  handle.data()->y = 21;
  test::check(
    handle.read_field(&app_core_scene_test::HandlePosition::y, -1) == 21
      && handle.read_field(&app_core_scene_test::HandlePosition::x, -1) == 11,
    "EntityHandle::read_field reads member fields with fallback"
  );
  auto empty = app_core_scene_test::HandlePositionView {};
  bool empty_callback_ran = false;
  test::check(
    !static_cast<bool>(empty) && empty.entity() == entt::null && empty.world() == nullptr
      && empty.read() == nullptr && empty.data() == nullptr
      && !empty.with_data([&](auto&) { empty_callback_ran = true; })
      && !empty.with_read([&](const auto&) { empty_callback_ran = true; })
      && !empty_callback_ran
      && empty.read_field(&app_core_scene_test::HandlePosition::x, -1) == -1,
    "default EntityHandle safely reports invalid state"
  );
  auto missing = app_core_scene_test::HandlePositionView::from(world, unrelated);
  test::check(
    !static_cast<bool>(missing) && missing.read() == nullptr && missing.data() == nullptr,
    "EntityHandle rejects entities missing the component"
  );
  const auto same = app_core_scene_test::HandlePositionView::from(world, first);
  const auto other = app_core_scene_test::HandlePositionView::from(world, second);
  test::check(
    handle == same && !(handle == other),
    "EntityHandle equality compares world and entity identity"
  );
  const auto all_handles = app_core_scene_test::HandlePositionView::all(world);
  test::check(
    all_handles.size() == 2 && all_handles[0].entity() == first
      && all_handles[1].entity() == second && all_handles[0].read()->x == 11
      && all_handles[1].read()->x == 30,
    "EntityHandle::all returns every handle carrying the component"
  );
  world.despawn(first);
  test::check(
    !static_cast<bool>(handle) && handle.read() == nullptr && handle.data() == nullptr
      && app_core_scene_test::HandlePositionView::all(world).size() == 1,
    "EntityHandle becomes invalid after despawn"
  );
  return hierro::Ok();
}

hierro::Status run_color_and_chords() {
  const auto hex6 = hierro::Color::from_hex("#336699");
  const auto hex8 = hierro::Color::from_hex("#11223344");
  test::check(
    hex6 && hex8 && hex6->to_rgba8() == 0x336699ffu && hex8->to_rgba8() == 0x11223344u
      && !hierro::Color::from_hex("336699") && !hierro::Color::from_hex("#12345")
      && !hierro::Color::from_hex("#GG0000") && !hierro::Color::from_hex("#112233445")
      && hierro::Color::white().to_rgba8() == 0xffffffffu
      && hierro::Color::black().to_rgba8() == 0x000000ffu
      && hierro::Color::transparent().to_rgba8() == 0x00000000u,
    "Color parses six/eight digit hex strings and rejects malformed input"
  );
  const auto sampled = hierro::Color::from_rgba8(0x336699ffu);
  const auto sampled_vec = sampled.to_vec4();
  const auto sampled_array = sampled.to_array();
  const auto faded = sampled.with_alpha(0.25f);
  test::check(
    std::abs(sampled_vec.x - 0.2f) < 0.002f && std::abs(sampled_vec.y - 0.4f) < 0.002f
      && std::abs(sampled_vec.z - 0.6f) < 0.002f && sampled_vec.w == 1.f
      && sampled_array[0] == sampled.r && sampled_array[1] == sampled.g
      && sampled_array[2] == sampled.b && sampled_array[3] == sampled.a
      && std::abs(faded.a - 0.25f) < 0.0001f && sampled.to_rgba8() == 0x336699ffu,
    "Color converts between rgba8, vec4 and array forms"
  );

  test::check(
    has_modifier(hierro::KeyModifiers::Ctrl | hierro::KeyModifiers::Shift, hierro::KeyModifiers::Ctrl)
      && has_modifier(
        hierro::KeyModifiers::Ctrl | hierro::KeyModifiers::Shift,
        hierro::KeyModifiers::Shift
      )
      && !has_modifier(hierro::KeyModifiers::Ctrl, hierro::KeyModifiers::Alt)
      && (hierro::KeyModifiers::Ctrl & hierro::KeyModifiers::Ctrl)
        == hierro::KeyModifiers::Ctrl,
    "KeyModifiers bit operators and has_modifier work as expected"
  );

  const auto tokens = hierro::parse_chord_tokens("  ctrl + SHIFT + Return ");
  const auto alias_tokens = hierro::parse_chord_tokens("mod1 + logo + esc");
  const auto page_tokens = hierro::parse_chord_tokens("Ctrl+PgUp");
  const auto page_down_tokens = hierro::parse_chord_tokens("Ctrl+PageDown");
  test::check(
    tokens && tokens->modifiers == (hierro::KeyModifiers::Ctrl | hierro::KeyModifiers::Shift)
      && tokens->key == "enter" && alias_tokens
      && alias_tokens->modifiers == (hierro::KeyModifiers::Alt | hierro::KeyModifiers::Super)
      && alias_tokens->key == "escape" && page_tokens && page_tokens->key == "page_up"
      && page_down_tokens && page_down_tokens->key == "page_down"
      && !hierro::parse_chord_tokens("Ctrl+") && !hierro::parse_chord_tokens("Ctrl")
      && !hierro::parse_chord_tokens("A+B"),
    "parse_chord_tokens normalizes modifiers, aliases and rejects malformed chords"
  );

  const auto save_chord = hierro::parse_chord("Ctrl+Shift+S");
  const auto tab_chord = hierro::parse_chord("Shift+Tab");
  const auto mouse_chord = hierro::parse_chord("Alt+mouse_side");
  const auto scroll_chord = hierro::parse_chord("Ctrl+scroll:wheel_down");
  test::check(
    save_chord
      && save_chord->modifiers == (hierro::KeyModifiers::Ctrl | hierro::KeyModifiers::Shift)
      && std::holds_alternative<hierro::Key>(save_chord->trigger)
      && std::get<hierro::Key>(save_chord->trigger) == hierro::Key::S
      && hierro::chord_name(*save_chord) == "Ctrl+Shift+S" && tab_chord
      && std::get<hierro::Key>(tab_chord->trigger) == hierro::Key::Tab
      && hierro::chord_name(*tab_chord) == "Shift+Tab" && mouse_chord
      && std::holds_alternative<hierro::MouseButton>(mouse_chord->trigger)
      && std::get<hierro::MouseButton>(mouse_chord->trigger) == hierro::MouseButton::Side
      && hierro::chord_name(*mouse_chord) == "Alt+mouse:side" && scroll_chord
      && std::holds_alternative<hierro::ScrollDirection>(scroll_chord->trigger)
      && std::get<hierro::ScrollDirection>(scroll_chord->trigger)
        == hierro::ScrollDirection::WheelDown
      && hierro::chord_name(*scroll_chord) == "Ctrl+scroll:wheeldown",
    "parse_chord and chord_name round-trip key, mouse and scroll chords"
  );
  test::check(
    !hierro::parse_chord("unknown") && !hierro::parse_chord("Ctrl+unknown"),
    "parse_chord rejects unknown key tokens with and without modifiers"
  );

  hierro::Input modifiers_input;
  modifiers_input.apply(
    hierro::KeyEvent { hierro::Key::LeftShift, hierro::ButtonState::Pressed }
  );
  modifiers_input.apply(
    hierro::KeyEvent { hierro::Key::RightControl, hierro::ButtonState::Pressed }
  );
  const auto modifiers = modifiers_input.modifiers();
  test::check(
    has_modifier(modifiers, hierro::KeyModifiers::Shift)
      && has_modifier(modifiers, hierro::KeyModifiers::Ctrl)
      && !has_modifier(modifiers, hierro::KeyModifiers::Alt),
    "Input::modifiers aggregates left and right modifier keys"
  );

  hierro::InputMap chord_map;
  chord_map.bind("save", hierro::InputBinding::chord(hierro::Key::S, hierro::KeyModifiers::Ctrl));
  hierro::Input chord_input;
  chord_input.apply(
    hierro::KeyEvent { hierro::Key::LeftControl, hierro::ButtonState::Pressed }
  );
  chord_input.apply(hierro::KeyEvent { hierro::Key::S, hierro::ButtonState::Pressed });
  test::check(
    chord_map.pressed(chord_input, "save") && chord_map.just_pressed(chord_input, "save"),
    "InputMap chord binding triggers when the required modifier is held"
  );
  hierro::Input no_modifier_input;
  no_modifier_input.apply(hierro::KeyEvent { hierro::Key::S, hierro::ButtonState::Pressed });
  test::check(
    !chord_map.pressed(no_modifier_input, "save"),
    "InputMap chord binding does not trigger without its modifier"
  );
  chord_input.begin_frame();
  chord_input.apply(hierro::KeyEvent { hierro::Key::S, hierro::ButtonState::Released });
  test::check(
    chord_map.just_released(chord_input, "save") && !chord_map.pressed(chord_input, "save"),
    "InputMap chord binding reports just_released with the modifier still held"
  );

  hierro::InputMap exact_chord_map;
  exact_chord_map.bind(
    "save",
    hierro::InputBinding::chord(hierro::Key::S, hierro::KeyModifiers::Ctrl)
  );
  exact_chord_map.bind(
    "save_all",
    hierro::InputBinding::chord(
      hierro::Key::S,
      hierro::KeyModifiers::Ctrl | hierro::KeyModifiers::Shift
    )
  );
  hierro::Input exact_chord_input;
  exact_chord_input.apply(
    hierro::KeyEvent { hierro::Key::LeftControl, hierro::ButtonState::Pressed }
  );
  exact_chord_input.apply(
    hierro::KeyEvent { hierro::Key::LeftShift, hierro::ButtonState::Pressed }
  );
  exact_chord_input.apply(
    hierro::KeyEvent { hierro::Key::S, hierro::ButtonState::Pressed }
  );
  test::check(
    exact_chord_map.pressed(exact_chord_input, "save_all")
      && exact_chord_map.just_pressed(exact_chord_input, "save_all")
      && !exact_chord_map.pressed(exact_chord_input, "save")
      && !exact_chord_map.just_pressed(exact_chord_input, "save"),
    "InputMap chord bindings require exact modifier sets and do not cross-trigger"
  );

  const auto chord_doc = hierro::serialize_input_map(chord_map);
  hierro::InputMap chord_roundtrip;
  const auto chord_apply =
    chord_doc ? hierro::apply_input_map_json(chord_roundtrip, *chord_doc) : hierro::Status {};
  hierro::Input chord_roundtrip_input;
  chord_roundtrip_input.apply(
    hierro::KeyEvent { hierro::Key::LeftControl, hierro::ButtonState::Pressed }
  );
  chord_roundtrip_input.apply(
    hierro::KeyEvent { hierro::Key::S, hierro::ButtonState::Pressed }
  );
  test::check(
    chord_doc && chord_apply && (*chord_doc)["actions"]["save"][0].get<std::string>() == "Ctrl+S"
      && chord_roundtrip.pressed(chord_roundtrip_input, "save"),
    "InputMap serializes chord bindings as canonical combo strings and round-trips them"
  );
  hierro::InputMap parsed_chord_map;
  hierro::JsonValue chord_actions(hierro::JsonValue::object_t {});
  chord_actions["tab"] = hierro::JsonValue("Shift+Tab");
  chord_actions["save"] = hierro::JsonValue("Ctrl+S");
  hierro::JsonValue chord_document(hierro::JsonValue::object_t {});
  chord_document["actions"] = std::move(chord_actions);
  const auto parsed_chord_status =
    hierro::apply_input_map_json(parsed_chord_map, chord_document);
  hierro::Input parsed_chord_input;
  parsed_chord_input.apply(
    hierro::KeyEvent { hierro::Key::RightShift, hierro::ButtonState::Pressed }
  );
  parsed_chord_input.apply(hierro::KeyEvent { hierro::Key::Tab, hierro::ButtonState::Pressed });
  test::check(
    parsed_chord_status && parsed_chord_map.pressed(parsed_chord_input, "tab"),
    "InputMap accepts combo strings in JSON"
  );
  return hierro::Ok();
}

hierro::Status run_input_names_and_map() {
  test::check(
    hierro::parse_key("W") == hierro::Key::W
      && hierro::parse_key("left_shift") == hierro::Key::LeftShift
      && hierro::parse_key("LEFT-SHIFT") == hierro::Key::LeftShift
      && hierro::parse_key("left shift") == hierro::Key::LeftShift
      && hierro::parse_key("Num1") == hierro::Key::Num1 && !hierro::parse_key("not-a-key")
      && hierro::key_name(hierro::Key::LeftShift) == "leftshift"
      && hierro::key_name(hierro::Key::Num1) == "num1",
    "core input parses Key names case- and separator-insensitively and round-trips names"
  );
  bool all_key_names_roundtrip = true;
  for (uint16_t value = 0; value <= static_cast<uint16_t>(hierro::Key::F12); ++value) {
    const auto key = static_cast<hierro::Key>(value);
    all_key_names_roundtrip =
      all_key_names_roundtrip && hierro::parse_key(hierro::key_name(key)) == key;
  }
  test::check(
    all_key_names_roundtrip,
    "every Key enum value round-trips through key_name/parse_key"
  );
  bool all_mouse_names_roundtrip = true;
  for (uint8_t value = 0; value < 4; ++value) {
    const auto button = static_cast<hierro::MouseButton>(value);
    all_mouse_names_roundtrip = all_mouse_names_roundtrip
      && hierro::parse_mouse_button(hierro::mouse_button_name(button)) == button;
  }
  test::check(
    all_mouse_names_roundtrip && hierro::parse_mouse_button("Right") == hierro::MouseButton::Right
      && hierro::parse_gamepad_button("left_bumper") == hierro::GamepadButton::LeftBumper
      && hierro::parse_gamepad_button("DPAD-UP") == hierro::GamepadButton::DpadUp
      && hierro::parse_gamepad_axis("left_x") == hierro::GamepadAxis::LeftX
      && hierro::gamepad_button_name(hierro::GamepadButton::LeftBumper) == "leftbumper"
      && hierro::gamepad_axis_name(hierro::GamepadAxis::RightTrigger) == "righttrigger"
      && hierro::parse_key("PageUp") == hierro::Key::PageUp
      && hierro::parse_key("page_down") == hierro::Key::PageDown
      && hierro::parse_key("Insert") == hierro::Key::Insert
      && hierro::parse_key("caps_lock") == hierro::Key::CapsLock
      && hierro::parse_key("num_lock") == hierro::Key::NumLock
      && hierro::parse_mouse_button("mouse_left") == hierro::MouseButton::Left
      && hierro::parse_mouse_button("mouse_side") == hierro::MouseButton::Side
      && hierro::parse_mouse_button("mouse_extra") == hierro::MouseButton::Extra
      && hierro::parse_scroll_direction("wheel_up") == hierro::ScrollDirection::WheelUp
      && hierro::scroll_direction_name(hierro::ScrollDirection::WheelLeft) == "wheelleft",
    "mouse, gamepad, scroll and extended key names parse and serialize consistently"
  );
  bool all_gamepad_names_roundtrip = true;
  for (uint8_t value = 0; value < static_cast<uint8_t>(hierro::GamepadButton::Count); ++value) {
    const auto button = static_cast<hierro::GamepadButton>(value);
    all_gamepad_names_roundtrip = all_gamepad_names_roundtrip
      && hierro::parse_gamepad_button(hierro::gamepad_button_name(button)) == button;
  }
  for (uint8_t value = 0; value < static_cast<uint8_t>(hierro::GamepadAxis::Count); ++value) {
    const auto axis = static_cast<hierro::GamepadAxis>(value);
    all_gamepad_names_roundtrip = all_gamepad_names_roundtrip
      && hierro::parse_gamepad_axis(hierro::gamepad_axis_name(axis)) == axis;
  }
  test::check(
    all_gamepad_names_roundtrip,
    "every gamepad button and axis round-trips through its name helpers"
  );

  hierro::Input gamepad_input;
  hierro::GamepadState pressed_state;
  pressed_state.connected = true;
  pressed_state.buttons[static_cast<size_t>(hierro::GamepadButton::South)] = true;
  gamepad_input.apply(hierro::GamepadEvent { 0, pressed_state });
  test::check(
    gamepad_input.gamepad(0).was_just_pressed(hierro::GamepadButton::South)
      && !gamepad_input.gamepad(0).was_just_released(hierro::GamepadButton::South),
    "GamepadEvent press sets just_pressed without just_released"
  );
  gamepad_input.begin_frame();
  hierro::GamepadState released_state = pressed_state;
  released_state.buttons[static_cast<size_t>(hierro::GamepadButton::South)] = false;
  gamepad_input.apply(hierro::GamepadEvent { 0, released_state });
  gamepad_input.apply(hierro::GamepadEvent { 0, released_state });
  test::check(
    !gamepad_input.gamepad(0).pressed(hierro::GamepadButton::South)
      && gamepad_input.gamepad(0).was_just_released(hierro::GamepadButton::South)
      && !gamepad_input.gamepad(0).was_just_pressed(hierro::GamepadButton::South),
    "GamepadEvent release sets just_released and preserves it for same-frame snapshots"
  );
  gamepad_input.begin_frame();
  test::check(
    !gamepad_input.gamepad(0).was_just_released(hierro::GamepadButton::South),
    "Gamepad just_released clears on the following frame"
  );

  hierro::InputMap map;
  map.bind("jump", hierro::InputBinding::key(hierro::Key::Space))
    .bind("jump", hierro::InputBinding::mouse(hierro::MouseButton::Left))
    .bind("jump", hierro::InputBinding::gamepad(hierro::GamepadButton::South));
  hierro::Input input;
  input.apply(hierro::KeyEvent { hierro::Key::Space, hierro::ButtonState::Pressed });
  test::check(
    map.pressed(input, "jump") && map.just_pressed(input, "jump"),
    "InputMap actions trigger from keyboard bindings"
  );
  input.begin_frame();
  input.apply(hierro::KeyEvent { hierro::Key::Space, hierro::ButtonState::Released });
  test::check(
    map.just_released(input, "jump") && !map.pressed(input, "jump"),
    "InputMap actions report keyboard just_released"
  );
  input.begin_frame();
  input.apply(hierro::MouseButtonEvent { hierro::MouseButton::Left, hierro::ButtonState::Pressed });
  test::check(map.pressed(input, "jump"), "InputMap actions trigger from mouse bindings");
  input.begin_frame();
  hierro::GamepadState jump_pad;
  jump_pad.connected = true;
  jump_pad.buttons[static_cast<size_t>(hierro::GamepadButton::South)] = true;
  input.apply(hierro::GamepadEvent { 0, jump_pad });
  test::check(
    map.pressed(input, "jump") && map.just_pressed(input, "jump"),
    "InputMap actions trigger from gamepad button bindings"
  );
  test::check(!map.pressed(input, "missing"), "InputMap returns false for unknown actions");

  map.bind_axis(
    "move",
    hierro::AxisBinding::digital_pair(
      hierro::InputBinding::key(hierro::Key::A),
      hierro::InputBinding::key(hierro::Key::D)
    )
  );
  map.bind_axis("look", hierro::AxisBinding::gamepad_axis(hierro::GamepadAxis::LeftX, 0.5f, 0.2f));
  hierro::Input axis_input;
  axis_input.apply(hierro::KeyEvent { hierro::Key::D, hierro::ButtonState::Pressed });
  test::check(
    std::abs(map.axis(axis_input, "move") - 1.f) < 0.001f,
    "digital_pair axis returns +1 for the positive binding"
  );
  axis_input.apply(hierro::KeyEvent { hierro::Key::A, hierro::ButtonState::Pressed });
  test::check(
    std::abs(map.axis(axis_input, "move")) < 0.001f,
    "digital_pair axis cancels when both directions are pressed"
  );
  axis_input.apply(hierro::KeyEvent { hierro::Key::D, hierro::ButtonState::Released });
  test::check(
    std::abs(map.axis(axis_input, "move") + 1.f) < 0.001f,
    "digital_pair axis returns -1 for the negative binding"
  );
  hierro::GamepadState look_pad;
  look_pad.connected = true;
  look_pad.axes[static_cast<size_t>(hierro::GamepadAxis::LeftX)] = 1.f;
  axis_input.apply(hierro::GamepadEvent { 0, look_pad });
  test::check(
    std::abs(map.axis(axis_input, "look") - 0.5f) < 0.001f,
    "gamepad axis binding applies scale and deadzone"
  );
  hierro::InputMap clamp_map;
  clamp_map.bind_axis(
    "x",
    hierro::AxisBinding::digital_pair(
      hierro::InputBinding::key(hierro::Key::A),
      hierro::InputBinding::key(hierro::Key::D)
    )
  );
  clamp_map.bind_axis(
    "x",
    hierro::AxisBinding::digital_pair(
      hierro::InputBinding::key(hierro::Key::Left),
      hierro::InputBinding::key(hierro::Key::Right)
    )
  );
  hierro::Input clamp_input;
  clamp_input.apply(hierro::KeyEvent { hierro::Key::D, hierro::ButtonState::Pressed });
  clamp_input.apply(hierro::KeyEvent { hierro::Key::Right, hierro::ButtonState::Pressed });
  test::check(
    std::abs(clamp_map.axis(clamp_input, "x") - 1.f) < 0.001f,
    "InputMap axis sums bindings and clamps to [-1, 1]"
  );

  const auto serialized = hierro::serialize_input_map(map);
  test::check(
    serialized && serialized->is_object() && (*serialized)["actions"]["jump"].is_array()
      && (*serialized)["axes"]["move"].is_array(),
    "serialize_input_map writes actions and axes objects"
  );
  hierro::InputMap roundtrip_map;
  const auto apply_status =
    serialized ? hierro::apply_input_map_json(roundtrip_map, *serialized) : hierro::Status {};
  hierro::Input roundtrip_input;
  roundtrip_input.apply(hierro::KeyEvent { hierro::Key::Space, hierro::ButtonState::Pressed });
  test::check(
    serialized && apply_status && roundtrip_map.pressed(roundtrip_input, "jump"),
    "InputMap JSON serialization round-trips action bindings"
  );
  hierro::InputMap snake_map;
  hierro::JsonValue snake_actions(hierro::JsonValue::object_t {});
  snake_actions["shoot"] = hierro::JsonValue("gamepad:left_bumper");
  hierro::JsonValue snake_document(hierro::JsonValue::object_t {});
  snake_document["actions"] = std::move(snake_actions);
  const auto snake_status = hierro::apply_input_map_json(snake_map, snake_document);
  hierro::Input snake_input;
  hierro::GamepadState snake_pad;
  snake_pad.connected = true;
  snake_pad.buttons[static_cast<size_t>(hierro::GamepadButton::LeftBumper)] = true;
  snake_input.apply(hierro::GamepadEvent { 0, snake_pad });
  test::check(
    snake_status && snake_map.pressed(snake_input, "shoot"),
    "apply_input_map_json accepts gamepad binding names with underscores"
  );

  const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto root =
    std::filesystem::temp_directory_path() / ("hierro_input_map_" + std::to_string(unique));
  const auto base = root / "base";
  const auto overlay = root / "overlay";
  std::error_code error;
  if (
    !std::filesystem::create_directories(base, error)
    || !std::filesystem::create_directories(overlay, error)
  ) {
    return hierro::IoError("failed to create input map test directories");
  }
  {
    std::ofstream output(base / "input.json");
    output
      << R"({"actions":{"jump":["key:space"],"other":["key:o"]},"axes":{"move":[{"negative":"key:a","positive":"key:d","scale":1.0}]}})";
  }
  {
    std::ofstream output(overlay / "input.json");
    output << R"({"actions":{"jump":["key:j"]}})";
  }
  hierro::World map_world;
  auto& server = map_world.ensure_resource<hierro::AssetServer>();
  server.add_root(base);
  server.prepend_root(overlay);
  const auto loaded_map = hierro::load_layered_input_map(map_world, "input.json");
  test::check(
    loaded_map && map_world.has_resource<hierro::InputMap>(),
    "load_layered_input_map loads the merged document"
  );
  if (loaded_map && map_world.has_resource<hierro::InputMap>()) {
    auto& loaded = map_world.resource<hierro::InputMap>();
    const auto pressed_key = [&](std::string_view action, hierro::Key key) {
      hierro::Input temp;
      temp.apply(hierro::KeyEvent { key, hierro::ButtonState::Pressed });
      return loaded.pressed(temp, action);
    };
    hierro::Input temp_axis;
    temp_axis.apply(hierro::KeyEvent { hierro::Key::D, hierro::ButtonState::Pressed });
    test::check(
      pressed_key("jump", hierro::Key::J) && !pressed_key("jump", hierro::Key::Space)
        && pressed_key("other", hierro::Key::O)
        && std::abs(loaded.axis(temp_axis, "move") - 1.f) < 0.001f,
      "load_layered_input_map applies overlay bindings while preserving base actions and axes"
    );
  }
  std::filesystem::remove_all(root, error);
  return hierro::Ok();
}

hierro::Status run_commands_entity_commands() {
  hierro::World world;
  hierro::Commands commands(&world);
  auto root = commands.spawn(CommandMarker { 10 }, CommandTag {});
  test::check(
    root.id() != entt::null && world.valid(root.id()),
    "Commands::spawn allocates a real entity id immediately"
  );
  test::check(
    !world.registry().all_of<CommandMarker, CommandTag>(root.id()),
    "Commands::spawn defers component writes until flush"
  );

  std::vector<entt::entity> children;
  root.with_children([&](hierro::ChildCommands& parent) {
    children.push_back(parent.spawn(CommandMarker { 20 }).id());
    children.push_back(parent.spawn_empty().insert(CommandTag {}).id());
  });
  test::check(
    children.size() == 2 && world.valid(children[0]) && world.valid(children[1])
      && !world.registry().all_of<hierro::Parent>(children[0])
      && !world.registry().all_of<hierro::Parent>(children[1]),
    "ChildCommands::spawn allocates child ids immediately and defers set_parent"
  );

  auto extra = commands.spawn_empty().insert(CommandMarker { 30 }, CommandTag {});
  extra.remove<CommandTag>();
  const auto pre = world.spawn(CommandTag {});
  auto pre_commands = commands.entity(pre);
  pre_commands.remove<CommandTag>().insert(CommandMarker { 40 });
  commands.emplace_or_replace<Position>(root.id(), Position { 5 });
  world.insert_resource<int>(77);
  commands.remove_resource<int>();

  int child_hits = 0;
  int root_hits = 0;
  entt::entity child_current = entt::null;
  entt::entity root_current = entt::null;
  root.observe<CommandEvent>([&](hierro::World&, hierro::Trigger<CommandEvent>& ctx) {
    ++root_hits;
    root_current = ctx.current;
  });
  auto child_commands = commands.entity(children[0]);
  child_commands.observe<CommandEvent>(
    [&](hierro::World&, hierro::Trigger<CommandEvent>& ctx) {
      ++child_hits;
      child_current = ctx.current;
    }
  );
  child_commands.trigger_bubbling(CommandEvent { 9 });
  test::check(
    root_hits == 0 && child_hits == 0,
    "EntityCommands::observe and trigger_bubbling are deferred until flush"
  );
  commands.flush(world);

  test::check(
    world.has<CommandMarker, CommandTag>(root.id())
      && world.get<CommandMarker>(root.id()).value == 10
      && world.get<Position>(root.id()).x == 5,
    "Commands::spawn and emplace_or_replace apply deferred components"
  );
  test::check(
    world.registry().get<hierro::Children>(root.id()).entities.size() == 2
      && world.registry().get<hierro::Parent>(children[0]).entity == root.id()
      && world.registry().get<hierro::Parent>(children[1]).entity == root.id()
      && world.has<CommandMarker>(children[0])
      && world.has<CommandTag>(children[1]),
    "EntityCommands::with_children builds the deferred hierarchy"
  );
  test::check(
    world.has<CommandMarker>(extra.id()) && !world.has<CommandTag>(extra.id())
      && !world.has<CommandTag>(pre) && world.get<CommandMarker>(pre).value == 40,
    "EntityCommands::insert and remove support regular and empty tag components"
  );
  test::check(!world.has_resource<int>(), "Commands::remove_resource removes at flush");
  test::check(
    child_hits == 1 && root_hits == 1 && child_current == children[0]
      && root_current == root.id(),
    "EntityCommands observer and trigger_bubbling run after hierarchy commands"
  );

  const auto single = commands.spawn(CommandMarker { 60 });
  auto parent_for_add = commands.spawn_empty();
  const auto add_child_entity = world.spawn();
  parent_for_add.add_child(add_child_entity);
  commands.flush(world);
  test::check(
    world.valid(single.id()) && world.valid(parent_for_add.id())
      && world.registry().get<hierro::Parent>(add_child_entity).entity == parent_for_add.id(),
    "Commands::entity and EntityCommands::add_child apply deferred hierarchy links"
  );
  commands.entity(single.id()).despawn();
  commands.entity(root.id()).despawn_recursive();
  test::check(
    world.valid(single.id()) && world.valid(root.id()),
    "EntityCommands despawn commands are deferred"
  );
  commands.flush(world);
  test::check(
    !world.valid(single.id()) && !world.valid(root.id()) && !world.valid(children[0])
      && !world.valid(children[1]),
    "EntityCommands::despawn and despawn_recursive remove entities at flush"
  );

  hierro::World fallback_world;
  hierro::Commands unbound;
  auto deferred = unbound.spawn(CommandMarker { 55 });
  test::check(
    deferred.id() == entt::null && !deferred.valid(),
    "Unbound Commands::spawn returns a null EntityCommands handle"
  );
  unbound.flush(fallback_world);
  bool found_deferred = false;
  for (auto entity : fallback_world.registry().view<CommandMarker>()) {
    found_deferred = fallback_world.get<CommandMarker>(entity).value == 55;
  }
  test::check(found_deferred, "Unbound Commands::spawn falls back to deferred world.spawn");
  return hierro::Ok();
}

hierro::Status run_state_machine_semantics() {
  hierro::App app;
  std::vector<std::string> sequence;
  app.add_state(CoreState::A);
  app.add_state(CoreState::A);
  app.add_on_enter(CoreState::A, [&](hierro::World&) { sequence.push_back("enter_a"); });
  app.add_on_exit(CoreState::A, [&](hierro::World&) { sequence.push_back("exit_a"); });
  app.add_on_enter(CoreState::B, [&](hierro::World&) { sequence.push_back("enter_b"); });
  app.add_on_exit(CoreState::B, [&](hierro::World&) { sequence.push_back("exit_b"); });
  std::vector<std::pair<std::optional<CoreState>, std::optional<CoreState>>> observed;
  app.world().observe<hierro::StateTransitionEvent<CoreState>>(
    [&](hierro::World&, const hierro::StateTransitionEvent<CoreState>& event) {
      observed.emplace_back(event.exited, event.entered);
    }
  );
  int changed_runs = 0;
  app.add_system(hierro::Stage::Update, [&](hierro::World&) { ++changed_runs; })
    .run_if(hierro::state_changed<CoreState>());
  HIERRO_RETURN_IF_ERROR(app.update());
  auto& world = app.world();
  auto& state = world.resource<hierro::State<CoreState>>();
  const auto* transition_events =
    world.try_resource<hierro::Events<hierro::StateTransitionEvent<CoreState>>>();
  test::check(
    state.get() == CoreState::A && sequence == std::vector<std::string> { "enter_a" }
      && observed.size() == 1 && !observed[0].first && observed[0].second == CoreState::A
      && transition_events && !transition_events->empty() && changed_runs == 1,
    "add_state runs initial OnEnter and StateTransitionEvent once during Startup"
  );

  sequence.clear();
  observed.clear();
  world.resource<hierro::NextState<CoreState>>().set(CoreState::A);
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    sequence.empty() && observed.empty() && state.get() == CoreState::A && changed_runs == 1,
    "NextState::set(same) skips exit, despawn, enter, and transition events"
  );

  const auto scoped = world.spawn(hierro::StateScoped<CoreState> { CoreState::A });
  world.resource<hierro::NextState<CoreState>>().force_set(CoreState::A);
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    sequence == std::vector<std::string> { "exit_a", "enter_a" } && observed.size() == 1
      && observed[0].first == CoreState::A && observed[0].second == CoreState::A
      && !world.registry().valid(scoped) && changed_runs == 2,
    "NextState::force_set(same) forces exit, despawn, enter, and event dispatch"
  );

  sequence.clear();
  observed.clear();
  world.resource<hierro::NextState<CoreState>>().set(CoreState::B);
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    sequence == std::vector<std::string> { "exit_a", "enter_b" } && observed.size() == 1
      && observed[0].first == CoreState::A && observed[0].second == CoreState::B
      && state.get() == CoreState::B,
    "State transitions dispatch StateTransitionEvent with exited and entered states"
  );

  hierro::App duplicate_app;
  int enters = 0;
  duplicate_app.add_state(CoreState::C);
  duplicate_app.add_state(CoreState::C);
  duplicate_app.add_on_enter(CoreState::C, [&](hierro::World&) { ++enters; });
  HIERRO_RETURN_IF_ERROR(duplicate_app.update());
  HIERRO_RETURN_IF_ERROR(duplicate_app.update());
  test::check(enters == 1, "Duplicate add_state registrations do not duplicate initial callbacks");
  return hierro::Ok();
}

hierro::Status run_plugins_and_errors() {
  int builds = 0;
  hierro::App app;
  test::check(!app.has_plugin<CountingPlugin>(), "has_plugin is false before registration");
  app.add_plugin<CountingPlugin>(&builds);
  test::check(app.has_plugin<CountingPlugin>(), "has_plugin is true after registration");
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(builds == 1, "finish builds each registered plugin once");
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(builds == 1, "finish is idempotent");

  app.add_plugin<CountingPlugin>(&builds);
  auto late = app.update();
  test::check(
    !late && late.error().code == hierro::Code::FailedPrecondition,
    "adding a plugin after finish fails"
  );

  int duplicate_builds = 0;
  hierro::App duplicate_app;
  duplicate_app.add_plugin<CountingPlugin>(&duplicate_builds);
  duplicate_app.add_plugin<CountingPlugin>(&duplicate_builds);
  auto duplicate = duplicate_app.finish();
  test::check(
    !duplicate && duplicate.error().code == hierro::Code::InvalidArgument,
    "duplicate plugin registration fails finish"
  );
  test::check(duplicate_builds == 0, "duplicate registration blocks building");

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

class MockDebugUi final: public hierro::DebugUi {
public:
  int texts = 0;

  void text(std::string_view) override {
    ++texts;
  }

  void text_muted(std::string_view) override {}

  void separator() override {}

  bool checkbox(std::string_view, bool&) override {
    return false;
  }

  bool slider_float(std::string_view, float&, float, float, std::string_view) override {
    return false;
  }

  bool slider_int(std::string_view, int&, int, int) override {
    return false;
  }

  bool drag_float(std::string_view, float&, float, float, float) override {
    return false;
  }

  bool combo(std::string_view, int&, std::span<const std::string_view>) override {
    return false;
  }

  bool button(std::string_view) override {
    return false;
  }

  bool collapsing_header(std::string_view, bool) override {
    return false;
  }

  void progress_bar(float, std::string_view) override {}

  void graph_image(std::string_view, uint32_t, uint32_t) override {}

  void push_id(std::string_view) override {}

  void pop_id() override {}
};

hierro::Status run_event_cursors() {
  hierro::App app;
  app.add_event<int>();
  int sent = 0;
  std::vector<int> first;
  std::vector<int> second;
  std::vector<int> gated;
  bool gate = false;
  app.add_system(
    hierro::Stage::Update,
    [&](hierro::World& world) { world.send_event(++sent); }
  );
  app.add_system(
    hierro::Stage::Update,
    [&first, cursor = hierro::EventCursor<int> {}](hierro::World& world) mutable {
      world.read_events(cursor, [&](const int& value) { first.push_back(value); });
    }
  );
  app.add_system(
    hierro::Stage::Update,
    [&second, cursor = hierro::EventCursor<int> {}](hierro::World& world) mutable {
      world.read_events(cursor, [&](const int& value) { second.push_back(value); });
    }
  );
  app
    .add_system(
      hierro::Stage::Update,
      [&gated, cursor = hierro::EventCursor<int> {}](hierro::World& world) mutable {
        world.read_events(cursor, [&](const int& value) { gated.push_back(value); });
      }
    )
    .run_if([&](const hierro::World&) { return gate; });

  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(first == std::vector<int>({ 1 }), "first EventCursor sees a current-frame event");
  test::check(second == std::vector<int>({ 1 }), "independent EventCursor keeps its own cursor");
  test::check(gated.empty(), "run_if skipped EventCursor does not consume events");

  gate = true;
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    first == std::vector<int>({ 1, 2 }) && second == std::vector<int>({ 1, 2 }),
    "independent EventCursor cursors do not interfere"
  );
  test::check(
    gated == std::vector<int>({ 1, 2 }),
    "a skipped EventCursor catches up on the next frame"
  );

  hierro::App fixed;
  fixed.add_plugin<hierro::TimePlugin>(0.03f);
  fixed.set_fixed_time(hierro::FixedTimeConfig { 0.01f, 4 });
  fixed.add_event<int>();
  int fixed_sent = 0;
  std::vector<int> fixed_seen;
  fixed.add_system(
    hierro::Stage::FixedUpdate,
    [&](hierro::World& world) { world.send_event(++fixed_sent); }
  );
  fixed.add_system(
    hierro::Stage::FixedUpdate,
    [&fixed_seen, cursor = hierro::EventCursor<int> {}](hierro::World& world) mutable {
      world.read_events(cursor, [&](const int& value) { fixed_seen.push_back(value); });
    }
  );
  HIERRO_RETURN_IF_ERROR(fixed.update());
  test::check(
    fixed_seen == std::vector<int>({ 1, 2, 3 }),
    "an EventCursor advances once per FixedUpdate step without duplicates"
  );
  return hierro::Ok();
}

hierro::Status run_hierarchy_and_change_tracking() {
  hierro::World world;
  const auto root = world.spawn();
  const auto child = world.spawn();
  const auto grandchild = world.spawn();
  world.set_parent(child, root);
  world.set_parent(grandchild, child);
  test::check(
    world.registry().get<hierro::Children>(root).entities.size() == 1
      && world.registry().get<hierro::Children>(root).entities.front() == child,
    "set_parent populates the parent Children cache"
  );
  world.set_parent(grandchild, root);
  test::check(
    world.registry().get<hierro::Children>(child).entities.empty()
      && world.registry().get<hierro::Children>(root).entities.size() == 2,
    "set_parent reparents a child and updates both Children caches"
  );
  world.set_parent(root, grandchild);
  test::check(!world.registry().all_of<hierro::Parent>(root), "set_parent rejects cycles");
  world.set_parent(grandchild, entt::null);
  test::check(
    !world.registry().all_of<hierro::Parent>(grandchild)
      && world.registry().get<hierro::Children>(root).entities.size() == 1,
    "set_parent(null) detaches the child from the old parent"
  );

  world.set_parent(root, child);
  world.set_parent(grandchild, child);
  world.despawn_recursive(root);
  test::check(
    !world.registry().valid(root) && !world.registry().valid(child)
      && !world.registry().valid(grandchild),
    "despawn_recursive removes the complete subtree"
  );

  const auto delay_root = world.spawn();
  const auto delay_child = world.spawn();
  world.set_parent(delay_child, delay_root);
  hierro::Commands commands(&world);
  commands.despawn_recursive(delay_root);
  test::check(
    world.registry().valid(delay_root) && world.registry().valid(delay_child),
    "Commands::despawn_recursive is delayed until flush"
  );
  commands.flush(world);
  test::check(
    !world.registry().valid(delay_root) && !world.registry().valid(delay_child),
    "Commands::despawn_recursive applies after flush"
  );

  const auto command_parent = world.spawn();
  const auto command_child = world.spawn();
  hierro::Commands hierarchy_commands(&world);
  hierarchy_commands.set_parent(command_child, command_parent);
  test::check(
    !world.registry().all_of<hierro::Parent>(command_child),
    "Commands::set_parent is delayed until flush"
  );
  hierarchy_commands.flush(world);
  test::check(
    world.registry().get<hierro::Parent>(command_child).entity == command_parent
      && world.registry().get<hierro::Children>(command_parent).entities.size() == 1,
    "Commands::set_parent applies hierarchy links after flush"
  );

  const auto existing_entity = world.spawn(Position { 1 });
  auto& tracker = world.enable_change_tracking<Position>();
  hierro::ChangeCursor cursor;
  test::check(
    !tracker.is_changed(existing_entity, cursor),
    "ChangeTracker only observes changes after it is enabled"
  );
  const auto tracked_entity = world.spawn(Position { 1 });
  test::check(
    tracker.is_added(tracked_entity, cursor) && tracker.is_changed(tracked_entity, cursor),
    "ChangeTracker reports component additions"
  );
  tracker.advance(cursor);
  world.advance_change_tick();
  world.mark_changed<Position>(tracked_entity);
  test::check(
    tracker.is_changed(tracked_entity, cursor),
    "mark_changed triggers on_update"
  );
  tracker.advance(cursor);
  world.advance_change_tick();
  world.registry().remove<Position>(tracked_entity);
  bool saw_removed = false;
  tracker.for_each_removed(cursor, [&](entt::entity entity) {
    saw_removed = saw_removed || entity == tracked_entity;
  });
  test::check(
    tracker.any_removed_since(cursor) && saw_removed,
    "ChangeTracker reports removed components"
  );
  tracker.advance(cursor);
  test::check(
    !tracker.any_since(cursor) && !tracker.any_removed_since(cursor),
    "ChangeCursor advancement consumes observed changes"
  );
  return hierro::Ok();
}

hierro::Status run_change_cursor_independence() {
  struct Tracked {
    int value = 0;
  };
  struct Observed {
    int added = 0;
    int changed = 0;
    int removed = 0;
  };

  hierro::World world;
  auto& tracker = world.enable_change_tracking<Tracked>();
  hierro::ChangeCursor first_cursor;
  hierro::ChangeCursor second_cursor;
  Observed first;
  Observed second;
  const auto observe = [&tracker](hierro::ChangeCursor& cursor, Observed& out) {
    tracker.for_each_added(cursor, [&out](entt::entity) { ++out.added; });
    tracker.for_each_changed(cursor, [&out](entt::entity) { ++out.changed; });
    tracker.for_each_removed(cursor, [&out](entt::entity) { ++out.removed; });
    tracker.advance(cursor);
  };

  hierro::Schedule schedule;
  schedule.add_system(hierro::Stage::Update, [&](hierro::World&) {
    observe(first_cursor, first);
  });
  schedule.add_system(hierro::Stage::Update, [&](hierro::World&) {
    observe(second_cursor, second);
  });

  const auto entity = world.spawn(Tracked { 1 });
  HIERRO_RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(
    first.added == 1 && second.added == 1 && first.changed == 1 && second.changed == 1,
    "independent cursors both observe component additions"
  );

  world.advance_change_tick();
  world.emplace_or_replace<Tracked>(entity, 2);
  HIERRO_RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(
    first.changed == 2 && second.changed == 2,
    "independent cursors both observe component updates"
  );

  world.advance_change_tick();
  world.mark_changed<Tracked>(entity);
  HIERRO_RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(
    first.changed == 3 && second.changed == 3,
    "independent cursors both observe mark_changed"
  );

  world.advance_change_tick();
  world.registry().remove<Tracked>(entity);
  HIERRO_RETURN_IF_ERROR(schedule.run_stage(hierro::Stage::Update, world));
  test::check(
    first.removed == 1 && second.removed == 1,
    "independent cursors both observe component removal"
  );
  return hierro::Ok();
}

hierro::Status run_deferred_events() {
  struct TriggerEvent {
    int value = 0;
  };

  hierro::World world;
  const auto target = world.spawn();
  const auto despawned = world.spawn();
  world.despawn(despawned);
  int triggered = 0;
  int last_value = 0;
  entt::entity last_target = entt::null;
  world.observe<TriggerEvent>(
    [&](hierro::World&, entt::entity event_target, const TriggerEvent& event) {
      ++triggered;
      last_target = event_target;
      last_value = event.value;
    }
  );

  hierro::Commands commands(&world);
  commands.trigger(TriggerEvent { 1 });
  commands.trigger(target, TriggerEvent { 2 });
  commands.trigger(despawned, TriggerEvent { 3 });
  commands.send_event(42);
  test::check(triggered == 0, "Commands::trigger is deferred until flush");
  test::check(
    !world.try_resource<hierro::Events<int>>(),
    "Commands::send_event is deferred until flush"
  );

  commands.flush(world);
  test::check(triggered == 2 && last_value == 2 && last_target == target,
              "Commands::trigger dispatches to observers and skips despawned targets");
  const auto* events = world.try_resource<hierro::Events<int>>();
  bool saw_event = false;
  if (events) {
    for (const auto value : events->current()) {
      saw_event = saw_event || value == 42;
    }
  }
  test::check(saw_event, "Commands::send_event sends the deferred event");

  last_target = entt::null;
  world.entity(target).trigger(TriggerEvent { 4 });
  test::check(
    triggered == 3 && last_value == 4 && last_target == target,
    "EntityMut::trigger dispatches to observers"
  );
  return hierro::Ok();
}

hierro::Status run_entity_observers() {
  using namespace app_core_scene_test;
  hierro::World world;
  const auto root = world.spawn();
  const auto mid = world.spawn();
  const auto child = world.spawn();
  world.set_parent(mid, root);
  world.set_parent(child, mid);

  std::vector<std::string> order;
  int global_count = 0;
  entt::entity last_target = entt::null;
  entt::entity last_current = entt::null;
  world.observe_entity<ObserverEvent>(
    child,
    [&](hierro::World&, hierro::Trigger<ObserverEvent>&) { order.push_back("child"); }
  );
  world.entity(mid).observe<ObserverEvent>(
    [&](hierro::World&, const ObserverEvent&) { order.push_back("mid"); }
  );
  world.observe_entity<ObserverEvent>(
    root,
    [&](hierro::World&, const ObserverEvent&) { order.push_back("root"); }
  );
  world.observe<ObserverEvent>([&](hierro::World&, hierro::Trigger<ObserverEvent>& ctx) {
    order.push_back("global");
    ++global_count;
    last_target = ctx.target;
    last_current = ctx.current;
  });

  world.trigger<ObserverEvent>(child, ObserverEvent { 1 });
  test::check(
    order == std::vector<std::string> { "child", "global" } && global_count == 1
      && last_target == child && last_current == child,
    "non-bubbling trigger dispatches only the target entity and global observers"
  );

  order.clear();
  global_count = 0;
  last_target = entt::null;
  last_current = entt::null;
  world.trigger_bubbling<ObserverEvent>(child, ObserverEvent { 2 });
  test::check(
    order == std::vector<std::string> { "child", "mid", "root", "global" }
      && global_count == 1 && last_target == child && last_current == child,
    "trigger_bubbling propagates child -> parent -> root then global observers"
  );

  order.clear();
  global_count = 0;
  world.entity(child).trigger_bubbling(ObserverEvent { 3 });
  test::check(
    order == std::vector<std::string> { "child", "mid", "root", "global" } && global_count == 1,
    "EntityMut::trigger_bubbling uses the same bubbling path"
  );

  int stop_child = 0;
  int stop_mid = 0;
  int stop_root = 0;
  int stop_global = 0;
  bool stopped_in_global = false;
  entt::entity stop_global_current = entt::null;
  world.observe_entity<StopEvent>(
    child,
    [&](hierro::World&, hierro::Trigger<StopEvent>&) { ++stop_child; }
  );
  world.observe_entity<StopEvent>(mid, [&](hierro::World&, hierro::Trigger<StopEvent>& ctx) {
    ++stop_mid;
    ctx.stop_propagation();
  });
  world.observe_entity<StopEvent>(
    root,
    [&](hierro::World&, hierro::Trigger<StopEvent>&) { ++stop_root; }
  );
  world.observe<StopEvent>([&](hierro::World&, hierro::Trigger<StopEvent>& ctx) {
    ++stop_global;
    stopped_in_global = ctx.propagation_stopped();
    stop_global_current = ctx.current;
  });
  world.trigger_bubbling<StopEvent>(child, StopEvent {});
  test::check(
    stop_child == 1 && stop_mid == 1 && stop_root == 0 && stop_global == 1
      && stopped_in_global && stop_global_current == child,
    "stop_propagation halts parent bubbling while still dispatching global observers"
  );

  int pending_child = 0;
  int pending_root = 0;
  const auto pending_parent = world.spawn();
  const auto pending_child_entity = world.spawn();
  world.set_parent(pending_child_entity, pending_parent);
  world.observe_entity<PendingEvent>(
    pending_child_entity,
    [&](hierro::World& w, hierro::Trigger<PendingEvent>&) {
      ++pending_child;
      w.observe_entity<PendingEvent>(
        pending_parent,
        [&](hierro::World&, const PendingEvent&) { ++pending_root; }
      );
    }
  );
  world.trigger_bubbling<PendingEvent>(pending_child_entity, PendingEvent {});
  test::check(
    pending_child == 1 && pending_root == 0,
    "entity observers added during dispatch do not fire in the same propagation"
  );
  world.trigger_bubbling<PendingEvent>(pending_child_entity, PendingEvent {});
  test::check(
    pending_child == 2 && pending_root == 1,
    "entity observers added during dispatch fire on the next propagation"
  );

  int cycle_a = 0;
  int cycle_b = 0;
  const auto cycle_one = world.spawn();
  const auto cycle_two = world.spawn();
  world.set_parent(cycle_two, cycle_one);
  world.registry().emplace_or_replace<hierro::Parent>(cycle_one, hierro::Parent { cycle_two });
  world.observe_entity<StopEvent>(
    cycle_one,
    [&](hierro::World&, hierro::Trigger<StopEvent>&) { ++cycle_a; }
  );
  world.observe_entity<StopEvent>(
    cycle_two,
    [&](hierro::World&, hierro::Trigger<StopEvent>&) { ++cycle_b; }
  );
  world.trigger_bubbling<StopEvent>(cycle_two, StopEvent {});
  test::check(
    cycle_a == 1 && cycle_b == 1,
    "trigger_bubbling terminates on cyclic Parent chains"
  );

  int invalid_observer = 0;
  const auto dead = world.spawn();
  world.despawn(dead);
  world.observe_entity<ObserverEvent>(
    dead,
    [&](hierro::World&, hierro::Trigger<ObserverEvent>&) { ++invalid_observer; }
  );
  world.observe_entity<ObserverEvent>(
    entt::null,
    [&](hierro::World&, hierro::Trigger<ObserverEvent>&) { ++invalid_observer; }
  );
  const int global_before = global_count;
  world.trigger_bubbling<ObserverEvent>(dead, ObserverEvent {});
  test::check(
    invalid_observer == 0 && global_count == global_before,
    "observing or bubbling an invalid entity is ignored"
  );
  world.trigger<ObserverEvent>(dead, ObserverEvent {});
  test::check(
    invalid_observer == 0 && global_count == global_before + 1,
    "non-bubbling trigger on a dead entity skips entity observers but still reaches global observers"
  );

  int cleanup_hits = 0;
  const auto cleanup_root = world.spawn();
  const auto cleanup_child = world.spawn();
  world.set_parent(cleanup_child, cleanup_root);
  world.observe_entity<CleanupEvent>(
    cleanup_root,
    [&](hierro::World&, hierro::Trigger<CleanupEvent>&) { ++cleanup_hits; }
  );
  world.observe_entity<CleanupEvent>(
    cleanup_child,
    [&](hierro::World&, hierro::Trigger<CleanupEvent>&) { ++cleanup_hits; }
  );
  auto* cleanup_list = world.try_resource<hierro::EntityObserverList<CleanupEvent>>();
  test::check(
    cleanup_list != nullptr && cleanup_list->callbacks.size() == 2,
    "entity observers are stored per event and entity"
  );
  world.despawn_recursive(cleanup_root);
  test::check(
    cleanup_list != nullptr && cleanup_list->callbacks.empty(),
    "despawn_recursive clears observers for every destroyed descendant"
  );
  const auto reused = world.spawn();
  world.trigger_bubbling<CleanupEvent>(reused, CleanupEvent {});
  test::check(
    cleanup_hits == 0,
    "reusing an entity slot after destroy does not trigger cleared observers"
  );
  world.despawn(reused);

  const auto single = world.spawn();
  world.observe_entity<CleanupEvent>(
    single,
    [&](hierro::World&, hierro::Trigger<CleanupEvent>&) { ++cleanup_hits; }
  );
  world.despawn(single);
  test::check(
    cleanup_list != nullptr && cleanup_list->callbacks.empty(),
    "despawn clears observers bound to the destroyed entity"
  );
  return hierro::Ok();
}

hierro::Status run_type_registry_and_scene_io() {
  using namespace app_core_scene_test;
  hierro::World world;
  auto& types = world.ensure_resource<hierro::TypeRegistry>();
  types.register_component<SceneName>("SceneName");
  types.register_component<SceneValue>("SceneValue");

  const auto root = world.spawn();
  world.emplace<SceneName>(root, SceneName { "Root" });
  const auto mid = world.spawn();
  world.emplace<SceneName>(mid, SceneName { "Mid" });
  world.emplace<SceneValue>(mid, SceneValue { 2 });
  const auto leaf = world.spawn();
  world.emplace<SceneValue>(leaf, SceneValue { 3 });
  const auto sibling = world.spawn();
  world.emplace<SceneName>(sibling, SceneName { "Sibling" });
  const auto bare_parent = world.spawn();
  const auto bare_child = world.spawn();
  world.emplace<SceneName>(bare_child, SceneName { "BareChild" });
  world.emplace<SceneValue>(bare_child, SceneValue { 9 });
  world.set_parent(mid, root);
  world.set_parent(leaf, mid);
  world.set_parent(sibling, root);
  world.set_parent(bare_child, bare_parent);

  const auto scene = hierro::serialize_scene(world);
  test::check(
    scene && scene->is_object() && (*scene)["version"].get<double>() == 1.0
      && (*scene)["entities"].is_array(),
    "serialize_scene emits versioned entity array JSON"
  );
  if (!scene) {
    return hierro::Ok();
  }
  const auto& encoded_entities = (*scene)["entities"].get<hierro::JsonValue::array_t>();
  test::check(
    encoded_entities.size() == 6,
    "serialize_scene includes component entities and bare ancestor entities"
  );
  const auto find_name_index = [&](std::string_view name) -> std::optional<size_t> {
    for (size_t i = 0; i < encoded_entities.size(); ++i) {
      const auto& components =
        encoded_entities[i]["components"].get<hierro::JsonValue::object_t>();
      const auto found = components.find("SceneName");
      if (found != components.end() && found->second["value"].get<std::string>() == name) {
        return i;
      }
    }
    return std::nullopt;
  };
  const auto root_index = find_name_index("Root");
  const auto mid_index = find_name_index("Mid");
  const auto sibling_index = find_name_index("Sibling");
  const auto bare_child_index = find_name_index("BareChild");
  std::optional<size_t> leaf_index;
  std::optional<size_t> bare_parent_index;
  for (size_t i = 0; i < encoded_entities.size(); ++i) {
    const auto& components =
      encoded_entities[i]["components"].get<hierro::JsonValue::object_t>();
    if (const auto found = components.find("SceneValue");
        found != components.end() && components.find("SceneName") == components.end()
        && found->second["count"].get<double>() == 3.0) {
      leaf_index = i;
    }
    if (components.empty() && encoded_entities[i]["parent"].is_null()) {
      bare_parent_index = i;
    }
  }
  test::check(
    root_index && mid_index && leaf_index && sibling_index && bare_child_index
      && bare_parent_index && *root_index < *mid_index && *mid_index < *leaf_index
      && encoded_entities[*mid_index]["parent"].get<double>() == double(*root_index)
      && encoded_entities[*leaf_index]["parent"].get<double>() == double(*mid_index)
      && encoded_entities[*sibling_index]["parent"].get<double>() == double(*root_index)
      && encoded_entities[*bare_child_index]["parent"].get<double>() == double(*bare_parent_index)
      && encoded_entities[*bare_parent_index]["components"].is_object(),
    "serialize_scene orders parents before children and records parent indices"
  );

  hierro::World loaded_world;
  auto& loaded_types = loaded_world.ensure_resource<hierro::TypeRegistry>();
  loaded_types.register_component<SceneName>("SceneName");
  loaded_types.register_component<SceneValue>("SceneValue");
  const auto loaded = hierro::instantiate_scene(loaded_world, *scene);
  test::check(
    loaded && loaded->size() == encoded_entities.size(),
    "instantiate_scene recreates every serialized entity"
  );
  if (loaded && root_index && mid_index && leaf_index && sibling_index && bare_child_index
      && bare_parent_index) {
    test::check(
      loaded_world.get<SceneName>((*loaded)[*root_index]).value == "Root"
        && loaded_world.get<SceneName>((*loaded)[*mid_index]).value == "Mid"
        && loaded_world.get<SceneValue>((*loaded)[*mid_index]).count == 2
        && loaded_world.get<SceneValue>((*loaded)[*leaf_index]).count == 3
        && loaded_world.get<SceneValue>((*loaded)[*bare_child_index]).count == 9
        && loaded_world.registry().get<hierro::Parent>((*loaded)[*mid_index]).entity
          == (*loaded)[*root_index]
        && loaded_world.registry().get<hierro::Parent>((*loaded)[*leaf_index]).entity
          == (*loaded)[*mid_index]
        && loaded_world.registry().get<hierro::Parent>((*loaded)[*bare_child_index]).entity
          == (*loaded)[*bare_parent_index],
      "instantiate_scene restores components and multi-level Parent links"
    );
  }

  std::array<entt::entity, 1> partial_roots { mid };
  const auto partial = hierro::serialize_scene(world, partial_roots);
  bool partial_ok = partial && partial->is_object();
  if (partial_ok) {
    const auto& partial_entities = (*partial)["entities"].get<hierro::JsonValue::array_t>();
    partial_ok = partial_entities.size() == 2 && partial_entities[0]["parent"].is_null()
      && partial_entities[1]["parent"].get<double>() == 0.0
      && partial_entities[1]["components"]["SceneValue"]["count"].get<double>() == 3.0;
  }
  test::check(partial_ok, "serialize_scene with roots exports only the subtree");

  if (partial_ok && partial) {
    const auto attach_parent = loaded_world.spawn();
    const auto attached = hierro::instantiate_scene(loaded_world, *partial, attach_parent);
    test::check(
      attached && attached->size() == 2
        && loaded_world.registry().get<hierro::Parent>((*attached)[0]).entity == attach_parent
        && loaded_world.registry().get<hierro::Parent>((*attached)[1]).entity == (*attached)[0]
        && loaded_world.registry().try_get<hierro::Children>(attach_parent) != nullptr
        && !loaded_world.registry().get<hierro::Children>(attach_parent).entities.empty(),
      "instantiate_scene attaches root entities to attach_parent"
    );
  }

  const auto json_text = hierro::serialize_scene_json(world, {}, false);
  test::check(
    json_text && !json_text->empty(),
    "serialize_scene_json returns compact JSON text"
  );
  if (json_text) {
    hierro::World json_world;
    auto& json_types = json_world.ensure_resource<hierro::TypeRegistry>();
    json_types.register_component<SceneName>("SceneName");
    json_types.register_component<SceneValue>("SceneValue");
    const auto json_loaded = hierro::instantiate_scene_json(json_world, *json_text);
    test::check(
      json_loaded && json_loaded->size() == encoded_entities.size(),
      "instantiate_scene_json round-trips serialized scene text"
    );
  }

  const auto scene_path =
    std::filesystem::temp_directory_path() / "hierro-scene-io-test.json";
  std::error_code remove_error;
  std::filesystem::remove(scene_path, remove_error);
  const auto save_status = hierro::save_scene_file(world, scene_path);
  test::check(
    save_status && std::filesystem::exists(scene_path),
    "save_scene_file writes a scene file"
  );
  if (save_status) {
    const auto file_loaded = hierro::load_scene_file(loaded_world, scene_path);
    test::check(
      file_loaded && file_loaded->size() == encoded_entities.size(),
      "load_scene_file instantiates entities from disk"
    );
  }
  std::filesystem::remove(scene_path, remove_error);

  hierro::World transform_world;
  auto& transform_types = transform_world.ensure_resource<hierro::TypeRegistry>();
  transform_types.register_component<hierro::Transform>("Transform");
  transform_types.register_component<hierro::Visibility>("Visibility");
  const auto transform_entity = transform_world.spawn();
  transform_world.emplace<hierro::Transform>(
    transform_entity,
    hierro::Transform::from_xyz(1.f, 2.f, 3.f).with_scale(2.f)
  );
  transform_world.emplace<hierro::Visibility>(transform_entity, hierro::Visibility::Hidden);
  const auto transform_scene = hierro::serialize_scene(transform_world);
  hierro::World transform_loaded_world;
  auto& transform_loaded_types = transform_loaded_world.ensure_resource<hierro::TypeRegistry>();
  transform_loaded_types.register_component<hierro::Transform>("Transform");
  transform_loaded_types.register_component<hierro::Visibility>("Visibility");
  const auto transform_loaded =
    transform_scene ? hierro::instantiate_scene(transform_loaded_world, *transform_scene)
                    : hierro::StatusOr<std::vector<entt::entity>>(
                        std::unexpected(transform_scene.error())
                      );
  test::check(
    transform_loaded && transform_loaded->size() == 1
      && transform_loaded_world.get<hierro::Transform>((*transform_loaded)[0]).position
        == glm::vec3(1.f, 2.f, 3.f)
      && transform_loaded_world.get<hierro::Transform>((*transform_loaded)[0]).scale
        == glm::vec3(2.f)
      && transform_loaded_world.get<hierro::Visibility>((*transform_loaded)[0])
        == hierro::Visibility::Hidden,
    "scene serialization round-trips core Transform and Visibility components"
  );

  hierro::World rollback_world;
  auto& rollback_types = rollback_world.ensure_resource<hierro::TypeRegistry>();
  rollback_types.register_component<SceneName>("SceneName");
  rollback_types.register_component<SceneValue>("SceneValue");
  const auto attach_parent = rollback_world.spawn();
  const auto count_alive = [](hierro::World& target) {
    size_t count = 0;
    for (const auto entity : target.registry().storage<entt::entity>()) {
      if (target.valid(entity)) {
        ++count;
      }
    }
    return count;
  };
  const size_t alive_before = count_alive(rollback_world);
  const auto unknown_component = hierro::instantiate_scene_json(
    rollback_world,
    R"({"version":1,"entities":[{"parent":null,"components":{"MissingType":{}}}]})"
  );
  test::check(
    !unknown_component && unknown_component.error().code == hierro::Code::InvalidArgument
      && count_alive(rollback_world) == alive_before,
    "instantiate_scene rejects unknown components atomically"
  );
  const auto invalid_parent = hierro::instantiate_scene_json(
    rollback_world,
    R"({"version":1,"entities":[{"parent":4,"components":{}}]})"
  );
  test::check(
    !invalid_parent && invalid_parent.error().code == hierro::Code::InvalidArgument
      && count_alive(rollback_world) == alive_before,
    "instantiate_scene rejects out-of-range parent indices atomically"
  );
  const auto cyclic_parent = hierro::instantiate_scene_json(
    rollback_world,
    R"({"version":1,"entities":[{"parent":1,"components":{}},{"parent":0,"components":{}}]})"
  );
  test::check(
    !cyclic_parent && cyclic_parent.error().code == hierro::Code::InvalidArgument
      && count_alive(rollback_world) == alive_before,
    "instantiate_scene rejects cyclic parent references atomically"
  );
  const auto failed_component = hierro::instantiate_scene_json(
    rollback_world,
    R"({"version":1,"entities":[{"parent":null,"components":{"SceneName":{"value":"ok"}}},{"parent":0,"components":{"SceneValue":{"count":"bad"}}}]})",
    attach_parent
  );
  const auto* rollback_children =
    rollback_world.registry().try_get<hierro::Children>(attach_parent);
  test::check(
    !failed_component && failed_component.error().code == hierro::Code::InvalidArgument
      && count_alive(rollback_world) == alive_before
      && (rollback_children == nullptr || rollback_children->entities.empty()),
    "instantiate_scene rolls back entities and hierarchy after component decode failure"
  );
  return hierro::Ok();
}

hierro::Status run_plugin_groups() {
  GroupPluginA::builds = 0;
  GroupPluginB::builds = 0;
  GroupPluginC::builds = 0;
  hierro::App app;
  hierro::PluginGroupBuilder builder;
  builder.add<GroupPluginA>().add<GroupPluginB>().disable<GroupPluginB>().add<GroupPluginC>();
  test::check(
    builder.contains<GroupPluginA>() && builder.is_enabled<GroupPluginA>()
      && !builder.is_enabled<GroupPluginB>() && builder.contains<GroupPluginC>(),
    "PluginGroupBuilder tracks enabled entries"
  );
  builder.set<GroupPluginA>();
  builder.enable<GroupPluginB>();
  builder.replace<GroupPluginC, GroupPluginB>();
  app.add_plugins(std::move(builder));
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(
    GroupPluginA::builds == 1 && GroupPluginB::builds == 1,
    "PluginGroupBuilder expands enabled plugins in order"
  );
  test::check(GroupPluginC::builds == 0, "PluginGroupBuilder replace disables the old plugin");

  hierro::App minimal;
  minimal.add_plugins(hierro::MinimalPlugins {});
  HIERRO_RETURN_IF_ERROR(minimal.finish());
  test::check(
    minimal.has_plugin<hierro::TimePlugin>() && minimal.has_plugin<hierro::InputPlugin>()
      && minimal.has_plugin<hierro::AssetPlugin>(),
    "MinimalPlugins expands TimePlugin, InputPlugin and AssetPlugin"
  );
  return hierro::Ok();
}

hierro::Status run_clipboard_gamepad_and_file_drop() {
  hierro::Clipboard clipboard;
  clipboard.write("hello \xE4\xB8\xAD\xE6\x96\x87");
  test::check(
    clipboard.read() == "hello \xE4\xB8\xAD\xE6\x96\x87",
    "Clipboard falls back to memory"
  );
  clipboard.get_text = [] { return std::string("system"); };
  test::check(clipboard.read() == "system", "Clipboard prefers the system getter");
  clipboard.set_text = [&clipboard](std::string_view text) { clipboard.fallback_text = text; };
  clipboard.write("updated");
  test::check(
    clipboard.read() == "system" && clipboard.fallback_text == "updated",
    "Clipboard invokes the system setter and keeps a fallback"
  );

  hierro::GamepadState gamepad;
  gamepad.buttons[static_cast<size_t>(hierro::GamepadButton::South)] = true;
  gamepad.just_pressed[static_cast<size_t>(hierro::GamepadButton::South)] = true;
  gamepad.axes[static_cast<size_t>(hierro::GamepadAxis::LeftX)] = 0.5f;
  test::check(gamepad.pressed(hierro::GamepadButton::South), "Gamepad reports pressed buttons");
  test::check(
    gamepad.was_just_pressed(hierro::GamepadButton::South),
    "Gamepad reports just-pressed buttons"
  );
  test::check(
    std::abs(gamepad.axis(hierro::GamepadAxis::LeftX, 0.f) - 0.5f) < 0.001f
      && gamepad.axis(hierro::GamepadAxis::LeftX, 0.12f) > 0.4f
      && gamepad.axis(hierro::GamepadAxis::LeftX, 0.6f) == 0.f,
    "Gamepad axes apply the requested deadzone"
  );

  hierro::App app;
  app.add_plugin<hierro::InputPlugin>();
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto& events = app.world().resource<hierro::Events<hierro::FileDropEvent>>();
  events.send(hierro::FileDropEvent { { "a.gltf", "b.wav" } });
  test::check(
    events.current().size() == 1 && events.current().front().paths.size() == 2,
    "FileDropEvent is registered and dispatched through Events"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    events.current().empty() && events.previous().size() == 1
      && events.previous().front().paths.size() == 2,
    "InputPlugin advances FileDropEvent out of current on the frame it is read"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(events.empty(), "InputPlugin clears FileDropEvent after the following frame");
  return hierro::Ok();
}

hierro::Status run_headless_surface_provider() {
  hierro::HeadlessSurfaceProvider provider(hierro::Extent2D { 640, 480 }, 0.f);
  test::check(
    provider.is_headless() && provider.backend_name() == "headless" && !provider.is_minimized(),
    "HeadlessSurfaceProvider reports headless backend state"
  );
  test::check(
    provider.extent().width == 640 && provider.extent().height == 480,
    "HeadlessSurfaceProvider keeps the configured extent"
  );
  test::check(
    std::abs(provider.content_scale() - 0.0001f) < 1e-6f,
    "HeadlessSurfaceProvider clamps content scale to a positive minimum"
  );
  test::check(
    !provider.consume_resized(),
    "HeadlessSurfaceProvider starts without a pending resize"
  );
  provider.set_content_scale(2.5f);
  test::check(
    std::abs(provider.content_scale() - 2.5f) < 1e-6f,
    "HeadlessSurfaceProvider stores a positive content scale"
  );
  provider.set_content_scale(-4.f);
  test::check(
    std::abs(provider.content_scale() - 0.0001f) < 1e-6f,
    "HeadlessSurfaceProvider clamps negative content scale updates"
  );
  provider.set_extent(hierro::Extent2D { 640, 480 });
  test::check(
    !provider.consume_resized(),
    "HeadlessSurfaceProvider ignores unchanged set_extent calls for resize tracking"
  );
  provider.set_extent(hierro::Extent2D { 800, 600 });
  test::check(
    provider.extent().width == 800 && provider.extent().height == 600 && provider.consume_resized()
      && !provider.consume_resized(),
    "HeadlessSurfaceProvider marks and consumes extent changes once"
  );
  const auto extensions = provider.vulkan_instance_extensions();
  test::check(
    extensions.has_value() && extensions->empty(),
    "HeadlessSurfaceProvider requests no Vulkan instance extensions"
  );
  const auto surface = provider.create_vulkan_surface(nullptr, nullptr);
  test::check(
    !surface && surface.error().code == hierro::Code::Unsupported
      && surface.error().message == "headless surface provider has no native Vulkan surface",
    "HeadlessSurfaceProvider rejects native Vulkan surface creation"
  );
  return hierro::Ok();
}


#ifdef HIERRO_AUDIO
hierro::Status run_audio_plugin() {
  hierro::App app;
  app.world().insert_resource<hierro::DebugPanelRegistry>();
  app.add_plugin<hierro::AudioPlugin>();
  HIERRO_RETURN_IF_ERROR(app.finish());
  HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Startup, app.world()));
  auto& settings = app.world().resource<hierro::AudioSettings>();
  auto& engine = app.world().resource<hierro::AudioEngine>();
  test::check(
    app.world().has_resource<hierro::AudioEngine>(),
    "AudioPlugin installs an audio engine without requiring a window"
  );
  test::check(
    engine.music_cursor_seconds() == 0.0 && !engine.music_playing() && !engine.music_paused(),
    "AudioEngine music timing queries are safe before a track is loaded"
  );
  engine.set_music_pitch(100.f);
  test::check(
    std::abs(engine.music_pitch() - 4.f) < 0.001f,
    "AudioEngine clamps music pitch to the supported range"
  );
  engine.set_music_pitch(0.f);
  test::check(
    std::abs(engine.music_pitch() - 0.1f) < 0.001f,
    "AudioEngine applies the lower music pitch bound"
  );
  engine.set_music_paused(true);
  test::check(engine.music_paused(), "AudioEngine records a paused music request");
  engine.set_music_paused(false);
  test::check(!engine.music_paused(), "AudioEngine clears the paused music state");
  engine.stop_music();
  test::check(
    engine.music_cursor_seconds() == 0.0,
    "AudioEngine music cursor stays zero after a no-op stop"
  );
  const auto empty_music = engine.play_music("");
  test::check(
    !empty_music && empty_music.error().code == hierro::Code::InvalidArgument,
    "AudioEngine::play_music rejects an empty path without touching music state"
  );
  engine.set_master_volume(0.35f);
  engine.set_muted(true);
  settings.master_volume = 0.35f;
  settings.muted = true;
  test::check(
    std::abs(engine.master_volume() - 0.35f) < 0.001f && engine.muted(),
    "AudioEngine stores volume and mute state"
  );
  engine.set_bus_volume(hierro::AudioBus::Music, 0.45f);
  engine.set_bus_volume(hierro::AudioBus::Sfx, 0.6f);
  engine.set_bus_volume(hierro::AudioBus::Ui, 0.25f);
  settings.bus_volumes[static_cast<size_t>(hierro::AudioBus::Music)] = 0.45f;
  settings.bus_volumes[static_cast<size_t>(hierro::AudioBus::Sfx)] = 0.6f;
  settings.bus_volumes[static_cast<size_t>(hierro::AudioBus::Ui)] = 0.25f;
  test::check(
    std::abs(engine.bus_volume(hierro::AudioBus::Music) - 0.45f) < 0.001f
      && std::abs(engine.bus_volume(hierro::AudioBus::Sfx) - 0.6f) < 0.001f
      && std::abs(engine.bus_volume(hierro::AudioBus::Ui) - 0.25f) < 0.001f,
    "AudioEngine stores independent Music/Sfx/Ui bus volumes"
  );
  engine.set_listener({ 1.f, 2.f, 3.f }, { 0.f, 0.f, -1.f }, { 0.f, 1.f, 0.f });
  const auto no_device_play = engine.play_one_shot("hierro_missing_audio.wav");
  test::check(
    engine.device_ready() || no_device_play.has_value(),
    "Audio headless playback degrades to a no-op"
  );
  std::vector<float> sine(4800);
  for (size_t i = 0; i < sine.size(); ++i) {
    sine[i] = 0.02f * std::sin(6.28318530718f * 440.f * float(i) / 48000.f);
  }
  const auto pcm_result = engine.play_pcm(std::span<const float>(sine), 48000, 1, 0.01f);
  test::check(pcm_result.has_value(), "AudioEngine plays a 440 Hz in-memory PCM tone");
  const auto empty_pcm = engine.play_pcm(std::span<const float> {});
  const auto bad_rate = engine.play_pcm(std::span<const float>(sine), 0, 1);
  const auto bad_channels = engine.play_pcm(std::span<const float>(sine), 48000, 0);
  test::check(
    !empty_pcm && empty_pcm.error().code == hierro::Code::InvalidArgument && !bad_rate
      && bad_rate.error().code == hierro::Code::InvalidArgument && !bad_channels
      && bad_channels.error().code == hierro::Code::InvalidArgument,
    "AudioEngine::play_pcm rejects empty buffers and invalid formats"
  );
  const auto spatial_pcm = engine.play_spatial_pcm(
    std::span<const float>(sine),
    { 2.f, 1.f, -4.f },
    48000,
    1,
    0.01f,
    1.f,
    20.f,
    hierro::AudioBus::Sfx
  );
  test::check(spatial_pcm.has_value(), "AudioEngine::play_spatial_pcm safely plays or no-ops");
  const auto bad_spatial = engine.play_spatial_pcm(
    std::span<const float>(sine),
    { 0.f, 0.f, 0.f },
    48000,
    1,
    0.01f,
    20.f,
    1.f
  );
  const auto empty_spatial_path = engine.play_spatial("", { 0.f, 0.f, 0.f });
  test::check(
    !bad_spatial && bad_spatial.error().code == hierro::Code::InvalidArgument && !empty_spatial_path
      && empty_spatial_path.error().code == hierro::Code::InvalidArgument,
    "AudioEngine spatial APIs reject invalid distances and paths"
  );
  engine.set_bus_volume(hierro::AudioBus::Master, 0.8f);
  test::check(
    std::abs(engine.bus_volume(hierro::AudioBus::Master) - 0.8f) < 0.001f,
    "AudioEngine supports a master bus volume"
  );
  #if HIERRO_ENABLE_DEBUG_TOOLS
  auto* registry = app.world().try_resource<hierro::DebugPanelRegistry>();
  bool has_audio_panel = false;
  if (registry) {
    has_audio_panel = std::any_of(
      registry->panels().begin(),
      registry->panels().end(),
      [](const hierro::DebugPanelEntry& entry) { return entry.title == "Audio"; }
    );
  }
  test::check(has_audio_panel, "AudioPlugin registers its debug panel when an overlay is present");
  #endif
  return hierro::Ok();
}
#endif

hierro::Status run_config_file() {
  const auto empty = hierro::ConfigFile::parse("");
  test::check(empty.has_value(), "ConfigFile parses an empty TOML document");
  const auto parsed = hierro::ConfigFile::parse(R"toml(
# a comment
title = "hello \"world\" \\ path"

[audio]
master = 0.75
muted = false

[graphics]
width = 1920
)toml");
  test::check(parsed.has_value(), "ConfigFile parses a standard TOML document");
  if (!parsed) {
    return hierro::Ok();
  }
  test::check(
    parsed->get_string("", "title") == "hello \"world\" \\ path",
    "ConfigFile decodes quoted and escaped strings"
  );
  test::check(
    std::abs(parsed->get_float("audio", "master") - 0.75f) < 0.0001f,
    "ConfigFile reads floating-point values"
  );
  test::check(
    !parsed->get_bool("audio", "muted") && parsed->get_int("graphics", "width") == 1920,
    "ConfigFile reads booleans and integers"
  );
  test::check(
    parsed->get_int("audio", "master", 17) == 17,
    "ConfigFile returns a fallback for a mismatched type"
  );

  hierro::ConfigFile edited = *parsed;
  edited.set_bool("audio", "muted", true);
  edited.set_int("graphics", "height", 1080);
  edited.set_float("graphics", "scale", 1.5f);
  edited.set_string("graphics", "name", "main \"view\" \\ path");
  test::check(
    edited.contains("graphics", "height") && edited.contains("graphics", "scale"),
    "ConfigFile supports typed mutation"
  );
  const auto round_trip = hierro::ConfigFile::parse(edited.serialize());
  test::check(round_trip.has_value(), "ConfigFile serializes to parseable TOML");
  if (round_trip) {
    test::check(
      round_trip->get_bool("audio", "muted") && round_trip->get_int("graphics", "height") == 1080
        && std::abs(round_trip->get_float("graphics", "scale") - 1.5f) < 0.0001f
        && round_trip->get_string("graphics", "name") == "main \"view\" \\ path",
      "ConfigFile TOML round-trip preserves all scalar types and escapes"
    );
  }
  edited.erase("graphics", "name");
  test::check(!edited.contains("graphics", "name"), "ConfigFile erases keys");

  const auto unique = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  const auto path = std::filesystem::temp_directory_path() / ("hierro_config_" + unique + ".toml");
  HIERRO_RETURN_IF_ERROR(edited.save(path));
  const auto loaded = hierro::ConfigFile::load(path);
  std::error_code remove_error;
  std::filesystem::remove(path, remove_error);
  test::check(
    loaded.has_value() && loaded->get_bool("audio", "muted")
      && loaded->get_int("graphics", "height") == 1080,
    "ConfigFile save/load preserves the edited document"
  );
  const auto invalid = hierro::ConfigFile::parse("[broken");
  test::check(
    !invalid && invalid.error().code == hierro::Code::InvalidArgument,
    "ConfigFile reports invalid TOML as InvalidArgument"
  );
  return hierro::Ok();
}

hierro::Status run_rng_and_noise() {
  hierro::Rng first(0x123456789abcdef0ull);
  hierro::Rng second(0x123456789abcdef0ull);
  bool deterministic = true;
  for (uint32_t i = 0; i < 32; ++i) {
    deterministic = deterministic && first.next_u32() == second.next_u32();
  }
  test::check(deterministic, "Rng is deterministic for a fixed seed");
  for (uint32_t i = 0; i < 32; ++i) {
    const float value = first.next_float();
    const int32_t integer = first.range_int(-7, 11);
    deterministic = deterministic && value >= 0.f && value < 1.f && integer >= -7 && integer <= 11;
  }
  test::check(deterministic, "Rng float and integer ranges stay in bounds");
  test::check(first.chance(0.f) == false && first.chance(1.f), "Rng chance honors its bounds");

  const glm::vec2 p2 { 1.25f, -3.5f };
  const glm::vec3 p3 { 1.25f, -3.5f, 7.75f };
  const float a = hierro::noise::perlin2d(p2, 9);
  const float b = hierro::noise::perlin2d(p2, 9);
  test::check(a == b && std::isfinite(a), "perlin2d is deterministic and finite");
  bool finite = true;
  for (int i = 0; i < 16; ++i) {
    const glm::vec2 point = p2 + glm::vec2(float(i) * 0.37f, float(i) * -0.11f);
    const glm::vec3 point3 = p3 + glm::vec3(float(i) * 0.17f, float(i) * 0.23f, float(i) * -0.41f);
    finite = finite && std::isfinite(hierro::noise::value2d(point, 3))
      && std::isfinite(hierro::noise::perlin2d(point, 4))
      && std::isfinite(hierro::noise::fbm2d(point, 5, 2.f, 0.5f, 6))
      && std::isfinite(hierro::noise::value3d(point3, 7))
      && std::isfinite(hierro::noise::fbm3d(point3, 5, 2.f, 0.5f, 8));
  }
  test::check(finite, "procedural value/perlin/FBM noise is deterministic and finite");
  return hierro::Ok();
}

hierro::Status run_debug_panels() {
  hierro::World world;
  hierro::DebugPanelRegistry registry;
  bool first = false;
  registry.add_panel("zeta", 20, false, [&first](hierro::World&, hierro::DebugUi& ui) {
    first = true;
    ui.text("zeta");
  });
  registry.add_panel("alpha", 10, true, [](hierro::World&, hierro::DebugUi& ui) {
    ui.text("alpha");
  });
  registry.add_panel("alpha", 5, true, [](hierro::World&, hierro::DebugUi& ui) {
    ui.text("alpha replaced");
  });
  const auto panels = registry.panels();
  test::check(
    panels.size() == 2 && panels[0].title == "alpha" && panels[0].order == 5
      && panels[1].title == "zeta",
    "DebugPanelRegistry sorts panels and replaces duplicate titles"
  );
  MockDebugUi ui;
  panels[0].draw(world, ui);
  test::check(ui.texts == 1, "DebugPanelRegistry invokes the DebugUi mock");
  return hierro::Ok();
}

hierro::Status run_format() {
  test::check(
    hierro::format("{:3.0f}", 7.6f) == "  8"
      && hierro::format("{:.2f}", 3.14159) == "3.14"
      && hierro::format("{:6.2f}", 3.14159) == "  3.14"
      && hierro::format("{:.1f}", 3.14159) == "3.1"
      && hierro::format("{:.3e}", 1000.0) == "1.000e+03",
    "format supports floating width, alignment zero-padding and precision"
  );
  test::check(
    hierro::format("{:04d}", 7) == "0007" && hierro::format("{:x}", 255) == "ff"
      && hierro::format("{:08X}", 0xAB) == "000000AB"
      && hierro::format("{:6d}", 42) == "    42",
    "format supports integer zero-padding, width and hexadecimal radix"
  );
  test::check(
    hierro::format("{:>6}", "hi") == "    hi"
      && hierro::format("{:<6}", std::string_view("hi")) == "hi    "
      && hierro::format("{:>5}", true) == " true"
      && hierro::format("{:<5}", false) == "false",
    "format supports string, string_view and bool minimum widths"
  );
  test::check(
    hierro::format("{{x}} {} {:.1f}", 3, 2.34) == "{x} 3 2.3"
      && hierro::format("{:bogus}", 42) == "42"
      && hierro::format("{:.}", 1.5) == "1.5"
      && hierro::format("{}", 1, 2) == "1",
    "format preserves brace escapes and degrades invalid specs without throwing"
  );
  std::string output = "pre:";
  hierro::format_to(output, "{:04d}", 5);
  test::check(output == "pre:0005", "format_to appends formatted values to an output string");
  return hierro::Ok();
}

hierro::Status run_logging() {
  using hierro::LogLevel;
#ifdef _WIN32
  _putenv_s("HIERRO_LOG", "");
#else
  unsetenv("HIERRO_LOG");
#endif

  hierro::log::clear_history();
  hierro::LogConfig config;
  config.default_level = LogLevel::Warn;
  config.filter = "warn,render=debug";
  config.history_capacity = 4;
  hierro::log::configure(config);

  test::check(
    !hierro::log::should_log(LogLevel::Info, "scene")
      && hierro::log::should_log(LogLevel::Debug, "render")
      && !hierro::log::should_log(LogLevel::Trace, "render"),
    "log filter honors module overrides"
  );

  hierro::log::info("scene", "hidden {}", 1);
  hierro::log::debug("scene", "hidden debug");
  hierro::log::debug("render", "visible {} 0x{:x}", 2, 255);
  auto entries = hierro::log::recent_entries();
  test::check(
    entries.size() == 1 && entries[0].tag == "render" && entries[0].level == LogLevel::Debug
      && entries[0].message == "visible 2 0xff",
    "log filter drops module entries before they reach the ring buffer"
  );

  config.filter = "warn";
  config.history_capacity = 3;
  hierro::log::configure(config);
  for (int i = 0; i < 5; ++i) {
    hierro::log::warn("test", "entry {}", i);
  }
  entries = hierro::log::recent_entries();
  test::check(
    entries.size() == 3 && entries.front().message == "entry 2"
      && entries.back().message == "entry 4",
    "log ring buffer keeps only the configured number of recent entries"
  );

  hierro::log::clear_history();
  test::check(hierro::log::recent_entries().empty(), "log clear_history empties the ring buffer");

  config.filter = "info";
  config.history_capacity = 64;
  hierro::log::configure(config);
  std::vector<std::thread> writers;
  for (int thread_index = 0; thread_index < 4; ++thread_index) {
    writers.emplace_back([thread_index] {
      for (int i = 0; i < 16; ++i) {
        hierro::log::info("concurrent", "t={} i={}", thread_index, i);
      }
    });
  }
  for (auto& writer : writers) {
    writer.join();
  }
  entries = hierro::log::recent_entries();
  bool concurrent_ok = entries.size() == 64;
  for (const auto& entry : entries) {
    concurrent_ok = concurrent_ok && entry.tag == "concurrent" && entry.level == LogLevel::Info
      && !entry.message.empty();
  }
  test::check(concurrent_ok, "log ring buffer is safe under concurrent writers");
  hierro::log::clear_history();

  const auto unique = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  const auto log_path = std::filesystem::temp_directory_path() / ("hierro_log_" + unique + ".log");
  hierro::LogConfig file_config;
  file_config.filter = "info";
  file_config.file_path = log_path;
  file_config.max_file_size = 1024;
  file_config.max_files = 2;
  file_config.history_capacity = 8;
  hierro::log::configure(file_config);
  hierro::log::error("file", "file sink ready");
  hierro::log::configure(hierro::LogConfig {});

  std::ifstream log_stream(log_path);
  std::string log_contents;
  std::string line;
  while (std::getline(log_stream, line)) {
    log_contents += line;
    log_contents.push_back('\n');
  }
  log_stream.close();
  std::error_code remove_error;
  const bool removed = std::filesystem::remove(log_path, remove_error);
  test::check(
    log_contents.find("file sink ready") != std::string::npos && removed,
    "log file sink writes and closes before reconfiguration"
  );

  hierro::App app;
  app.world().insert_resource<hierro::DebugPanelRegistry>();
  hierro::LogConfig plugin_config;
  plugin_config.filter = "error,plugin=debug";
  plugin_config.history_capacity = 16;
  app.add_plugin<hierro::LogPlugin>(plugin_config);
  HIERRO_RETURN_IF_ERROR(app.finish());
  test::check(
    hierro::log::should_log(LogLevel::Debug, "plugin")
      && !hierro::log::should_log(LogLevel::Info, "scene"),
    "LogPlugin applies its configuration during build"
  );

  hierro::log::clear_history();
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto* registry = app.world().try_resource<hierro::DebugPanelRegistry>();
  const hierro::DebugPanelEntry* log_panel = nullptr;
  if (registry) {
    for (const auto& panel : registry->panels()) {
      if (panel.title == "Log") {
        log_panel = &panel;
      }
    }
  }
  test::check(
#if HIERRO_ENABLE_DEBUG_TOOLS
    log_panel != nullptr,
    "LogPlugin registers the native Log debug panel"
#else
    log_panel == nullptr,
    "LogPlugin omits the Log debug panel when debug tools are disabled"
#endif
  );
#if HIERRO_ENABLE_DEBUG_TOOLS
  if (log_panel) {
    MockDebugUi ui;
    log_panel->draw(app.world(), ui);
    test::check(ui.texts >= 1, "Log debug panel draws recent entries");
  }
#endif

  hierro::LogConfig reconfigured;
  reconfigured.filter = "debug,render=error";
  hierro::log::configure(reconfigured);
  test::check(
    hierro::log::should_log(LogLevel::Debug, "scene")
      && !hierro::log::should_log(LogLevel::Info, "render"),
    "log configuration can be applied repeatedly"
  );

#ifdef _WIN32
  _putenv_s("HIERRO_LOG", "error,scene=debug");
#else
  setenv("HIERRO_LOG", "error,scene=debug", 1);
#endif
  hierro::LogConfig environment_config;
  environment_config.filter = "off";
  hierro::log::configure(environment_config);
  test::check(
    hierro::log::should_log(LogLevel::Debug, "scene")
      && hierro::log::should_log(LogLevel::Info, "scene")
      && !hierro::log::should_log(LogLevel::Debug, "render"),
    "HIERRO_LOG overrides the configured filter"
  );
#ifdef _WIN32
  _putenv_s("HIERRO_LOG", "");
#else
  unsetenv("HIERRO_LOG");
#endif

  hierro::log::configure(hierro::LogConfig {});
  hierro::log::clear_history();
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

  HIERRO_RETURN_IF_ERROR(app.run());
  const auto& time = app.world().resource<hierro::Time>();
  test::check(time.frame_count == 5, "TimePlugin advances five frames");
  test::check(std::abs(time.elapsed_seconds - 0.08) < 0.0001, "fixed delta accumulates exactly");
  test::check(time.fixed_delta.has_value(), "Time records the fixed delta option");
  test::check(app.should_exit(), "AppExit event makes should_exit true");
  return hierro::Ok();
}

} // namespace

int suite_app_core() {
  HIERRO_EXIT_IF_ERROR(run_stage_order());
  HIERRO_EXIT_IF_ERROR(run_resources_and_events());
  HIERRO_EXIT_IF_ERROR(run_asset_server());
  HIERRO_EXIT_IF_ERROR(run_asset_server_overlays());
  HIERRO_EXIT_IF_ERROR(run_merge_json_and_layered_scene());
  HIERRO_EXIT_IF_ERROR(run_require_and_each());
  HIERRO_EXIT_IF_ERROR(run_event_cursors());
  HIERRO_EXIT_IF_ERROR(run_hierarchy_and_change_tracking());
  HIERRO_EXIT_IF_ERROR(run_change_cursor_independence());
  HIERRO_EXIT_IF_ERROR(run_deferred_events());
  HIERRO_EXIT_IF_ERROR(run_entity_observers());
  HIERRO_EXIT_IF_ERROR(run_type_registry_and_scene_io());
  HIERRO_EXIT_IF_ERROR(run_input_plugin());
  HIERRO_EXIT_IF_ERROR(run_entity_handle());
  HIERRO_EXIT_IF_ERROR(run_input_names_and_map());
  HIERRO_EXIT_IF_ERROR(run_color_and_chords());
  HIERRO_EXIT_IF_ERROR(run_clipboard_gamepad_and_file_drop());
  HIERRO_EXIT_IF_ERROR(run_headless_surface_provider());
  HIERRO_EXIT_IF_ERROR(run_config_file());
  HIERRO_EXIT_IF_ERROR(run_rng_and_noise());
#ifdef HIERRO_AUDIO
  HIERRO_EXIT_IF_ERROR(run_audio_plugin());
#endif
  HIERRO_EXIT_IF_ERROR(run_commands_entity_commands());
  HIERRO_EXIT_IF_ERROR(run_state_machine_semantics());
  HIERRO_EXIT_IF_ERROR(run_plugins_and_errors());
  HIERRO_EXIT_IF_ERROR(run_two_phase_plugin_lifecycle());
  HIERRO_EXIT_IF_ERROR(run_plugin_dependency_topology());
  HIERRO_EXIT_IF_ERROR(run_plugin_groups());
  HIERRO_EXIT_IF_ERROR(run_debug_panels());
  HIERRO_EXIT_IF_ERROR(run_format());
  HIERRO_EXIT_IF_ERROR(run_logging());
  HIERRO_EXIT_IF_ERROR(run_time_and_exit());
  return 0;
}

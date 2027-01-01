#pragma once

#include "hierro/core/asset/assets.hpp"
#include "hierro/core/ecs/events.hpp"
#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/core/base/task_pool.hpp"
#include "hierro/core/ecs/world.hpp"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <typeinfo>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hierro {

enum class LoadState : uint8_t {
  NotLoaded = 0,
  Loading = 1,
  Loaded = 2,
  Failed = 3,
};

struct AssetServerStats {
  uint32_t total = 0;
  uint32_t loading = 0;
  uint32_t loaded = 0;
  uint32_t failed = 0;
  std::string last_error;
};

class AssetServer {
public:
  using CpuResultData = std::shared_ptr<void>;
  using CpuLoadFn = std::function<StatusOr<CpuResultData>(const std::filesystem::path&)>;
  using CommitFn =
    std::function<Status(World&, CpuResultData, uint64_t handle_index, uint32_t handle_generation)>;
  using FailedFn = std::function<
    void(World&, uint64_t handle_index, uint32_t handle_generation, const std::string&)>;

  explicit AssetServer(TaskPool* pool = nullptr);
  ~AssetServer();

  AssetServer(const AssetServer&) = delete;
  AssetServer& operator=(const AssetServer&) = delete;

  void bind_task_pool(TaskPool* pool);

  template<typename T, typename CpuData, typename LoadFn, typename CommitFnType>
  void
  register_loader(std::vector<std::string> extensions, LoadFn&& cpu_load, CommitFnType&& commit);

  template<typename T, typename LoadFn>
  void register_loader(std::vector<std::string> extensions, LoadFn&& load_fn);

  template<typename T>
  Handle<T> load(World& world, const std::filesystem::path& path);

  template<typename T>
  LoadState load_state(Handle<T> handle) const;

  template<typename T>
  std::string last_error(Handle<T> handle) const;

  template<typename T>
  std::optional<std::string> path_of(Handle<T> handle) const;

  void set_hot_reload(bool enabled, float poll_interval_seconds = 0.5f);
  bool hot_reload_enabled() const;
  void poll(World& world);
  AssetServerStats stats() const;

  void add_root(std::filesystem::path root);
  void prepend_root(std::filesystem::path root);
  const std::vector<std::filesystem::path>& roots() const;
  std::filesystem::path resolve_path(const std::filesystem::path& requested) const;
  std::vector<std::filesystem::path>
  resolve_layered_paths(const std::filesystem::path& requested) const;

  struct Impl;

private:
  std::unique_ptr<Impl> impl_;
};

struct AssetServer::Impl {
  struct CpuResult {
    bool ok = false;
    CpuResultData data;
    std::string error;
  };

  struct Loader {
    CpuLoadFn cpu_load;
    CommitFn commit;
    FailedFn failed;
  };

  struct Record {
    size_t type = 0;
    uint64_t index = 0;
    uint32_t generation = 0;
    std::filesystem::path path;
    std::filesystem::path logical_path;
    std::string normalized;
    Loader loader;
    LoadState state = LoadState::NotLoaded;
    std::string error;
    std::filesystem::file_time_type mtime {};
    std::optional<AsyncTask<CpuResult>> task;
  };

  explicit Impl(TaskPool* pool);
  ~Impl() = default;

  static std::string normalize_extension(std::string extension);
  static std::string normalize_path(const std::filesystem::path& path);
  static std::string path_key(size_t type, const std::string& normalized);
  static std::string handle_key(size_t type, uint64_t index, uint32_t generation);

  void add_loader(size_t type, const std::vector<std::string>& extensions, Loader loader);
  Loader* find_loader(size_t type, const std::string& normalized);
  Record* find_path(size_t type, const std::string& normalized);
  Record* find_handle(size_t type, uint64_t index, uint32_t generation);
  const Record* find_handle(size_t type, uint64_t index, uint32_t generation) const;
  std::vector<std::filesystem::path> search_roots() const;
  std::filesystem::path resolve_path(const std::filesystem::path& requested) const;
  std::vector<std::filesystem::path>
  resolve_layered_paths(const std::filesystem::path& requested) const;
  bool start(
    size_t type,
    const std::filesystem::path& path,
    const std::filesystem::path& logical_path,
    const std::string& normalized,
    uint64_t index,
    uint32_t generation,
    Loader loader
  );
  void submit(Record& record);
  void poll(World& world);
  void set_hot_reload(bool enabled, float poll_interval_seconds);
  AssetServerStats stats() const;

  TaskPool* pool_ = nullptr;
  std::unordered_map<size_t, std::unordered_map<std::string, Loader>> loaders_;
  std::unordered_map<std::string, Record> records_;
  std::unordered_map<std::string, std::string> records_by_path_;
  std::vector<std::filesystem::path> roots_;
  bool hot_reload_ = false;
  float hot_reload_interval_ = 0.5f;
  std::chrono::steady_clock::time_point last_hot_reload_poll_ {};
};

inline AssetServer::AssetServer(TaskPool* pool) : impl_(std::make_unique<Impl>(pool)) {}

inline AssetServer::~AssetServer() = default;

inline void AssetServer::bind_task_pool(TaskPool* pool) {
  this->impl_->pool_ = pool;
}

template<typename T, typename CpuData, typename LoadFn, typename CommitFnType>
void AssetServer::register_loader(
  std::vector<std::string> extensions,
  LoadFn&& cpu_load,
  CommitFnType&& commit
) {
  Impl::Loader loader;
  loader.cpu_load = [load = std::forward<LoadFn>(cpu_load)](
                      const std::filesystem::path& path
                    ) mutable -> StatusOr<CpuResultData> {
    auto result = std::invoke(load, path);
    using Loaded = std::remove_cvref_t<decltype(result)>;
    if constexpr (std::is_same_v<Loaded, CpuData>) {
      auto data = std::make_shared<CpuData>(std::move(result));
      return std::static_pointer_cast<void>(std::move(data));
    } else {
      if (!result) {
        return std::unexpected(result.error());
      }
      auto data = std::make_shared<CpuData>(std::move(*result));
      return std::static_pointer_cast<void>(std::move(data));
    }
  };
  loader.failed = [](World& world, uint64_t index, uint32_t generation, const std::string& error) {
    if (auto* events = world.try_resource<Events<AssetEvent<T>>>()) {
      events->send(
        AssetEvent<T> {
          Handle<T> { static_cast<uint32_t>(index), generation },
          AssetEventKind::Failed,
          error,
        }
      );
    }
  };
  loader.commit =
    [commit = std::forward<CommitFnType>(
       commit
     )](World& world, CpuResultData data, uint64_t index, uint32_t generation) mutable -> Status {
    auto* assets = world.try_resource<Assets<T>>();
    if (!assets) {
      return FailedPrecondition("AssetServer: Assets<T> is not registered");
    }
    auto typed = std::static_pointer_cast<CpuData>(data);
    if (!typed) {
      return Internal("AssetServer: loader produced an invalid CPU payload");
    }
    const Handle<T> handle { static_cast<uint32_t>(index), generation };
    const auto finish = [&](T&& value) -> Status {
      const bool existed = assets->contains(handle);
      if (!assets->set(handle, std::move(value))) {
        return Internal("AssetServer: reserved asset handle became stale");
      }
      if (auto* events = world.try_resource<Events<AssetEvent<T>>>()) {
        events->send(
          AssetEvent<T> {
            handle,
            existed ? AssetEventKind::Modified : AssetEventKind::Added,
            {},
          }
        );
      }
      return hierro::Ok();
    };
    if constexpr (std::is_invocable_v<CommitFnType&, World&, CpuData&&, Handle<T>>) {
      auto value = std::invoke(commit, world, std::move(*typed), handle);
      if (!value) {
        return std::unexpected(value.error());
      }
      return finish(std::move(*value));
    } else {
      auto value = std::invoke(commit, world, std::move(*typed));
      if (!value) {
        return std::unexpected(value.error());
      }
      return finish(std::move(*value));
    }
  };
  this->impl_->add_loader(typeid(T).hash_code(), extensions, std::move(loader));
}

template<typename T, typename LoadFn>
void AssetServer::register_loader(std::vector<std::string> extensions, LoadFn&& load_fn) {
  this->register_loader<T, T>(
    std::move(extensions),
    std::forward<LoadFn>(load_fn),
    [](World&, T&& value) -> StatusOr<T> { return std::move(value); }
  );
}

template<typename T>
Handle<T> AssetServer::load(World& world, const std::filesystem::path& path) {
  if (path.empty()) {
    return {};
  }
  const auto resolved = this->resolve_path(path);
  if (resolved.empty()) {
    return {};
  }
  const auto normalized = Impl::normalize_path(resolved);
  if (auto* existing = this->impl_->find_path(typeid(T).hash_code(), normalized)) {
    return Handle<T> {
      static_cast<uint32_t>(existing->index),
      existing->generation,
    };
  }
  auto* loader = this->impl_->find_loader(typeid(T).hash_code(), normalized);
  if (!loader) {
    return {};
  }

  auto& assets = world.ensure_resource<Assets<T>>();
  world.ensure_resource<Events<AssetEvent<T>>>();
  const auto handle = assets.reserve();
  const auto logical_path = path.lexically_normal().generic_string();
  if (!this->impl_->start(
        typeid(T).hash_code(),
        resolved,
        std::filesystem::path(logical_path),
        normalized,
        handle.index,
        handle.generation,
        *loader
      )) {
    return {};
  }
  return handle;
}

template<typename T>
LoadState AssetServer::load_state(Handle<T> handle) const {
  const auto* record =
    this->impl_->find_handle(typeid(T).hash_code(), handle.index, handle.generation);
  return record ? record->state : LoadState::NotLoaded;
}

template<typename T>
std::string AssetServer::last_error(Handle<T> handle) const {
  const auto* record =
    this->impl_->find_handle(typeid(T).hash_code(), handle.index, handle.generation);
  return record ? record->error : std::string {};
}

template<typename T>
std::optional<std::string> AssetServer::path_of(Handle<T> handle) const {
  const auto* record =
    this->impl_->find_handle(typeid(T).hash_code(), handle.index, handle.generation);
  if (!record) {
    return std::nullopt;
  }
  if (!record->logical_path.empty()) {
    return record->logical_path.generic_string();
  }
  if (!record->path.empty()) {
    return record->path.generic_string();
  }
  return std::nullopt;
}

struct AssetConfig {
  std::vector<std::filesystem::path> roots {};
  bool hot_reload = true;
  float hot_reload_interval = 0.25f;
};

class AssetPlugin final: public Plugin {
public:
  explicit AssetPlugin(AssetConfig config = {});

  std::string_view name() const override;
  hierro::Status build(App& app) override;

private:
  AssetConfig config_;
};

} // namespace hierro

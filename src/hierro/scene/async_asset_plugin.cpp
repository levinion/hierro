#include "hierro/scene/async_asset_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/events.hpp"
#include "hierro/core/task_pool.hpp"
#include "hierro/scene/gltf_loader.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/render/render_plugin.hpp"
#include <chrono>
#include <optional>
#include <utility>
#include <vector>

namespace hierro {
namespace {
  struct Request {
    std::filesystem::path path;
    std::string prefix;
  };
} // namespace

struct AsyncAssetLoader::Impl {
  TaskPool* task_pool = nullptr;
  std::optional<AsyncTask<StatusOr<ParsedGltf>>> task;
  Request active;
  std::vector<Request> queued;
  AssetLoadState state = AssetLoadState::Idle;
  std::filesystem::path active_path;
  std::string last_error;
  float last_load_ms = 0.f;
  std::chrono::steady_clock::time_point started {};

  void start_next() {
    if (!this->task_pool || this->queued.empty()) {
      return;
    }
    this->active = std::move(this->queued.front());
    this->queued.erase(this->queued.begin());
    this->active_path = this->active.path;
    this->state = AssetLoadState::Loading;
    this->started = std::chrono::steady_clock::now();
    const auto path = this->active.path;
    this->task.emplace(this->task_pool->spawn_async([path]() { return parse_gltf_cpu(path); }));
  }

  void finish_task(StatusOr<ParsedGltf> parsed, World& world) {
    const auto now = std::chrono::steady_clock::now();
    this->last_load_ms = std::chrono::duration<float>(now - this->started).count() * 1000.f;
    if (!parsed) {
      this->state = AssetLoadState::Failed;
      this->last_error = parsed.error().message;
    } else {
      auto loaded = commit_gltf(world, std::move(*parsed), this->active.prefix);
      if (!loaded) {
        this->state = AssetLoadState::Failed;
        this->last_error = loaded.error().message;
      } else {
        this->state = AssetLoadState::Ready;
        this->last_error.clear();
        if (auto* events = world.try_resource<Events<GltfLoadedEvent>>()) {
          events->send(
            GltfLoadedEvent {
              this->active.path,
              static_cast<uint32_t>(loaded->entities.size()),
              static_cast<uint32_t>(loaded->meshes.size()),
              static_cast<uint32_t>(loaded->textures.size()),
              this->last_load_ms,
            }
          );
        }
      }
    }
    if (!this->queued.empty()) {
      this->start_next();
    }
  }
};

AsyncAssetLoader::AsyncAssetLoader() : impl_(std::make_unique<Impl>()) {}

AsyncAssetLoader::~AsyncAssetLoader() = default;

AsyncAssetLoader::AsyncAssetLoader(AsyncAssetLoader&&) noexcept = default;

AsyncAssetLoader& AsyncAssetLoader::operator=(AsyncAssetLoader&&) noexcept = default;

void AsyncAssetLoader::bind_task_pool(TaskPool* pool) {
  this->impl_->task_pool = pool;
}

hierro::Status
AsyncAssetLoader::request_gltf(const std::filesystem::path& path, std::string name_prefix) {
  if (!this->impl_->task_pool) {
    this->impl_->task_pool = &default_task_pool();
  }
  if (path.empty()) {
    return hierro::InvalidArgument("AsyncAssetLoader request path is empty");
  }
  this->impl_->queued.push_back(Request { path, std::move(name_prefix) });
  if (!this->impl_->task) {
    this->impl_->start_next();
  }
  return hierro::Ok();
}

void AsyncAssetLoader::poll(World& world) {
  if (!this->impl_->task) {
    if (!this->impl_->queued.empty()) {
      this->impl_->start_next();
    }
    return;
  }
  auto result = this->impl_->task->try_take();
  if (!result) {
    return;
  }
  this->impl_->task.reset();
  this->impl_->finish_task(std::move(*result), world);
}

AssetLoadState AsyncAssetLoader::state() const {
  return this->impl_->state;
}

const std::filesystem::path& AsyncAssetLoader::active_path() const {
  return this->impl_->active_path;
}

const std::string& AsyncAssetLoader::last_error() const {
  return this->impl_->last_error;
}

float AsyncAssetLoader::last_load_ms() const {
  return this->impl_->last_load_ms;
}

uint32_t AsyncAssetLoader::pending_count() const {
  return static_cast<uint32_t>(this->impl_->queued.size()) + (this->impl_->task ? 1u : 0u);
}

std::string_view AsyncAssetPlugin::name() const {
  return "async_assets";
}

std::vector<PluginId> AsyncAssetPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

hierro::Status AsyncAssetPlugin::build(App& app) {
  auto& loader = app.world().ensure_resource<AsyncAssetLoader>();
  loader.bind_task_pool(&app.task_pool());
  app.add_event<GltfLoadedEvent>();
  app.add_system(Stage::PreUpdate, [](World& world) -> hierro::Status {
    if (auto* loader = world.try_resource<AsyncAssetLoader>()) {
      loader->poll(world);
    }
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro

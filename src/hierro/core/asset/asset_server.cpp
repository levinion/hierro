#include "hierro/core/asset/asset_server.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/asset/config.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <system_error>
#include <unordered_set>

namespace hierro {
namespace {
  std::string lower_extension(std::string extension) {
    if (!extension.empty() && extension.front() == '.') {
      extension.erase(extension.begin());
    }
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    return extension;
  }

  std::filesystem::path normalize_resolved_path(const std::filesystem::path& path) {
    std::error_code error;
    auto canonical = std::filesystem::weakly_canonical(path, error);
    if (!error) {
      return canonical;
    }
    return path.lexically_normal();
  }

  bool is_regular_file_path(const std::filesystem::path& path) {
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) && !error;
  }
} // namespace

AssetServer::Impl::Impl(TaskPool* pool) : pool_(pool ? pool : &default_task_pool()) {}

std::string AssetServer::Impl::normalize_extension(std::string extension) {
  return lower_extension(std::move(extension));
}

std::string AssetServer::Impl::normalize_path(const std::filesystem::path& path) {
  std::error_code error;
  auto absolute = std::filesystem::absolute(path, error);
  const auto effective = error ? path : absolute;
  auto canonical = std::filesystem::weakly_canonical(effective, error);
  if (!error) {
    return canonical.generic_string();
  }
  return effective.lexically_normal().generic_string();
}

std::string AssetServer::Impl::path_key(size_t type, const std::string& normalized) {
  return std::to_string(type) + "|" + normalized;
}

std::string AssetServer::Impl::handle_key(size_t type, uint64_t index, uint32_t generation) {
  return std::to_string(type) + "|" + std::to_string(index) + "|" + std::to_string(generation);
}

void AssetServer::Impl::add_loader(
  size_t type,
  const std::vector<std::string>& extensions,
  Loader loader
) {
  auto& by_extension = this->loaders_[type];
  for (const auto& extension : extensions) {
    by_extension.insert_or_assign(normalize_extension(extension), loader);
  }
}

AssetServer::Impl::Loader*
AssetServer::Impl::find_loader(size_t type, const std::string& normalized) {
  const auto type_it = this->loaders_.find(type);
  if (type_it == this->loaders_.end()) {
    return nullptr;
  }
  const auto extension =
    normalize_extension(std::filesystem::path(normalized).extension().string());
  const auto extension_it = type_it->second.find(extension);
  return extension_it == type_it->second.end() ? nullptr : &extension_it->second;
}

AssetServer::Impl::Record*
AssetServer::Impl::find_path(size_t type, const std::string& normalized) {
  const auto found = this->records_by_path_.find(path_key(type, normalized));
  if (found == this->records_by_path_.end()) {
    return nullptr;
  }
  const auto record = this->records_.find(found->second);
  return record == this->records_.end() ? nullptr : &record->second;
}

AssetServer::Impl::Record*
AssetServer::Impl::find_handle(size_t type, uint64_t index, uint32_t generation) {
  const auto found = this->records_.find(handle_key(type, index, generation));
  return found == this->records_.end() ? nullptr : &found->second;
}

const AssetServer::Impl::Record*
AssetServer::Impl::find_handle(size_t type, uint64_t index, uint32_t generation) const {
  const auto found = this->records_.find(handle_key(type, index, generation));
  return found == this->records_.end() ? nullptr : &found->second;
}

bool AssetServer::Impl::start(
  size_t type,
  const std::filesystem::path& path,
  const std::filesystem::path& logical_path,
  const std::string& normalized,
  uint64_t index,
  uint32_t generation,
  Loader loader
) {
  const auto key = handle_key(type, index, generation);
  if (this->records_.contains(key)) {
    return false;
  }
  Record record;
  record.type = type;
  record.index = index;
  record.generation = generation;
  record.path = path;
  record.logical_path = logical_path;
  record.normalized = normalized;
  record.loader = std::move(loader);
  record.state = LoadState::Loading;
  auto [it, inserted] = this->records_.emplace(key, std::move(record));
  if (!inserted) {
    return false;
  }
  this->records_by_path_[path_key(type, normalized)] = key;
  this->submit(it->second);
  return true;
}

void AssetServer::Impl::submit(Record& record) {
  if (!this->pool_ || record.task) {
    return;
  }
  record.state = LoadState::Loading;
  record.error.clear();
  const auto path = record.path;
  auto load = record.loader.cpu_load;
  record.task.emplace(
    this->pool_->spawn_async([path, load = std::move(load)]() mutable -> CpuResult {
      auto result = load(path);
      CpuResult output;
      if (!result) {
        output.error = result.error().message;
        return output;
      }
      output.ok = true;
      output.data = std::move(*result);
      return output;
    })
  );
}

void AssetServer::Impl::poll(World& world) {
  for (auto& [key, record] : this->records_) {
    if (!record.task) {
      continue;
    }
    auto result = record.task->try_take();
    if (!result) {
      continue;
    }
    record.task.reset();
    if (!result->ok) {
      record.state = LoadState::Failed;
      record.error = result->error.empty() ? "asset load failed" : result->error;
      if (record.loader.failed) {
        record.loader.failed(world, record.index, record.generation, record.error);
      }
      continue;
    }
    auto status =
      record.loader.commit(world, std::move(result->data), record.index, record.generation);
    if (!status) {
      record.state = LoadState::Failed;
      record.error = status.error().message;
      if (record.loader.failed) {
        record.loader.failed(world, record.index, record.generation, record.error);
      }
      continue;
    }
    record.state = LoadState::Loaded;
    record.error.clear();
    std::error_code error;
    record.mtime = std::filesystem::last_write_time(record.path, error);
  }

#if HIERRO_ENABLE_HOT_RELOAD
  if (!this->hot_reload_) {
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  const float interval = std::max(this->hot_reload_interval_, 0.f);
  if (
    now - this->last_hot_reload_poll_
    < std::chrono::duration_cast<std::chrono::steady_clock::duration>(
      std::chrono::duration<float>(interval)
    )
  ) {
    return;
  }
  this->last_hot_reload_poll_ = now;

  for (auto& [key, record] : this->records_) {
    if (record.state != LoadState::Loaded || record.task) {
      continue;
    }
    std::filesystem::path current_path = record.path;
    if (!record.logical_path.empty()) {
      current_path = this->resolve_path(record.logical_path);
    }
    std::error_code error;
    if (is_regular_file_path(current_path) && current_path != record.path) {
      const auto old_path_key = path_key(record.type, record.normalized);
      if (const auto found = this->records_by_path_.find(old_path_key);
          found != this->records_by_path_.end() && found->second == key) {
        this->records_by_path_.erase(found);
      }
      record.path = current_path;
      record.normalized = normalize_path(record.path);
      this->records_by_path_[path_key(record.type, record.normalized)] = key;
      const auto mtime = std::filesystem::last_write_time(record.path, error);
      record.mtime = error ? std::filesystem::file_time_type {} : mtime;
      this->submit(record);
      continue;
    }
    const auto mtime = std::filesystem::last_write_time(record.path, error);
    if (!error && mtime != record.mtime) {
      this->submit(record);
    }
  }
#endif
}

AssetServerStats AssetServer::Impl::stats() const {
  AssetServerStats result;
  result.total = static_cast<uint32_t>(this->records_.size());
  for (const auto& [key, record] : this->records_) {
    switch (record.state) {
      case LoadState::Loading:
        ++result.loading;
        break;
      case LoadState::Loaded:
        ++result.loaded;
        break;
      case LoadState::Failed:
        ++result.failed;
        if (result.last_error.empty()) {
          result.last_error = record.error;
        }
        break;
      case LoadState::NotLoaded:
        break;
    }
  }
  return result;
}

bool AssetServer::hot_reload_enabled() const {
#if HIERRO_ENABLE_HOT_RELOAD
  return this->impl_->hot_reload_;
#else
  return false;
#endif
}

void AssetServer::poll(World& world) {
  this->impl_->poll(world);
}

AssetServerStats AssetServer::stats() const {
  return this->impl_->stats();
}

void AssetServer::add_root(std::filesystem::path root) {
  if (root.empty()) {
    return;
  }
  const auto normalized = root.lexically_normal();
  const auto found = std::find_if(
    this->impl_->roots_.begin(),
    this->impl_->roots_.end(),
    [&](const std::filesystem::path& existing) {
      return existing.lexically_normal() == normalized;
    }
  );
  if (found == this->impl_->roots_.end()) {
    this->impl_->roots_.push_back(std::move(root));
  }
}

void AssetServer::prepend_root(std::filesystem::path root) {
  if (root.empty()) {
    return;
  }
  const auto normalized = root.lexically_normal();
  auto& roots = this->impl_->roots_;
  std::erase_if(roots, [&](const std::filesystem::path& existing) {
    return existing.lexically_normal() == normalized;
  });
  roots.insert(roots.begin(), std::move(root));
}

const std::vector<std::filesystem::path>& AssetServer::roots() const {
  return this->impl_->roots_;
}

std::vector<std::filesystem::path>
AssetServer::Impl::search_roots() const {
  std::vector<std::filesystem::path> roots;
  if (const char* environment = std::getenv("HIERRO_ASSET_ROOT");
      environment && environment[0] != '\0') {
    roots.emplace_back(environment);
  }
  roots.insert(roots.end(), this->roots_.begin(), this->roots_.end());
  std::error_code error;
  const auto cwd = std::filesystem::current_path(error);
  if (!error) {
    roots.push_back(cwd);
    roots.push_back(cwd / "assets");
    roots.push_back(cwd.parent_path());
    roots.push_back(cwd.parent_path() / "assets");
  }
  return roots;
}

std::filesystem::path
AssetServer::Impl::resolve_path(const std::filesystem::path& requested) const {
  if (requested.empty()) {
    return {};
  }
  if (requested.is_absolute() && is_regular_file_path(requested)) {
    return normalize_resolved_path(requested);
  }
  for (const auto& root : this->search_roots()) {
    if (root.empty()) {
      continue;
    }
    const auto candidate = root / requested;
    if (is_regular_file_path(candidate)) {
      return normalize_resolved_path(candidate);
    }
  }
  return requested;
}

std::vector<std::filesystem::path>
AssetServer::Impl::resolve_layered_paths(const std::filesystem::path& requested) const {
  std::vector<std::filesystem::path> result;
  if (requested.empty()) {
    return result;
  }
  if (requested.is_absolute() && is_regular_file_path(requested)) {
    result.push_back(normalize_resolved_path(requested));
    return result;
  }
  const auto high_to_low = this->search_roots();
  std::unordered_set<std::string> seen;
  for (auto root = high_to_low.rbegin(); root != high_to_low.rend(); ++root) {
    if (root->empty()) {
      continue;
    }
    const auto candidate = *root / requested;
    if (!is_regular_file_path(candidate)) {
      continue;
    }
    auto normalized = normalize_resolved_path(candidate);
    if (seen.insert(normalized.generic_string()).second) {
      result.push_back(std::move(normalized));
    }
  }
  return result;
}

std::filesystem::path AssetServer::resolve_path(const std::filesystem::path& requested) const {
  return this->impl_->resolve_path(requested);
}

std::vector<std::filesystem::path>
AssetServer::resolve_layered_paths(const std::filesystem::path& requested) const {
  return this->impl_->resolve_layered_paths(requested);
}

void AssetServer::set_hot_reload(bool enabled, float poll_interval_seconds) {
  this->impl_->set_hot_reload(enabled, poll_interval_seconds);
}

void AssetServer::Impl::set_hot_reload(bool enabled, float poll_interval_seconds) {
#if HIERRO_ENABLE_HOT_RELOAD
  this->hot_reload_ = enabled;
  this->hot_reload_interval_ = std::max(poll_interval_seconds, 0.f);
  this->last_hot_reload_poll_ = std::chrono::steady_clock::now();
#else
  (void)enabled;
  (void)poll_interval_seconds;
  this->hot_reload_ = false;
#endif
}

AssetPlugin::AssetPlugin(AssetConfig config) : config_(std::move(config)) {}

std::string_view AssetPlugin::name() const {
  return "asset_server";
}

hierro::Status AssetPlugin::build(App& app) {
  auto& server = app.world().ensure_resource<AssetServer>();
  server.bind_task_pool(&app.task_pool());
  for (const auto& root : this->config_.roots) {
    server.add_root(root);
  }
  server.set_hot_reload(this->config_.hot_reload, this->config_.hot_reload_interval);
  app.world().ensure_resource<Assets<ConfigFile>>();
  server.register_loader<ConfigFile>(
    { ".toml" },
    [](const std::filesystem::path& path) -> hierro::StatusOr<ConfigFile> {
      return ConfigFile::load(path);
    }
  );
  app.add_system(Stage::PreUpdate, [](World& world) -> hierro::Status {
    if (auto* server = world.try_resource<AssetServer>()) {
      server->poll(world);
    }
    return hierro::Ok();
  });
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(world, "Asset Server", 130, false, [](World& w, DebugUi& ui) {
      auto* server = w.try_resource<AssetServer>();
      if (!server) {
        return;
      }
      const auto stats = server->stats();
      ui.text(
        "Total: " + std::to_string(stats.total) + "  Loading: " + std::to_string(stats.loading)
        + "  Loaded: " + std::to_string(stats.loaded) + "  Failed: " + std::to_string(stats.failed)
      );
      if (!stats.last_error.empty()) {
        ui.text("Last error: " + stats.last_error);
      }
      bool hot_reload = server->hot_reload_enabled();
      if (ui.checkbox("Hot Reload", hot_reload)) {
        server->set_hot_reload(hot_reload);
      }
    });
  });
  return hierro::Ok();
}

} // namespace hierro

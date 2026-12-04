#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/core/status.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace hierro {

class TaskPool;
class World;

enum class AssetLoadState : uint8_t { Idle = 0, Loading = 1, Ready = 2, Failed = 3 };

struct GltfLoadedEvent {
  std::filesystem::path path;
  uint32_t entity_count = 0;
  uint32_t mesh_count = 0;
  uint32_t texture_count = 0;
  float elapsed_ms = 0.f;
};

class AsyncAssetLoader {
public:
  AsyncAssetLoader();
  ~AsyncAssetLoader();
  AsyncAssetLoader(const AsyncAssetLoader&) = delete;
  AsyncAssetLoader& operator=(const AsyncAssetLoader&) = delete;
  AsyncAssetLoader(AsyncAssetLoader&&) noexcept;
  AsyncAssetLoader& operator=(AsyncAssetLoader&&) noexcept;

  // Starts CPU parsing/decoding on the bound TaskPool. The GPU commit happens
  // later on the main thread inside poll().
  hierro::Status request_gltf(const std::filesystem::path& path, std::string name_prefix = "");
  void bind_task_pool(TaskPool* pool);

  // Main-thread polling; non-blocking until a background parse is complete.
  void poll(World& world);

  AssetLoadState state() const;
  const std::filesystem::path& active_path() const;
  const std::string& last_error() const;
  float last_load_ms() const;
  uint32_t pending_count() const;

  struct Impl;

private:
  std::unique_ptr<Impl> impl_;
};

class AsyncAssetPlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro

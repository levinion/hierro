#pragma once

#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/geometry.hpp"
#include "hierro/renderer/handle.hpp"
#include "hierro/status.hpp"
#include <filesystem>
#include <memory>
#include <string_view>

namespace hierro {

class Renderer;
class Texture;
struct MeshData;

// Owns named textures/meshes/buffers borrowed by the graph.
class ResourceManager {
public:
  ResourceManager(const ResourceManager&) = delete;
  ResourceManager& operator=(const ResourceManager&) = delete;

  ~ResourceManager();

  // Compatibility wrappers returning borrowed pointers.
  hierro::StatusOr<Texture*> load_texture(std::string_view name, const std::filesystem::path& path);
  hierro::StatusOr<Texture*> add_texture(std::string_view name, std::unique_ptr<Texture> texture);
  Texture* find_texture(std::string_view name) const;

  hierro::StatusOr<Geometry*>
  load_mesh(std::string_view name, const std::filesystem::path& model_path);
  hierro::StatusOr<Geometry*> add_mesh(std::string_view name, MeshData data);
  Geometry* find_mesh(std::string_view name) const;

  // Generation-handle API.
  hierro::StatusOr<TextureHandle>
  load_texture_handle(std::string_view name, const std::filesystem::path& path);
  hierro::StatusOr<TextureHandle>
  add_texture_handle(std::string_view name, std::unique_ptr<Texture> texture);
  TextureHandle find_texture_handle(std::string_view name) const;
  Texture* get(TextureHandle handle) const;
  hierro::Status destroy(TextureHandle handle);

  hierro::StatusOr<MeshHandle>
  load_mesh_handle(std::string_view name, const std::filesystem::path& model_path);
  hierro::StatusOr<MeshHandle> add_mesh_handle(std::string_view name, MeshData data);
  MeshHandle find_mesh_handle(std::string_view name) const;
  Geometry* get(MeshHandle handle) const;
  hierro::Status destroy(MeshHandle handle);

  hierro::StatusOr<BufferHandle> create_buffer(std::string_view name, BufferDesc desc);
  BufferHandle find_buffer(std::string_view name) const;
  Buffer* get(BufferHandle handle) const;
  hierro::Status destroy(BufferHandle handle);

  struct Impl;

private:
  friend class Renderer;
  friend struct ResourceManagerInternal;

  explicit ResourceManager(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro

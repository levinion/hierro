#pragma once

#include "hierro/render/rhi/buffer.hpp"
#include "hierro/render/app/geometry.hpp"
#include "hierro/render/rhi/texture.hpp"
#include "hierro/render/app/vertex.hpp"
#include "hierro/core/asset/handle.hpp"
#include "hierro/core/base/status.hpp"
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace hierro {

class Renderer;
class Texture;
struct MeshData;
struct TextureDesc;

// Lightweight CPU copy retained for ray-tracing BLAS construction. Positions
// and indices are enough to build a local BVH without reading GPU buffers.
struct CpuMeshGeometry {
  std::vector<glm::vec3> positions;
  std::vector<uint32_t> indices;
  MeshBounds bounds {};
};

struct ResourceStats {
  uint32_t textures = 0;
  uint32_t meshes = 0;
  uint32_t buffers = 0;
};

// Owns named textures/meshes/buffers borrowed by the graph.
class ResourceManager {
public:
  ResourceManager(const ResourceManager&) = delete;
  ResourceManager& operator=(const ResourceManager&) = delete;

  ~ResourceManager();

  hierro::StatusOr<TextureHandle>
  load_texture(std::string_view name, const std::filesystem::path& path, bool srgb = true);
  // Creates and uploads a raw CPU texture owned by the manager.
  hierro::StatusOr<TextureHandle>
  create_texture(std::string_view name, const TextureDesc& desc, bool mipmapped = false);
  // Updates mip 0 in place while preserving the handle and descriptor index.
  hierro::Status update_texture(TextureHandle handle, std::span<const uint8_t> pixels);
  // Updates mip-0 sub-rectangles in one batched submit while preserving the
  // handle and descriptor index. Empty spans and zero-area entries are no-ops.
  hierro::Status update_texture_regions(
    TextureHandle handle,
    std::span<const TextureRegionUpload> regions
  );
  hierro::StatusOr<TextureHandle> load_texture_memory(
    std::string_view name,
    std::span<const uint8_t> encoded_bytes,
    bool srgb = true
  );
  hierro::StatusOr<TextureHandle>
  add_texture(std::string_view name, std::unique_ptr<Texture> texture);
  TextureHandle find_texture(std::string_view name) const;
  Texture* get(TextureHandle handle) const;
  hierro::Status destroy(TextureHandle handle);
  void retain(TextureHandle handle);
  void release(TextureHandle handle);
  uint32_t ref_count(TextureHandle handle) const;

  hierro::StatusOr<MeshHandle> add_mesh(std::string_view name, MeshData data);
  // Auto-named convenience upload; bounds are computed by add_mesh.
  hierro::StatusOr<MeshHandle> upload_mesh(const MeshData& data);
  MeshHandle find_mesh(std::string_view name) const;
  Geometry* get(MeshHandle handle) const;
  hierro::StatusOr<MeshAddress> mesh_address(MeshHandle handle) const;
  hierro::StatusOr<MeshBounds> mesh_bounds(MeshHandle handle) const;
  // Null when the mesh was not uploaded through this manager.
  const CpuMeshGeometry* cpu_geometry(MeshHandle handle) const;
  hierro::Status destroy(MeshHandle handle);
  void retain(MeshHandle handle);
  void release(MeshHandle handle);
  uint32_t ref_count(MeshHandle handle) const;

  hierro::StatusOr<BufferHandle> create_buffer(std::string_view name, BufferDesc desc);
  BufferHandle lookup_buffer(std::string_view name) const;
  Buffer* get(BufferHandle handle) const;
  hierro::Status destroy(BufferHandle handle);
  void retain(BufferHandle handle);
  void release(BufferHandle handle);
  uint32_t ref_count(BufferHandle handle) const;

  ResourceStats stats() const;

  struct Impl;

private:
  friend class Renderer;
  friend struct ResourceManagerInternal;

  explicit ResourceManager(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro

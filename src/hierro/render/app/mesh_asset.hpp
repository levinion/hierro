#pragma once

#include "hierro/core/asset/handle.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/render/app/vertex.hpp"
#include <cstdint>
#include <string_view>

namespace hierro {

class World;

struct MeshAsset {
  MeshHandle handle {};
  uint32_t vertex_count = 0;
  uint32_t index_count = 0;
};

// Creates a GPU mesh and registers it in Assets<MeshAsset>. The returned handle
// is interchangeable with handles produced by register_mesh_asset().
hierro::StatusOr<Handle<MeshAsset>>
add_mesh(World& world, const MeshData& data, std::string_view name = {});

// Wraps an existing low-level mesh as an asset. The asset keeps one GPU
// reference alive; registering the same MeshHandle twice returns the existing
// asset instead of retaining it again.
Handle<MeshAsset> register_mesh_asset(World& world, MeshHandle handle);

// Resolves the latest GPU mesh behind an asset handle. Returns an empty handle
// while the asset is loading or when it is not registered.
MeshHandle resolve_mesh_handle(const World& world, Handle<MeshAsset> handle);

// Releases the retained MeshHandle and removes the asset entry.
hierro::Status remove_mesh_asset(World& world, Handle<MeshAsset> handle);

} // namespace hierro

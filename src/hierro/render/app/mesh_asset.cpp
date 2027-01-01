#include "hierro/render/app/mesh_asset.hpp"
#include "hierro/core/asset/assets.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include <atomic>
#include <string>

namespace hierro {
namespace {
  uint64_t next_mesh_asset_id() {
    static std::atomic<uint64_t> next { 0 };
    return next.fetch_add(1, std::memory_order_relaxed);
  }
} // namespace

hierro::StatusOr<Handle<MeshAsset>>
add_mesh(World& world, const MeshData& data, std::string_view name) {
  auto* render = world.try_resource<RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("add_mesh requires RenderDevice");
  }
  const std::string mesh_name =
    name.empty() ? "asset:mesh:" + std::to_string(next_mesh_asset_id()) : std::string(name);
  HIERRO_ASSIGN_OR_RETURN(auto handle, render->resources().add_mesh(mesh_name, MeshData(data)));
  const auto asset = register_mesh_asset(world, handle);
  if (!asset.valid()) {
    (void)render->resources().destroy(handle);
    return hierro::Internal("add_mesh could not register the mesh asset");
  }
  if (auto* mesh = world.resource<Assets<MeshAsset>>().get(asset); mesh) {
    mesh->vertex_count = static_cast<uint32_t>(data.vertices.size());
    mesh->index_count = static_cast<uint32_t>(data.indices.size());
  }
  return asset;
}

Handle<MeshAsset> register_mesh_asset(World& world, MeshHandle handle) {
  if (!handle.valid()) {
    return {};
  }
  auto& assets = world.ensure_resource<Assets<MeshAsset>>();
  Handle<MeshAsset> existing {};
  assets.each([&](Handle<MeshAsset> candidate, const MeshAsset& value) {
    if (value.handle == handle) {
      existing = candidate;
    }
  });
  if (existing.valid()) {
    return existing;
  }

  uint32_t vertex_count = 0;
  uint32_t index_count = 0;
  if (auto* render = world.try_resource<RenderDevice>(); render) {
    auto& resources = render->resources();
    resources.retain(handle);
    if (const auto* geometry = resources.get(handle); geometry) {
      index_count = geometry->index_count();
    }
    if (const auto* cpu = resources.cpu_geometry(handle); cpu) {
      vertex_count = static_cast<uint32_t>(cpu->positions.size());
    }
  }
  return assets.add(MeshAsset { handle, vertex_count, index_count });
}

MeshHandle resolve_mesh_handle(const World& world, Handle<MeshAsset> handle) {
  if (!handle.valid()) {
    return {};
  }
  const auto* assets = world.try_resource<Assets<MeshAsset>>();
  const auto* asset = assets ? assets->get(handle) : nullptr;
  return asset ? asset->handle : MeshHandle {};
}

hierro::Status remove_mesh_asset(World& world, Handle<MeshAsset> handle) {
  auto* assets = world.try_resource<Assets<MeshAsset>>();
  const auto* asset = assets ? assets->get(handle) : nullptr;
  if (!asset) {
    return hierro::NotFound("mesh asset handle is invalid");
  }
  const auto mesh = asset->handle;
  if (auto* render = world.try_resource<RenderDevice>(); render) {
    render->resources().release(mesh);
  }
  (void)assets->remove(handle);
  return hierro::Ok();
}

} // namespace hierro

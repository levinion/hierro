#include "hierro/render/rhi/resource_manager.hpp"
#include "hierro/render/rhi/texture.hpp"
#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/vulkan/resource/descriptor_backend.hpp"
#include "hierro/render/vulkan/device/gpu_context.hpp"
#include "hierro/render/vulkan/graph/frame_scheduler.hpp"
#include "hierro/render/vulkan/resource/transfer_manager.hpp"
#include "hierro/render/app/vertex.hpp"

namespace hierro {
namespace {
  template<typename HandleT>
  void erase_name_entry(std::unordered_map<std::string, HandleT>& names, HandleT handle) {
    for (auto it = names.begin(); it != names.end();) {
      if (it->second == handle) {
        it = names.erase(it);
      } else {
        ++it;
      }
    }
  }

  void name_texture(ResourceManager::Impl& impl, Texture& texture, std::string_view name) {
    std::string base = "tex:" + std::string(name);
    auto& texture_impl = TextureInternal::get(texture);
    impl.gpu->device->set_name(texture_impl.image->image, base);
    impl.gpu->device->set_name(texture_impl.image->view_handle(), base + ".view");
  }

  void name_mesh(ResourceManager::Impl& impl, Geometry& geometry, std::string_view name) {
    std::string base = "mesh:" + std::string(name);
    auto& geometry_impl = GeometryInternal::get(geometry);
    if (geometry_impl.vertex_buffer) {
      impl.gpu->device->set_name(geometry_impl.vertex_buffer->buffer, base + ".vb");
    }
    if (geometry_impl.index_buffer) {
      impl.gpu->device->set_name(geometry_impl.index_buffer->buffer, base + ".ib");
    }
    if (geometry_impl.skin_weights_buffer) {
      impl.gpu->device->set_name(geometry_impl.skin_weights_buffer->buffer, base + ".skin");
    }
  }
} // namespace

ResourceManager::ResourceManager(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

ResourceManager::~ResourceManager() = default;

std::unique_ptr<ResourceManager> ResourceManagerInternal::create(
  GpuContext& gpu,
  TransferManager& transfer,
  DescriptorBackend& descriptors,
  FrameScheduler& scheduler
) {
  auto impl = std::make_unique<ResourceManager::Impl>();
  impl->gpu = &gpu;
  impl->transfer = &transfer;
  impl->descriptors = &descriptors;
  impl->scheduler = &scheduler;
  return std::unique_ptr<ResourceManager>(new ResourceManager(std::move(impl)));
}

ResourceManager::Impl& ResourceManagerInternal::get(ResourceManager& manager) {
  return *manager.impl_;
}

const ResourceManager::Impl& ResourceManagerInternal::get(const ResourceManager& manager) {
  return *manager.impl_;
}

hierro::StatusOr<TextureHandle>
ResourceManager::create_texture(std::string_view name, const TextureDesc& desc, bool mipmapped) {
  if (this->find_texture(name)) {
    return hierro::InvalidArgument("texture '" + std::string(name) + "' already registered");
  }
  auto& impl = *this->impl_;
  HIERRO_ASSIGN_OR_RETURN(
    auto texture,
    TextureInternal::create(*impl.gpu, *impl.transfer, *impl.descriptors, desc, mipmapped)
  );
  return this->add_texture(name, std::move(texture));
}

hierro::StatusOr<TextureHandle>
ResourceManager::load_texture(std::string_view name, const std::filesystem::path& path, bool srgb) {
  auto existing = this->find_texture(name);
  if (existing) {
    return existing;
  }
  auto& impl = *this->impl_;
  HIERRO_ASSIGN_OR_RETURN(
    auto texture,
    TextureInternal::load(*impl.gpu, *impl.transfer, *impl.descriptors, path, srgb)
  );
  name_texture(impl, *texture, name);
  auto handle = impl.textures.emplace(std::move(texture));
  impl.texture_names.emplace(std::string(name), handle);
  return handle;
}

hierro::StatusOr<TextureHandle> ResourceManager::load_texture_memory(
  std::string_view name,
  std::span<const uint8_t> encoded_bytes,
  bool srgb
) {
  auto existing = this->find_texture(name);
  if (existing) {
    return existing;
  }
  auto& impl = *this->impl_;
  HIERRO_ASSIGN_OR_RETURN(
    auto texture,
    TextureInternal::load_memory(*impl.gpu, *impl.transfer, *impl.descriptors, encoded_bytes, srgb)
  );
  name_texture(impl, *texture, name);
  auto handle = impl.textures.emplace(std::move(texture));
  impl.texture_names.emplace(std::string(name), handle);
  return handle;
}

hierro::StatusOr<TextureHandle>
ResourceManager::add_texture(std::string_view name, std::unique_ptr<Texture> texture) {
  if (this->find_texture(name)) {
    return hierro::InvalidArgument("texture '" + std::string(name) + "' already registered");
  }
  if (!texture) {
    return hierro::InvalidArgument("texture '" + std::string(name) + "' is null");
  }
  auto& impl = *this->impl_;
  name_texture(impl, *texture, name);
  auto handle = impl.textures.emplace(std::move(texture));
  impl.texture_names.emplace(std::string(name), handle);
  return handle;
}

hierro::Status
ResourceManager::update_texture(TextureHandle handle, std::span<const uint8_t> pixels) {
  auto* texture = this->get(handle);
  if (!texture) {
    return hierro::NotFound("texture handle is invalid");
  }
  return texture->update_texture(pixels);
}

hierro::Status ResourceManager::update_texture_regions(
  TextureHandle handle,
  std::span<const TextureRegionUpload> regions
) {
  auto* texture = this->get(handle);
  if (!texture) {
    return hierro::NotFound("texture handle is invalid");
  }
  return texture->update_regions(regions);
}

TextureHandle ResourceManager::find_texture(std::string_view name) const {
  auto it = this->impl_->texture_names.find(std::string(name));
  return it == this->impl_->texture_names.end() ? TextureHandle {} : it->second;
}

Texture* ResourceManager::get(TextureHandle handle) const {
  auto* texture = this->impl_->textures.get(handle);
  return texture ? texture->get() : nullptr;
}

hierro::Status ResourceManager::destroy(TextureHandle handle) {
  auto& impl = *this->impl_;
  impl.texture_refs.erase(handle);
  auto removed = impl.textures.remove(handle);
  if (!removed || !*removed) {
    return hierro::NotFound("texture handle is invalid");
  }
  erase_name_entry(impl.texture_names, handle);
  auto& removed_impl = TextureInternal::get(**removed);
  if (removed_impl.image && removed_impl.transfer) {
    removed_impl.transfer->drop_pending_uploads_for(removed_impl.image->image);
  }
  const uint32_t descriptor_slot = removed_impl.cached_texture_handle;
  auto* descriptors = impl.descriptors;
  impl.scheduler->defer_release(
    [texture = std::move(removed), descriptor_slot, descriptors]() mutable {
      if (descriptor_slot != UINT32_MAX) {
        descriptors->free_image(descriptor_slot);
      }
      texture.reset();
    }
  );
  return hierro::Ok();
}

void ResourceManager::retain(TextureHandle handle) {
  auto& impl = *this->impl_;
  if (!impl.textures.get(handle)) {
    return;
  }
  ++impl.texture_refs[handle];
}

void ResourceManager::release(TextureHandle handle) {
  auto& impl = *this->impl_;
  if (!impl.textures.get(handle)) {
    impl.texture_refs.erase(handle);
    return;
  }
  auto found = impl.texture_refs.find(handle);
  if (found == impl.texture_refs.end() || found->second == 0) {
    return;
  }
  if (--found->second == 0) {
    impl.texture_refs.erase(found);
    (void)this->destroy(handle);
  }
}

uint32_t ResourceManager::ref_count(TextureHandle handle) const {
  const auto found = this->impl_->texture_refs.find(handle);
  return found == this->impl_->texture_refs.end() ? 0 : found->second;
}

hierro::StatusOr<MeshHandle> ResourceManager::add_mesh(std::string_view name, MeshData data) {
  if (this->find_mesh(name)) {
    return hierro::InvalidArgument("mesh '" + std::string(name) + "' already registered");
  }
  auto& impl = *this->impl_;
  CpuMeshGeometry cpu;
  cpu.positions.reserve(data.vertices.size());
  for (const auto& vertex : data.vertices) {
    cpu.positions.push_back(vertex.pos);
  }
  cpu.indices = data.indices;
  if (!cpu.positions.empty()) {
    cpu.bounds.aabb_min = cpu.positions.front();
    cpu.bounds.aabb_max = cpu.positions.front();
    for (const auto& position : cpu.positions) {
      cpu.bounds.aabb_min = glm::min(cpu.bounds.aabb_min, position);
      cpu.bounds.aabb_max = glm::max(cpu.bounds.aabb_max, position);
    }
    cpu.bounds.sphere_center = (cpu.bounds.aabb_min + cpu.bounds.aabb_max) * 0.5f;
    float radius_sq = 0.f;
    for (const auto& position : cpu.positions) {
      const glm::vec3 delta = position - cpu.bounds.sphere_center;
      radius_sq = std::max(radius_sq, glm::dot(delta, delta));
    }
    cpu.bounds.sphere_radius = std::sqrt(radius_sq);
    cpu.bounds.valid = true;
  }
  HIERRO_ASSIGN_OR_RETURN(auto geometry, impl.transfer->upload_geometry(std::move(data)));
  auto owned = std::make_unique<Geometry>(std::move(geometry));
  name_mesh(impl, *owned, name);
  auto handle = impl.meshes.emplace(std::move(owned));
  impl.mesh_names.emplace(std::string(name), handle);
  impl.cpu_geometries.emplace(handle, std::move(cpu));
  return handle;
}

MeshHandle ResourceManager::find_mesh(std::string_view name) const {
  auto it = this->impl_->mesh_names.find(std::string(name));
  return it == this->impl_->mesh_names.end() ? MeshHandle {} : it->second;
}

Geometry* ResourceManager::get(MeshHandle handle) const {
  auto* mesh = this->impl_->meshes.get(handle);
  return mesh ? mesh->get() : nullptr;
}

hierro::StatusOr<MeshAddress> ResourceManager::mesh_address(MeshHandle handle) const {
  auto* mesh = this->get(handle);
  if (!mesh) {
    return hierro::NotFound("mesh handle is invalid");
  }
  return mesh->address();
}

hierro::StatusOr<MeshBounds> ResourceManager::mesh_bounds(MeshHandle handle) const {
  auto* mesh = this->get(handle);
  if (!mesh) {
    return hierro::NotFound("mesh handle is invalid");
  }
  return GeometryInternal::get(*mesh).bounds;
}

const CpuMeshGeometry* ResourceManager::cpu_geometry(MeshHandle handle) const {
  auto found = this->impl_->cpu_geometries.find(handle);
  return found == this->impl_->cpu_geometries.end() ? nullptr : &found->second;
}

hierro::StatusOr<MeshHandle> ResourceManager::upload_mesh(const MeshData& data) {
  std::string name;
  do {
    name = "uploaded_mesh_" + std::to_string(this->impl_->next_uploaded_mesh_name++);
  } while (this->find_mesh(name));
  return this->add_mesh(name, data);
}

hierro::Status ResourceManager::destroy(MeshHandle handle) {
  auto& impl = *this->impl_;
  impl.mesh_refs.erase(handle);
  auto removed = impl.meshes.remove(handle);
  if (!removed || !*removed) {
    return hierro::NotFound("mesh handle is invalid");
  }
  erase_name_entry(impl.mesh_names, handle);
  impl.cpu_geometries.erase(handle);
  impl.scheduler->defer_release([mesh = std::move(removed)]() mutable { mesh.reset(); });
  return hierro::Ok();
}

void ResourceManager::retain(MeshHandle handle) {
  auto& impl = *this->impl_;
  if (!impl.meshes.get(handle)) {
    return;
  }
  ++impl.mesh_refs[handle];
}

void ResourceManager::release(MeshHandle handle) {
  auto& impl = *this->impl_;
  if (!impl.meshes.get(handle)) {
    impl.mesh_refs.erase(handle);
    return;
  }
  auto found = impl.mesh_refs.find(handle);
  if (found == impl.mesh_refs.end() || found->second == 0) {
    return;
  }
  if (--found->second == 0) {
    impl.mesh_refs.erase(found);
    (void)this->destroy(handle);
  }
}

uint32_t ResourceManager::ref_count(MeshHandle handle) const {
  const auto found = this->impl_->mesh_refs.find(handle);
  return found == this->impl_->mesh_refs.end() ? 0 : found->second;
}

hierro::StatusOr<BufferHandle>
ResourceManager::create_buffer(std::string_view name, BufferDesc desc) {
  if (this->lookup_buffer(name)) {
    return hierro::InvalidArgument("buffer '" + std::string(name) + "' already registered");
  }
  auto& impl = *this->impl_;
  HIERRO_ASSIGN_OR_RETURN(auto buffer, ::hierro::create_buffer(*impl.gpu, desc));
  auto handle = impl.buffers.emplace(std::move(buffer));
  impl.buffer_names.emplace(std::string(name), handle);
  return handle;
}

BufferHandle ResourceManager::lookup_buffer(std::string_view name) const {
  auto it = this->impl_->buffer_names.find(std::string(name));
  return it == this->impl_->buffer_names.end() ? BufferHandle {} : it->second;
}

Buffer* ResourceManager::get(BufferHandle handle) const {
  auto* buffer = this->impl_->buffers.get(handle);
  return buffer ? buffer->get() : nullptr;
}

hierro::Status ResourceManager::destroy(BufferHandle handle) {
  auto& impl = *this->impl_;
  impl.buffer_refs.erase(handle);
  auto removed = impl.buffers.remove(handle);
  if (!removed || !*removed) {
    return hierro::NotFound("buffer handle is invalid");
  }
  erase_name_entry(impl.buffer_names, handle);
  impl.scheduler->defer_release([buffer = std::move(removed)]() mutable { buffer.reset(); });
  return hierro::Ok();
}

void ResourceManager::retain(BufferHandle handle) {
  auto& impl = *this->impl_;
  if (!impl.buffers.get(handle)) {
    return;
  }
  ++impl.buffer_refs[handle];
}

void ResourceManager::release(BufferHandle handle) {
  auto& impl = *this->impl_;
  if (!impl.buffers.get(handle)) {
    impl.buffer_refs.erase(handle);
    return;
  }
  auto found = impl.buffer_refs.find(handle);
  if (found == impl.buffer_refs.end() || found->second == 0) {
    return;
  }
  if (--found->second == 0) {
    impl.buffer_refs.erase(found);
    (void)this->destroy(handle);
  }
}

uint32_t ResourceManager::ref_count(BufferHandle handle) const {
  const auto found = this->impl_->buffer_refs.find(handle);
  return found == this->impl_->buffer_refs.end() ? 0 : found->second;
}

ResourceStats ResourceManager::stats() const {
  return ResourceStats {
    static_cast<uint32_t>(this->impl_->textures.size()),
    static_cast<uint32_t>(this->impl_->meshes.size()),
    static_cast<uint32_t>(this->impl_->buffers.size()),
  };
}

} // namespace hierro

#include "hierro/renderer/resource_manager.hpp"
#include "backend/vulkan/buffer_internal.hpp"
#include "backend/vulkan/descriptor_backend.hpp"
#include "backend/vulkan/geometry_internal.hpp"
#include "backend/vulkan/gpu_context.hpp"
#include "backend/vulkan/model.hpp"
#include "backend/vulkan/resource_manager_internal.hpp"
#include "backend/vulkan/texture_internal.hpp"
#include "backend/vulkan/transfer_manager.hpp"

namespace hierro {
namespace {
  template<typename HandleT>
  void erase_handle(std::unordered_map<std::string, HandleT>& names, HandleT handle) {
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
    impl.gpu->device->set_name(*texture_impl.image->image_view, base + ".view");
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
ResourceManager::load_texture_handle(std::string_view name, const std::filesystem::path& path) {
  auto existing = this->find_texture_handle(name);
  if (existing) {
    return existing;
  }
  auto& impl = *this->impl_;
  ASSIGN_OR_RETURN(
    auto texture,
    TextureInternal::load(*impl.gpu, *impl.transfer, *impl.descriptors, path)
  );
  name_texture(impl, *texture, name);
  auto handle = impl.textures.emplace(std::move(texture));
  impl.texture_names.emplace(std::string(name), handle);
  return handle;
}

hierro::StatusOr<TextureHandle>
ResourceManager::add_texture_handle(std::string_view name, std::unique_ptr<Texture> texture) {
  if (this->find_texture_handle(name)) {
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

TextureHandle ResourceManager::find_texture_handle(std::string_view name) const {
  auto it = this->impl_->texture_names.find(std::string(name));
  return it == this->impl_->texture_names.end() ? TextureHandle {} : it->second;
}

Texture* ResourceManager::get(TextureHandle handle) const {
  auto* texture = this->impl_->textures.get(handle);
  return texture ? texture->get() : nullptr;
}

hierro::Status ResourceManager::destroy(TextureHandle handle) {
  auto& impl = *this->impl_;
  auto removed = impl.textures.remove(handle);
  if (!removed || !*removed) {
    return hierro::NotFound("texture handle is invalid");
  }
  erase_handle(impl.texture_names, handle);
  const uint32_t descriptor_slot = TextureInternal::get(**removed).cached_texture_handle;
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

hierro::StatusOr<MeshHandle>
ResourceManager::load_mesh_handle(std::string_view name, const std::filesystem::path& model_path) {
  auto existing = this->find_mesh_handle(name);
  if (existing) {
    return existing;
  }
  auto& impl = *this->impl_;
  ASSIGN_OR_RETURN(auto model, Model::load(model_path));
  ASSIGN_OR_RETURN(auto geometry, impl.transfer->upload_geometry(model->parse()));
  auto owned = std::make_unique<Geometry>(std::move(geometry));
  name_mesh(impl, *owned, name);
  auto handle = impl.meshes.emplace(std::move(owned));
  impl.mesh_names.emplace(std::string(name), handle);
  return handle;
}

hierro::StatusOr<MeshHandle>
ResourceManager::add_mesh_handle(std::string_view name, MeshData data) {
  if (this->find_mesh_handle(name)) {
    return hierro::InvalidArgument("mesh '" + std::string(name) + "' already registered");
  }
  auto& impl = *this->impl_;
  ASSIGN_OR_RETURN(auto geometry, impl.transfer->upload_geometry(std::move(data)));
  auto owned = std::make_unique<Geometry>(std::move(geometry));
  name_mesh(impl, *owned, name);
  auto handle = impl.meshes.emplace(std::move(owned));
  impl.mesh_names.emplace(std::string(name), handle);
  return handle;
}

MeshHandle ResourceManager::find_mesh_handle(std::string_view name) const {
  auto it = this->impl_->mesh_names.find(std::string(name));
  return it == this->impl_->mesh_names.end() ? MeshHandle {} : it->second;
}

Geometry* ResourceManager::get(MeshHandle handle) const {
  auto* mesh = this->impl_->meshes.get(handle);
  return mesh ? mesh->get() : nullptr;
}

hierro::Status ResourceManager::destroy(MeshHandle handle) {
  auto& impl = *this->impl_;
  auto removed = impl.meshes.remove(handle);
  if (!removed || !*removed) {
    return hierro::NotFound("mesh handle is invalid");
  }
  erase_handle(impl.mesh_names, handle);
  impl.scheduler->defer_release([mesh = std::move(removed)]() mutable { mesh.reset(); });
  return hierro::Ok();
}

hierro::StatusOr<BufferHandle>
ResourceManager::create_buffer(std::string_view name, BufferDesc desc) {
  if (this->find_buffer(name)) {
    return hierro::InvalidArgument("buffer '" + std::string(name) + "' already registered");
  }
  auto& impl = *this->impl_;
  ASSIGN_OR_RETURN(auto buffer, ::hierro::create_buffer(*impl.gpu, desc));
  auto handle = impl.buffers.emplace(std::move(buffer));
  impl.buffer_names.emplace(std::string(name), handle);
  return handle;
}

BufferHandle ResourceManager::find_buffer(std::string_view name) const {
  auto it = this->impl_->buffer_names.find(std::string(name));
  return it == this->impl_->buffer_names.end() ? BufferHandle {} : it->second;
}

Buffer* ResourceManager::get(BufferHandle handle) const {
  auto* buffer = this->impl_->buffers.get(handle);
  return buffer ? buffer->get() : nullptr;
}

hierro::Status ResourceManager::destroy(BufferHandle handle) {
  auto& impl = *this->impl_;
  auto removed = impl.buffers.remove(handle);
  if (!removed || !*removed) {
    return hierro::NotFound("buffer handle is invalid");
  }
  erase_handle(impl.buffer_names, handle);
  impl.scheduler->defer_release([buffer = std::move(removed)]() mutable { buffer.reset(); });
  return hierro::Ok();
}

hierro::StatusOr<Texture*>
ResourceManager::load_texture(std::string_view name, const std::filesystem::path& path) {
  ASSIGN_OR_RETURN(auto handle, this->load_texture_handle(name, path));
  auto* texture = this->get(handle);
  if (!texture) {
    return hierro::Internal("texture handle was not registered");
  }
  return texture;
}

hierro::StatusOr<Texture*>
ResourceManager::add_texture(std::string_view name, std::unique_ptr<Texture> texture) {
  ASSIGN_OR_RETURN(auto handle, this->add_texture_handle(name, std::move(texture)));
  auto* result = this->get(handle);
  if (!result) {
    return hierro::Internal("texture handle was not registered");
  }
  return result;
}

Texture* ResourceManager::find_texture(std::string_view name) const {
  return this->get(this->find_texture_handle(name));
}

hierro::StatusOr<Geometry*>
ResourceManager::load_mesh(std::string_view name, const std::filesystem::path& model_path) {
  ASSIGN_OR_RETURN(auto handle, this->load_mesh_handle(name, model_path));
  auto* mesh = this->get(handle);
  if (!mesh) {
    return hierro::Internal("mesh handle was not registered");
  }
  return mesh;
}

hierro::StatusOr<Geometry*> ResourceManager::add_mesh(std::string_view name, MeshData data) {
  ASSIGN_OR_RETURN(auto handle, this->add_mesh_handle(name, std::move(data)));
  auto* mesh = this->get(handle);
  if (!mesh) {
    return hierro::Internal("mesh handle was not registered");
  }
  return mesh;
}

Geometry* ResourceManager::find_mesh(std::string_view name) const {
  return this->get(this->find_mesh_handle(name));
}

} // namespace hierro

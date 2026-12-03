#include "hierro/renderer/resource_manager.hpp"
#include "backend/vulkan/descriptor_backend.hpp"
#include "backend/vulkan/gpu_context.hpp"
#include "backend/vulkan/model.hpp"
#include "hierro/renderer/texture.hpp"
#include "backend/vulkan/geometry_internal.hpp"
#include "backend/vulkan/texture_internal.hpp"
#include "backend/vulkan/transfer_manager.hpp"

namespace hierro {

ResourceManager::~ResourceManager() = default;

std::unique_ptr<ResourceManager> ResourceManager::create(
  GpuContext& gpu,
  TransferManager& transfer,
  DescriptorBackend& descriptors
) {
  return std::unique_ptr<ResourceManager>(new ResourceManager(gpu, transfer, descriptors));
}

hierro::StatusOr<Texture*>
ResourceManager::load_texture(std::string_view name, const std::filesystem::path& path) {
  if (auto* existing = this->find_texture(name)) {
    return existing;
  }
  ASSIGN_OR_RETURN(
    auto texture,
    TextureInternal::load(*this->gpu_, *this->transfer_, *this->descriptor_backend_, path)
  );
  Texture* raw = texture.get();
  this->name_texture(*raw, name);
  this->textures_.emplace(std::string(name), std::move(texture));
  return raw;
}

hierro::StatusOr<Texture*>
ResourceManager::add_texture(std::string_view name, std::unique_ptr<Texture> texture) {
  if (this->find_texture(name)) {
    return hierro::InvalidArgument("texture '" + std::string(name) + "' already registered");
  }
  Texture* raw = texture.get();
  this->name_texture(*raw, name);
  this->textures_.emplace(std::string(name), std::move(texture));
  return raw;
}

Texture* ResourceManager::find_texture(std::string_view name) const {
  auto it = this->textures_.find(std::string(name));
  return it == this->textures_.end() ? nullptr : it->second.get();
}

hierro::StatusOr<Geometry*>
ResourceManager::load_mesh(std::string_view name, const std::filesystem::path& model_path) {
  if (auto* existing = this->find_mesh(name)) {
    return existing;
  }
  ASSIGN_OR_RETURN(auto model, Model::load(model_path));
  ASSIGN_OR_RETURN(auto geometry, this->transfer_->upload_geometry(model->parse()));
  auto owned = std::make_unique<Geometry>(std::move(geometry));
  Geometry* raw = owned.get();
  this->name_mesh(*raw, name);
  this->meshes_.emplace(std::string(name), std::move(owned));
  return raw;
}

hierro::StatusOr<Geometry*> ResourceManager::add_mesh(std::string_view name, MeshData data) {
  if (this->find_mesh(name)) {
    return hierro::InvalidArgument("mesh '" + std::string(name) + "' already registered");
  }
  ASSIGN_OR_RETURN(auto geometry, this->transfer_->upload_geometry(std::move(data)));
  auto owned = std::make_unique<Geometry>(std::move(geometry));
  Geometry* raw = owned.get();
  this->name_mesh(*raw, name);
  this->meshes_.emplace(std::string(name), std::move(owned));
  return raw;
}

Geometry* ResourceManager::find_mesh(std::string_view name) const {
  auto it = this->meshes_.find(std::string(name));
  return it == this->meshes_.end() ? nullptr : it->second.get();
}

void ResourceManager::name_texture(Texture& texture, std::string_view name) const {
  std::string base = "tex:" + std::string(name);
  auto& impl = TextureInternal::get(texture);
  this->gpu_->device->set_name(impl.image->image, base);
  this->gpu_->device->set_name(*impl.image->image_view, base + ".view");
}

void ResourceManager::name_mesh(Geometry& geometry, std::string_view name) const {
  std::string base = "mesh:" + std::string(name);
  auto& impl = GeometryInternal::get(geometry);
  if (impl.vertex_buffer) {
    this->gpu_->device->set_name(impl.vertex_buffer->buffer, base + ".vb");
  }
  if (impl.index_buffer) {
    this->gpu_->device->set_name(impl.index_buffer->buffer, base + ".ib");
  }
}

} // namespace hierro

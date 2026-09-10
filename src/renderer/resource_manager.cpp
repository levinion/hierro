#include "hierro/renderer/resource_manager.hpp"
#include "hierro/renderer/model.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/texture.hpp"

namespace hierro {

ResourceManager::~ResourceManager() = default;

std::unique_ptr<ResourceManager> ResourceManager::init(Renderer& renderer) {
  return std::unique_ptr<ResourceManager>(new ResourceManager(renderer));
}

hierro::StatusOr<Texture*>
ResourceManager::load_texture(std::string_view name, const std::filesystem::path& path) {
  if (auto* existing = this->find_texture(name)) {
    return existing;
  }
  ASSIGN_OR_RETURN(auto texture, Texture::load(*this->renderer_, path));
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
  ASSIGN_OR_RETURN(auto geometry, this->renderer_->create_geometry(model->parse()));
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
  ASSIGN_OR_RETURN(auto geometry, this->renderer_->create_geometry(std::move(data)));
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
  this->renderer_->device->set_name(texture.image->image, base);
  this->renderer_->device->set_name(*texture.image->image_view, base + ".view");
}

void ResourceManager::name_mesh(Geometry& geometry, std::string_view name) const {
  std::string base = "mesh:" + std::string(name);
  if (geometry.vertex_buffer) {
    this->renderer_->device->set_name(geometry.vertex_buffer->buffer, base + ".vb");
  }
  if (geometry.index_buffer) {
    this->renderer_->device->set_name(geometry.index_buffer->buffer, base + ".ib");
  }
}

} // namespace hierro

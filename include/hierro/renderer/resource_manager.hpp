#pragma once

#include "hierro/renderer/geometry.hpp"
#include "hierro/status.hpp"
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hierro {

class DescriptorBackend;
class GpuContext;
class Renderer;
class Texture;
class TransferManager;
struct MeshData;

// Owns named textures/meshes borrowed by the graph. load_*() reuses entries;
// add_*() rejects duplicates. Returned pointers live as long as the manager.
class ResourceManager {
public:
  ResourceManager(const ResourceManager&) = delete;
  ResourceManager& operator=(const ResourceManager&) = delete;

  static std::unique_ptr<ResourceManager>
  init(GpuContext& gpu, TransferManager& transfer, DescriptorBackend& descriptors);
  static std::unique_ptr<ResourceManager> init(Renderer& renderer);
  ~ResourceManager();

  hierro::StatusOr<Texture*> load_texture(std::string_view name, const std::filesystem::path& path);
  hierro::StatusOr<Texture*> add_texture(std::string_view name, std::unique_ptr<Texture> texture);
  Texture* find_texture(std::string_view name) const;

  hierro::StatusOr<Geometry*>
  load_mesh(std::string_view name, const std::filesystem::path& model_path);
  hierro::StatusOr<Geometry*> add_mesh(std::string_view name, MeshData data);
  Geometry* find_mesh(std::string_view name) const;

private:
  ResourceManager(GpuContext& gpu, TransferManager& transfer, DescriptorBackend& descriptors) :
    gpu_(&gpu),
    transfer_(&transfer),
    descriptor_backend_(&descriptors) {}

  void name_texture(Texture& texture, std::string_view name) const;
  void name_mesh(Geometry& geometry, std::string_view name) const;

  GpuContext* gpu_;
  TransferManager* transfer_;
  DescriptorBackend* descriptor_backend_;
  std::unordered_map<std::string, std::unique_ptr<Texture>> textures_;
  std::unordered_map<std::string, std::unique_ptr<Geometry>> meshes_;
};

} // namespace hierro

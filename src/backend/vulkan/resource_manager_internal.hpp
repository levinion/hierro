#pragma once

#include "backend/vulkan/descriptor_backend.hpp"
#include "backend/vulkan/frame_scheduler.hpp"
#include "backend/vulkan/gpu_context.hpp"
#include "backend/vulkan/slot_pool.hpp"
#include "backend/vulkan/transfer_manager.hpp"
#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/geometry.hpp"
#include "hierro/renderer/texture.hpp"
#include <unordered_map>

namespace hierro {

struct ResourceManager::Impl {
  GpuContext* gpu = nullptr;
  TransferManager* transfer = nullptr;
  DescriptorBackend* descriptors = nullptr;
  FrameScheduler* scheduler = nullptr;

  SlotPool<TextureHandle, std::unique_ptr<Texture>> textures;
  SlotPool<MeshHandle, std::unique_ptr<Geometry>> meshes;
  SlotPool<BufferHandle, std::unique_ptr<Buffer>> buffers;

  std::unordered_map<std::string, TextureHandle> texture_names;
  std::unordered_map<std::string, MeshHandle> mesh_names;
  std::unordered_map<std::string, BufferHandle> buffer_names;
};

struct ResourceManagerInternal {
  static std::unique_ptr<ResourceManager> create(
    GpuContext& gpu,
    TransferManager& transfer,
    DescriptorBackend& descriptors,
    FrameScheduler& scheduler
  );
  static ResourceManager::Impl& get(ResourceManager& manager);
  static const ResourceManager::Impl& get(const ResourceManager& manager);
};

} // namespace hierro

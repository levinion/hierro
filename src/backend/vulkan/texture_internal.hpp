#pragma once

#include "backend/vulkan/descriptor_backend.hpp"
#include "backend/vulkan/gpu_context.hpp"
#include "backend/vulkan/image.hpp"
#include "backend/vulkan/transfer_manager.hpp"
#include "hierro/renderer/texture.hpp"
#include <vulkan/vulkan.hpp>

namespace hierro {

struct Texture::Impl {
  std::unique_ptr<Image> image;
  vk::SamplerCreateInfo sampler_info;
  GpuContext* gpu = nullptr;
  TransferManager* transfer = nullptr;
  DescriptorBackend* descriptors = nullptr;
  TextureInfo info;
  uint32_t cached_texture_handle = UINT32_MAX;
  uint32_t cached_sampler_handle = UINT32_MAX;
};

struct TextureInternal {
  static std::unique_ptr<Texture>
  create(GpuContext& gpu, TransferManager& transfer, DescriptorBackend& descriptors);
  static hierro::StatusOr<std::unique_ptr<Texture>> load(
    GpuContext& gpu,
    TransferManager& transfer,
    DescriptorBackend& descriptors,
    const std::filesystem::path& path
  );
  static hierro::StatusOr<std::unique_ptr<Texture>> create(
    GpuContext& gpu,
    TransferManager& transfer,
    DescriptorBackend& descriptors,
    const TextureDesc& desc
  );
  static Texture::Impl& get(Texture& texture);
  static const Texture::Impl& get(const Texture& texture);
};

} // namespace hierro

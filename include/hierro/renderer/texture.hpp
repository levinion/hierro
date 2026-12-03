#pragma once

#include "hierro/renderer/image.hpp"
#include "hierro/types.hpp"
#include <cstddef>
#include <filesystem>

namespace hierro {

class DescriptorBackend;
class GpuContext;
class Renderer;
class TransferManager;

struct TextureHandles {
  uint32_t texture = UINT32_MAX;
  uint32_t sampler = UINT32_MAX;
};

// Raw texels in `format`'s channel order, row-major/top-left origin.
struct TextureDesc {
  uint32_t width = 0;
  uint32_t height = 0;
  hierro::Format format = hierro::Format::eR8G8B8A8Srgb;
  const void* data = nullptr;
};

struct TextureInfo {
  uint32_t width = 0;
  uint32_t height = 0;
  hierro::Format format = hierro::Format::eUndefined;
  uint32_t texel_bytes = 0;
};

class Texture {
public:
  std::unique_ptr<Image> image;
  vk::SamplerCreateInfo sampler_info;

  Texture(GpuContext& gpu, TransferManager& transfer, DescriptorBackend& descriptors);
  Texture(Renderer& renderer);

  static hierro::StatusOr<std::unique_ptr<Texture>> load(
    GpuContext& gpu,
    TransferManager& transfer,
    DescriptorBackend& descriptors,
    const std::filesystem::path& path
  );
  static hierro::StatusOr<std::unique_ptr<Texture>>
  load(Renderer& renderer, const std::filesystem::path& path);

  // Single-mip, clamp-to-edge, linear-filtered texture from raw pixels.
  static hierro::StatusOr<std::unique_ptr<Texture>> create(
    GpuContext& gpu,
    TransferManager& transfer,
    DescriptorBackend& descriptors,
    const TextureDesc& desc
  );
  static hierro::StatusOr<std::unique_ptr<Texture>>
  create(Renderer& renderer, const TextureDesc& desc);

  const TextureInfo& info() const {
    return this->info_;
  }

  hierro::StatusOr<TextureHandles> handles();

private:
  hierro::Status initialize_image(const TextureDesc& desc, uint32_t mip_levels);

  GpuContext* gpu_ = nullptr;
  TransferManager* transfer_ = nullptr;
  DescriptorBackend* descriptor_backend_ = nullptr;
  TextureInfo info_;
  uint32_t cached_texture_handle_ = UINT32_MAX;
  uint32_t cached_sampler_handle_ = UINT32_MAX;
};
} // namespace hierro

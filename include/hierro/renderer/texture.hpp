#pragma once

#include "hierro/renderer/image.hpp"
#include "hierro/types.hpp"
#include <cstddef>
#include <filesystem>

namespace hierro {

class Renderer;

struct TextureHandles {
  uint32_t texture = UINT32_MAX;
  uint32_t sampler = UINT32_MAX;
};

// Raw texel upload for data the engine did not decode itself (linear HDR
// EXR passes, environment probes, LUTs). `data` is interpreted in `format`'s
// channel layout, row-major, top-left origin.
struct TextureDesc {
  uint32_t width = 0;
  uint32_t height = 0;
  hierro::Format format = hierro::Format::eR8G8B8A8Srgb;
  const void* data = nullptr;
};

// Shape of an uploaded texture: what Renderer::upload_textures() re-copies.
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

  Texture(Renderer& renderer_) : renderer_(&renderer_) {}

  static hierro::StatusOr<std::unique_ptr<Texture>>
  load(Renderer& renderer_, const std::filesystem::path& path);

  // Single-mip, clamp-to-edge, linear-filtered texture from raw pixels.
  static hierro::StatusOr<std::unique_ptr<Texture>>
  create(Renderer& renderer_, const TextureDesc& desc);

  const TextureInfo& info() const {
    return this->info_;
  }

  hierro::StatusOr<TextureHandles> handles();

private:
  Renderer* renderer_;
  TextureInfo info_;
  uint32_t cached_texture_handle_ = UINT32_MAX;
  uint32_t cached_sampler_handle_ = UINT32_MAX;
};
} // namespace hierro

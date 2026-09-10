#pragma once

#include "hierro/renderer/image.hpp"
#include <filesystem>

namespace hierro {

class Renderer;

struct TextureHandles {
  uint32_t texture = UINT32_MAX;
  uint32_t sampler = UINT32_MAX;
};

class Texture {
public:
  std::unique_ptr<Image> image;
  vk::SamplerCreateInfo sampler_info;

  Texture(Renderer& renderer_) : renderer_(&renderer_) {}

  static hierro::StatusOr<std::unique_ptr<Texture>>
  load(Renderer& renderer_, const std::filesystem::path& path);

  hierro::StatusOr<TextureHandles> handles();

private:
  Renderer* renderer_;
  uint32_t cached_texture_handle_ = UINT32_MAX;
  uint32_t cached_sampler_handle_ = UINT32_MAX;
};
} // namespace hierro

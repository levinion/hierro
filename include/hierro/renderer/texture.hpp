#pragma once

#include "hierro/renderer/image.hpp"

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

  Texture(Renderer* renderer_) : renderer(renderer_) {}

  static absl::StatusOr<std::unique_ptr<Texture>>
  load(Renderer* renderer, std::string path);

  // descriptor-heap handles for push data (cached after first alloc)
  absl::StatusOr<TextureHandles> handles();

private:
  Renderer* renderer;
  uint32_t cached_texture_handle = UINT32_MAX;
  uint32_t cached_sampler_handle = UINT32_MAX;
};
} // namespace hierro

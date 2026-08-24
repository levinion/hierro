#pragma once

#include "hierro/renderer/image.hpp"

namespace hierro {

class Renderer;

class Texture {
public:
  std::unique_ptr<Image> image;
  vk::raii::Sampler sampler = nullptr;
  vk::SamplerCreateInfo sampler_info;

  Texture(Renderer* renderer) : renderer(renderer) {}

  static absl::StatusOr<std::unique_ptr<Texture>>
  load(Renderer* renderer, std::string path);

private:
  Renderer* renderer;
  uint32_t mip_levels;
};

} // namespace hierro

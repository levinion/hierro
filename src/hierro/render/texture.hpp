#pragma once

#include "hierro/core/status.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>

namespace hierro {

class Renderer;

class Texture;

enum class TextureFilter : uint8_t {
  eLinear = 0,
  eNearest = 1,
};

struct TextureUpload {
  Texture* texture = nullptr;
  const void* data = nullptr;
};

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
  TextureFilter filter = TextureFilter::eLinear;
};

struct TextureInfo {
  uint32_t width = 0;
  uint32_t height = 0;
  hierro::Format format = hierro::Format::eUndefined;
  uint32_t texel_bytes = 0;
};

class Texture {
public:
  ~Texture();
  Texture(const Texture&) = delete;
  Texture& operator=(const Texture&) = delete;
  Texture(Texture&&) noexcept;
  Texture& operator=(Texture&&) noexcept;

  static hierro::StatusOr<std::unique_ptr<Texture>>
  load(Renderer& renderer, const std::filesystem::path& path, bool srgb = true);
  static hierro::StatusOr<std::unique_ptr<Texture>>
  load_memory(Renderer& renderer, std::span<const uint8_t> encoded_bytes, bool srgb = true);

  // Single-mip, clamp-to-edge, linear-filtered texture from raw pixels.
  static hierro::StatusOr<std::unique_ptr<Texture>>
  create(Renderer& renderer, const TextureDesc& desc, bool mipmapped = false);

  const TextureInfo& info() const;
  hierro::StatusOr<TextureHandles> handles();
  // Replaces mip 0 in place; the VkImage and descriptor slot stay unchanged.
  hierro::Status update_texture(std::span<const uint8_t> pixels);

  struct Impl;

private:
  friend struct TextureInternal;
  Texture();
  explicit Texture(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro

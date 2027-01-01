#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/core/base/types.hpp"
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

// One sub-rectangle of a texture upload, in texels (mip 0).
struct TextureRegionUpload {
  uint32_t x = 0;
  uint32_t y = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  // Row stride in bytes of `pixels`. 0 means tightly packed (width * texel_bytes).
  uint32_t row_stride = 0;
  // Pointer to the top-left of this region (size must cover height rows).
  std::span<const uint8_t> pixels {};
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

struct CubemapDesc {
  uint32_t face_size = 0; // width == height for mip 0
  uint32_t mip_levels = 1;
  hierro::Format format = hierro::Format::eR16G16B16A16Sfloat;
  TextureFilter filter = TextureFilter::eLinear;
  // Optional initial face/mip uploads: layout [mip * 6 + face] (+X,-X,+Y,-Y,+Z,-Z),
  // each span covering tightly packed texels for that mip level. Missing faces
  // or mip levels are zero-filled; missing mips are generated from the previous
  // level when mip 0 data is present.
  std::span<const std::span<const uint8_t>> mip_face_data {};
};

struct TextureInfo {
  uint32_t width = 0;
  uint32_t height = 0;
  hierro::Format format = hierro::Format::eUndefined;
  uint32_t texel_bytes = 0;
  uint32_t mip_levels = 1;
  bool is_cubemap = false;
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
  // Cube-compatible image with six layers and optional mip/face uploads.
  static hierro::StatusOr<std::unique_ptr<Texture>>
  create_cubemap(Renderer& renderer, const CubemapDesc& desc);

  const TextureInfo& info() const;
  hierro::StatusOr<TextureHandles> handles();
  // Replaces mip 0 in place; the VkImage and descriptor slot stay unchanged.
  hierro::Status update_texture(std::span<const uint8_t> pixels);
  // Queues mip-0 sub-rectangle updates to be batched into the next frame's
  // pre-render uploads (or flushed by a readback/update); the image and
  // descriptor slot stay unchanged. Empty spans and zero-area entries are
  // clean no-ops. All regions are validated before any GPU work.
  hierro::Status update_regions(std::span<const TextureRegionUpload> regions);

  struct Impl;

private:
  friend struct TextureInternal;
  Texture();
  explicit Texture(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro

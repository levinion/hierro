#pragma once

#include <limits>
#include <optional>
#include <span>
#include <vulkan/vulkan.hpp>
#include "hierro/core/base/status.hpp"
#include "hierro/render/rhi/texture.hpp"

namespace hierro {
namespace texture_data {

  inline std::optional<uint32_t> texel_size(vk::Format format) {
    switch (format) {
      case vk::Format::eR32G32B32A32Sfloat:
        return 16;
      case vk::Format::eR32G32Sfloat:
        return 8;
      case vk::Format::eR32Sfloat:
        return 4;
      case vk::Format::eR16G16B16A16Sfloat:
        return 8;
      case vk::Format::eR16G16Sfloat:
        return 4;
      case vk::Format::eR16Sfloat:
      case vk::Format::eR8G8Unorm:
        return 2;
      case vk::Format::eR8G8B8A8Unorm:
      case vk::Format::eR8G8B8A8Srgb:
      case vk::Format::eB8G8R8A8Unorm:
      case vk::Format::eB8G8R8A8Srgb:
      case vk::Format::eA2B10G10R10UnormPack32:
      case vk::Format::eA2R10G10B10UnormPack32:
        return 4;
      case vk::Format::eR8Unorm:
        return 1;
      default:
        return std::nullopt;
    }
  }

  inline hierro::StatusOr<vk::DeviceSize>
  data_size(uint32_t width, uint32_t height, uint32_t bytes_per_texel) {
    if (width == 0 || height == 0 || bytes_per_texel == 0) {
      return hierro::InvalidArgument("texture dimensions and texel size must be non-zero");
    }
    const auto max_size = std::numeric_limits<vk::DeviceSize>::max();
    if (vk::DeviceSize(width) > max_size / height) {
      return hierro::ResourceExhausted("texture byte size overflows VkDeviceSize");
    }
    const vk::DeviceSize pixels = vk::DeviceSize(width) * height;
    if (pixels > max_size / bytes_per_texel) {
      return hierro::ResourceExhausted("texture byte size overflows VkDeviceSize");
    }
    return pixels * bytes_per_texel;
  }

  // Effective source row stride for a region upload (0 = tightly packed).
  inline uint64_t region_row_stride(const TextureRegionUpload& region, uint32_t texel_bytes) {
    const uint64_t row_bytes = uint64_t(region.width) * texel_bytes;
    return region.row_stride == 0 ? row_bytes : uint64_t(region.row_stride);
  }

  // Bytes of `pixels` a region must cover: full strides for all but the
  // last row, which only needs its texels. Zero-area regions need nothing.
  inline uint64_t region_required_bytes(
    const TextureRegionUpload& region,
    uint32_t texel_bytes
  ) {
    if (region.width == 0 || region.height == 0) {
      return 0;
    }
    const uint64_t row_bytes = uint64_t(region.width) * texel_bytes;
    return uint64_t(region.height - 1) * region_row_stride(region, texel_bytes) + row_bytes;
  }

  // Validates every non-zero-area region against a texture shape before any
  // GPU work happens. Zero-area entries are skipped (clean no-ops).
  inline hierro::Status validate_region_uploads(
    uint32_t texture_width,
    uint32_t texture_height,
    uint32_t texel_bytes,
    std::span<const TextureRegionUpload> regions
  ) {
    if (texel_bytes == 0) {
      return hierro::InvalidArgument("update_regions: texture has no recorded texel size");
    }
    for (const auto& region : regions) {
      if (region.width == 0 || region.height == 0) {
        continue;
      }
      if (
        uint64_t(region.x) + region.width > texture_width
        || uint64_t(region.y) + region.height > texture_height
      ) {
        return hierro::InvalidArgument("update_regions: region is outside the texture");
      }
      const uint64_t row_bytes = uint64_t(region.width) * texel_bytes;
      if (region_row_stride(region, texel_bytes) < row_bytes) {
        return hierro::InvalidArgument(
          "update_regions: row_stride is smaller than one row of texels"
        );
      }
      if (uint64_t(region.pixels.size()) < region_required_bytes(region, texel_bytes)) {
        return hierro::InvalidArgument("update_regions: pixel data does not cover the region");
      }
    }
    return hierro::Ok();
  }

} // namespace texture_data
} // namespace hierro

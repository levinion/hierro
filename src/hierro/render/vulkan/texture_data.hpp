#pragma once

#include <limits>
#include <optional>
#include <vulkan/vulkan.hpp>
#include "hierro/core/status.hpp"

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

} // namespace texture_data
} // namespace hierro

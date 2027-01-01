#include "hierro/core/base/log.hpp"
#include "hierro/core/base/types.hpp"
#include "hierro/render/vulkan/device/format.hpp"
#include <vulkan/vulkan.hpp>

namespace hierro {

vk::Format to_vk(Format f) {
  switch (f) {
    case Format::eUndefined:
      return vk::Format::eUndefined;
    case Format::eR8Unorm:
      return vk::Format::eR8Unorm;
    case Format::eR8G8B8A8Unorm:
      return vk::Format::eR8G8B8A8Unorm;
    case Format::eR8G8B8A8Srgb:
      return vk::Format::eR8G8B8A8Srgb;
    case Format::eB8G8R8A8Unorm:
      return vk::Format::eB8G8R8A8Unorm;
    case Format::eB8G8R8A8Srgb:
      return vk::Format::eB8G8R8A8Srgb;
    case Format::eA2B10G10R10UnormPack32:
      return vk::Format::eA2B10G10R10UnormPack32;
    case Format::eA2R10G10B10UnormPack32:
      return vk::Format::eA2R10G10B10UnormPack32;
    case Format::eR16G16B16A16F:
      return vk::Format::eR16G16B16A16Sfloat;
    case Format::eR32G32B32A32F:
      return vk::Format::eR32G32B32A32Sfloat;
    case Format::eR32G32Sfloat:
      return vk::Format::eR32G32Sfloat;
    case Format::eR32Sfloat:
      return vk::Format::eR32Sfloat;
    case Format::eD32Sfloat:
      return vk::Format::eD32Sfloat;
    case Format::eD16Unorm:
      return vk::Format::eD16Unorm;
    case Format::eD32SfloatS8Uint:
      return vk::Format::eD32SfloatS8Uint;
    case Format::eR16G16F:
      return vk::Format::eR16G16Sfloat;
    case Format::eR8G8Unorm:
      return vk::Format::eR8G8Unorm;
    case Format::eR16Sfloat:
      return vk::Format::eR16Sfloat;
    default:
      hierro::log::warn("render", "to_vk: unmapped Format {}", static_cast<uint32_t>(f));
      return vk::Format::eUndefined;
  }
}

Format from_vk(vk::Format f) {
  switch (f) {
    case vk::Format::eUndefined:
      return Format::eUndefined;
    case vk::Format::eR8Unorm:
      return Format::eR8Unorm;
    case vk::Format::eR8G8B8A8Unorm:
      return Format::eR8G8B8A8Unorm;
    case vk::Format::eR8G8B8A8Srgb:
      return Format::eR8G8B8A8Srgb;
    case vk::Format::eB8G8R8A8Unorm:
      return Format::eB8G8R8A8Unorm;
    case vk::Format::eB8G8R8A8Srgb:
      return Format::eB8G8R8A8Srgb;
    case vk::Format::eA2B10G10R10UnormPack32:
      return Format::eA2B10G10R10UnormPack32;
    case vk::Format::eA2R10G10B10UnormPack32:
      return Format::eA2R10G10B10UnormPack32;
    case vk::Format::eR16G16B16A16Sfloat:
      return Format::eR16G16B16A16F;
    case vk::Format::eR32G32B32A32Sfloat:
      return Format::eR32G32B32A32F;
    case vk::Format::eR32G32Sfloat:
      return Format::eR32G32Sfloat;
    case vk::Format::eR32Sfloat:
      return Format::eR32Sfloat;
    case vk::Format::eD32Sfloat:
      return Format::eD32Sfloat;
    case vk::Format::eD16Unorm:
      return Format::eD16Unorm;
    case vk::Format::eD32SfloatS8Uint:
      return Format::eD32SfloatS8Uint;
    case vk::Format::eR16G16Sfloat:
      return Format::eR16G16F;
    case vk::Format::eR8G8Unorm:
      return Format::eR8G8Unorm;
    case vk::Format::eR16Sfloat:
      return Format::eR16Sfloat;
    default:
      hierro::log::warn("render", "from_vk: unmapped vk::Format {}", static_cast<int>(f));
      return Format::eUndefined;
  }
}

vk::SampleCountFlagBits to_vk(SampleCount samples) {
  switch (samples) {
    case SampleCount::e1:
      return vk::SampleCountFlagBits::e1;
    case SampleCount::e2:
      return vk::SampleCountFlagBits::e2;
    case SampleCount::e4:
      return vk::SampleCountFlagBits::e4;
    case SampleCount::e8:
      return vk::SampleCountFlagBits::e8;
  }
  return vk::SampleCountFlagBits::e1;
}

bool is_depth_vk_format(vk::Format f) {
  return f == vk::Format::eD32Sfloat || f == vk::Format::eD16Unorm || has_stencil_vk_format(f);
}

bool has_stencil_vk_format(vk::Format f) {
  return f == vk::Format::eD32SfloatS8Uint || f == vk::Format::eD24UnormS8Uint
    || f == vk::Format::eD16UnormS8Uint;
}

} // namespace hierro

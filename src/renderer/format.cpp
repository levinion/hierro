#include "hierro/types.hpp"
#include "hierro/renderer/format.hpp"
#include <vulkan/vulkan.hpp>

namespace hierro {

// ---- Format <-> vk::Format ----

vk::Format to_vk(Format f) {
  switch (f) {
    case Format::eUndefined:
      return vk::Format::eUndefined;
    case Format::eR8G8B8A8Unorm:
      return vk::Format::eR8G8B8A8Unorm;
    case Format::eR8G8B8A8Srgb:
      return vk::Format::eR8G8B8A8Srgb;
    case Format::eB8G8R8A8Unorm:
      return vk::Format::eB8G8R8A8Unorm;
    case Format::eB8G8R8A8Srgb:
      return vk::Format::eB8G8R8A8Srgb;
    case Format::eD32Sfloat:
      return vk::Format::eD32Sfloat;
    case Format::eD16Unorm:
      return vk::Format::eD16Unorm;
    case Format::eD32SfloatS8Uint:
      return vk::Format::eD32SfloatS8Uint;
    default:
      return vk::Format::eUndefined;
  }
}

Format from_vk(vk::Format f) {
  switch (f) {
    case vk::Format::eUndefined:
      return Format::eUndefined;
    case vk::Format::eR8G8B8A8Unorm:
      return Format::eR8G8B8A8Unorm;
    case vk::Format::eR8G8B8A8Srgb:
      return Format::eR8G8B8A8Srgb;
    case vk::Format::eB8G8R8A8Unorm:
      return Format::eB8G8R8A8Unorm;
    case vk::Format::eB8G8R8A8Srgb:
      return Format::eB8G8R8A8Srgb;
    case vk::Format::eD32Sfloat:
      return Format::eD32Sfloat;
    case vk::Format::eD16Unorm:
      return Format::eD16Unorm;
    case vk::Format::eD32SfloatS8Uint:
      return Format::eD32SfloatS8Uint;
    default:
      return Format::eUndefined;
  }
}

// ---- Samples <-> vk::SampleCountFlagBits ----

vk::SampleCountFlagBits to_vk(Samples s) {
  return static_cast<vk::SampleCountFlagBits>(static_cast<uint32_t>(s));
}

Samples from_vk(vk::SampleCountFlagBits s) {
  switch (s) {
    case vk::SampleCountFlagBits::e1:
      return Samples::e1;
    case vk::SampleCountFlagBits::e2:
      return Samples::e2;
    case vk::SampleCountFlagBits::e4:
      return Samples::e4;
    case vk::SampleCountFlagBits::e8:
      return Samples::e8;
    case vk::SampleCountFlagBits::e16:
      return Samples::e16;
    case vk::SampleCountFlagBits::e32:
      return Samples::e32;
    case vk::SampleCountFlagBits::e64:
      return Samples::e64;
    default:
      return Samples::e1;
  }
}

// ---- predicates ----

bool is_depth_vk_format(vk::Format f) {
  return f == vk::Format::eD32Sfloat || f == vk::Format::eD16Unorm
    || f == vk::Format::eD32SfloatS8Uint
    || f == vk::Format::eD24UnormS8Uint || f == vk::Format::eD16UnormS8Uint;
}

} // namespace hierro

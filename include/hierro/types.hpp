#pragma once
#include <cstdint>

namespace hierro {

// GpuAddress is an opaque uint64_t buffer-device-address, no vk:: exposure
using GpuAddress = uint64_t;

// maps internally to vk::Format, no vk header needed
enum class Format : uint32_t {
  eUndefined = 0,
  eR8G8B8A8Unorm,
  eR8G8B8A8Srgb,
  eB8G8R8A8Unorm,
  eB8G8R8A8Srgb,
  eD32Sfloat,
  eD16Unorm,
  eD32SfloatS8Uint,
};

// Per-mesh device addresses (bindless)
struct MeshAddress {
  GpuAddress verts = 0;
  GpuAddress indices = 0;
  uint32_t index_count = 0;
  uint32_t vertex_count = 0;
};

// MSAA sample count; numeric values mirror VkSampleCountFlagBits for
// trivial static_cast at the Vulkan boundary (see format.hpp)
enum class Samples : uint32_t {
  e1 = 1,
  e2 = 2,
  e4 = 4,
  e8 = 8,
  e16 = 16,
  e32 = 32,
  e64 = 64,
};


} // namespace hierro

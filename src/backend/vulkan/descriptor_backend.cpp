#include "backend/vulkan/descriptor_backend.hpp"
#include "descriptor_backend_internal.hpp"
#include "backend/vulkan/device.hpp"
#include "backend/vulkan/gpu_context.hpp"
#include "backend/vulkan/texture_internal.hpp"
#include <bit>

namespace hierro {
namespace {
  bool same_sampler(const vk::SamplerCreateInfo& a, const vk::SamplerCreateInfo& b) {
    return a.flags == b.flags && a.magFilter == b.magFilter && a.minFilter == b.minFilter
      && a.mipmapMode == b.mipmapMode && a.addressModeU == b.addressModeU
      && a.addressModeV == b.addressModeV && a.addressModeW == b.addressModeW
      && std::bit_cast<uint32_t>(a.mipLodBias) == std::bit_cast<uint32_t>(b.mipLodBias)
      && a.anisotropyEnable == b.anisotropyEnable
      && std::bit_cast<uint32_t>(a.maxAnisotropy) == std::bit_cast<uint32_t>(b.maxAnisotropy)
      && a.compareEnable == b.compareEnable && a.compareOp == b.compareOp
      && std::bit_cast<uint32_t>(a.minLod) == std::bit_cast<uint32_t>(b.minLod)
      && std::bit_cast<uint32_t>(a.maxLod) == std::bit_cast<uint32_t>(b.maxLod)
      && a.borderColor == b.borderColor && a.unnormalizedCoordinates == b.unnormalizedCoordinates;
  }
} // namespace

hierro::StatusOr<std::unique_ptr<DescriptorBackend>> DescriptorBackend::create(GpuContext& gpu) {
  if (!gpu.device) {
    return hierro::NotInitialized("DescriptorBackend::create: GPU device is null");
  }
  switch (gpu.device->binding_model) {
    case BindingModel::eDescriptorHeap:
      return create_descriptor_heap_backend(gpu);
    case BindingModel::eBindlessSet:
      return create_bindless_set_backend(gpu);
  }
  return hierro::Internal("DescriptorBackend::create: unknown binding model");
}

TextureHandles DescriptorBackend::alloc_texture(Texture& texture) {
  auto& impl = TextureInternal::get(texture);
  if (!impl.image) {
    return {};
  }
  uint32_t image_index = this->alloc_image(*impl.image);
  if (image_index == UINT32_MAX) {
    return {};
  }
  uint32_t sampler_index = this->alloc_sampler(impl.sampler_info);
  if (sampler_index == UINT32_MAX) {
    this->release_image_slot(image_index);
    return {};
  }
  return TextureHandles { image_index, sampler_index };
}

std::optional<uint32_t> DescriptorBackend::cached_sampler(const vk::SamplerCreateInfo& info) const {
  if (info.pNext != nullptr) {
    return std::nullopt;
  }
  for (const auto& [cached_info, index] : this->sampler_cache_) {
    if (same_sampler(cached_info, info)) {
      return index;
    }
  }
  return std::nullopt;
}

void DescriptorBackend::remember_sampler(const vk::SamplerCreateInfo& info, uint32_t index) {
  if (info.pNext == nullptr) {
    this->sampler_cache_.emplace_back(info, index);
  }
}

void DescriptorBackend::release_image_slot(uint32_t index) {
  (void)index;
}

} // namespace hierro

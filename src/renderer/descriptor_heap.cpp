#include "hierro/renderer/descriptor_heap.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include "renderer/vk_result.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <spdlog/spdlog.h>

namespace hierro {
namespace {
  bool checked_add(vk::DeviceSize a, vk::DeviceSize b, vk::DeviceSize& out) {
    if (a > std::numeric_limits<vk::DeviceSize>::max() - b) {
      return false;
    }
    out = a + b;
    return true;
  }

  bool checked_mul(vk::DeviceSize a, vk::DeviceSize b, vk::DeviceSize& out) {
    if (b != 0 && a > std::numeric_limits<vk::DeviceSize>::max() / b) {
      return false;
    }
    out = a * b;
    return true;
  }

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

  hierro::StatusOr<vk::DeviceSize> aligned_heap_range(
    vk::DeviceSize descriptor_size,
    vk::DeviceSize descriptor_count,
    vk::DeviceSize reserved_size,
    vk::DeviceSize max_size
  ) {
    vk::DeviceSize descriptors = 0;
    vk::DeviceSize total = 0;
    if (
      !checked_mul(descriptor_size, descriptor_count, descriptors)
      || !checked_add(descriptors, reserved_size, total)
    ) {
      return hierro::ResourceExhausted("descriptor heap size overflow");
    }
    if (total > max_size) {
      return hierro::ResourceExhausted("descriptor heap exceeds device maximum heap size");
    }
    return total;
  }
} // namespace

hierro::StatusOr<std::unique_ptr<DescriptorHeap>> DescriptorHeap::init(Renderer& renderer) {
  auto heap = std::make_unique<DescriptorHeap>(renderer);

  auto properties = renderer.device->physical_device.getProperties2<
    vk::PhysicalDeviceProperties2,
    vk::PhysicalDeviceDescriptorHeapPropertiesEXT>();
  heap->properties_ = properties.get<vk::PhysicalDeviceDescriptorHeapPropertiesEXT>();

  auto make_buffer = [&](
                       vk::DeviceSize descriptor_size,
                       vk::DeviceSize descriptor_count,
                       vk::DeviceSize reserved_size,
                       vk::DeviceSize max_heap_size,
                       vk::DeviceSize alignment,
                       std::unique_ptr<Buffer>& buffer,
                       vk::DeviceSize& base_offset,
                       vk::DeviceSize& range_size,
                       const char* name
                     ) -> hierro::Status {
    if (alignment == 0 || (alignment & (alignment - 1)) != 0) {
      return hierro::DeviceError(std::string(name) + ": invalid heap address alignment");
    }
    ASSIGN_OR_RETURN(
      range_size,
      aligned_heap_range(descriptor_size, descriptor_count, reserved_size, max_heap_size)
    );
    vk::DeviceSize buffer_size = 0;
    if (!checked_add(range_size, alignment - 1, buffer_size)) {
      return hierro::ResourceExhausted(std::string(name) + ": aligned heap allocation overflows");
    }
    ASSIGN_OR_RETURN(
      buffer,
      Buffer::init(
        renderer,
        vk::BufferCreateInfo()
          .setSize(buffer_size)
          .setUsage(
            vk::BufferUsageFlagBits::eDescriptorHeapEXT
            | vk::BufferUsageFlagBits::eShaderDeviceAddress
          )
          .setSharingMode(vk::SharingMode::eExclusive)
      )
    );
    if (buffer->mapped().empty()) {
      return hierro::DeviceError(std::string(name) + ": heap buffer is not host-visible");
    }
    const vk::DeviceSize address = buffer->get_address();
    if (address == 0 || address > std::numeric_limits<vk::DeviceSize>::max() - (alignment - 1)) {
      return hierro::DeviceError(std::string(name) + ": invalid heap buffer device address");
    }
    const vk::DeviceSize aligned_address = (address + alignment - 1) & ~(alignment - 1);
    base_offset = aligned_address - address;
    if (base_offset > buffer->size() || range_size > buffer->size() - base_offset) {
      return hierro::Internal(std::string(name) + ": aligned heap range exceeds buffer");
    }
    renderer.device->set_name(buffer->buffer, name);
    return hierro::Ok();
  };

  RETURN_IF_ERROR(make_buffer(
    heap->properties_.imageDescriptorSize,
    heap->resource_descriptor_limit_,
    heap->properties_.minResourceHeapReservedRange,
    heap->properties_.maxResourceHeapSize,
    heap->properties_.resourceHeapAlignment,
    heap->resource_heap_buffer,
    heap->resource_heap_offset_,
    heap->resource_heap_range_size_,
    "heap:resource"
  ));
  RETURN_IF_ERROR(make_buffer(
    heap->properties_.samplerDescriptorSize,
    heap->sampler_descriptor_limit_,
    heap->properties_.minSamplerHeapReservedRange,
    heap->properties_.maxSamplerHeapSize,
    heap->properties_.samplerHeapAlignment,
    heap->sampler_heap_buffer,
    heap->sampler_heap_offset_,
    heap->sampler_heap_range_size_,
    "heap:sampler"
  ));
  spdlog::debug(
    "DescriptorHeap: imageSize={} samplerSize={} resHeap={} sampHeap={}",
    heap->properties_.imageDescriptorSize,
    heap->properties_.samplerDescriptorSize,
    heap->resource_heap_range_size_,
    heap->sampler_heap_range_size_
  );
  return heap;
}

void DescriptorHeap::bind(vk::raii::CommandBuffer& command_buffer) {
  auto resource_heap_info =
    vk::BindHeapInfoEXT()
      .setHeapRange(
        { this->resource_heap_buffer->get_address() + this->resource_heap_offset_,
          this->resource_heap_range_size_ }
      )
      .setReservedRangeOffset(
        this->resource_heap_range_size_ - this->properties_.minResourceHeapReservedRange
      )
      .setReservedRangeSize(this->properties_.minResourceHeapReservedRange);
  command_buffer.bindResourceHeapEXT(resource_heap_info);
  auto sampler_heap_info =
    vk::BindHeapInfoEXT()
      .setHeapRange(
        { this->sampler_heap_buffer->get_address() + this->sampler_heap_offset_,
          this->sampler_heap_range_size_ }
      )
      .setReservedRangeOffset(
        this->sampler_heap_range_size_ - this->properties_.minSamplerHeapReservedRange
      )
      .setReservedRangeSize(this->properties_.minSamplerHeapReservedRange);
  command_buffer.bindSamplerHeapEXT(sampler_heap_info);
}

uint32_t DescriptorHeap::alloc_image(vk::ImageViewCreateInfo info) {
  return this->alloc_resource(vk::DescriptorType::eSampledImage, info);
}

uint32_t DescriptorHeap::alloc_storage_image(vk::ImageViewCreateInfo info) {
  return this->alloc_resource(vk::DescriptorType::eStorageImage, info);
}

uint32_t DescriptorHeap::alloc_resource(vk::DescriptorType type, vk::ImageViewCreateInfo info) {
  if (this->resource_index_ >= this->resource_descriptor_limit_) {
    spdlog::error("DescriptorHeap resource overflow (limit {})", this->resource_descriptor_limit_);
    return UINT32_MAX;
  }
  const uint32_t index = this->resource_index_++;
  auto status = this->write_resource(index, type, info);
  if (!status) {
    --this->resource_index_;
    spdlog::error("DescriptorHeap resource write failed: {}", status.error().message);
    return UINT32_MAX;
  }
  return index;
}

hierro::Status DescriptorHeap::write_resource(
  uint32_t index,
  vk::DescriptorType type,
  vk::ImageViewCreateInfo info
) {
  if (index >= this->resource_descriptor_limit_) {
    return hierro::ResourceExhausted("DescriptorHeap resource index out of range");
  }
  auto mapped = this->resource_heap_buffer->mapped();
  if (mapped.empty()) {
    return hierro::NotInitialized("DescriptorHeap: resource heap unmapped");
  }
  const size_t offset = static_cast<size_t>(this->resource_heap_offset_)
    + size_t(index) * this->properties_.imageDescriptorSize;
  const size_t size = this->properties_.imageDescriptorSize;
  if (offset > mapped.size() || size > mapped.size() - offset) {
    return hierro::Internal("DescriptorHeap: resource descriptor range exceeds mapped buffer");
  }
  auto layout = type == vk::DescriptorType::eStorageImage ? vk::ImageLayout::eGeneral
                                                          : vk::ImageLayout::eShaderReadOnlyOptimal;
  auto image = vk::ImageDescriptorInfoEXT().setPView(&info).setLayout(layout);
  auto descriptor_data = vk::ResourceDescriptorDataEXT().setPImage(&image);
  auto descriptor_info = vk::ResourceDescriptorInfoEXT().setType(type).setData(descriptor_data);
  auto heap_address_range =
    vk::HostAddressRangeEXT().setAddress(mapped.data() + offset).setSize(size);
  VK_RETURN_IF_ERROR(this->renderer_->device->device
                       .writeResourceDescriptorsEXT({ descriptor_info }, { heap_address_range }));
  // Host writes require a flush on non-coherent memory.
  return this->resource_heap_buffer->flush(offset, size);
}

hierro::Status DescriptorHeap::update_image(uint32_t index, vk::ImageViewCreateInfo info) {
  if (index >= this->resource_index_) {
    return hierro::InvalidArgument("DescriptorHeap::update_image: slot was not allocated");
  }
  return this->write_resource(index, vk::DescriptorType::eSampledImage, info);
}

hierro::Status DescriptorHeap::update_storage_image(uint32_t index, vk::ImageViewCreateInfo info) {
  if (index >= this->resource_index_) {
    return hierro::InvalidArgument("DescriptorHeap::update_storage_image: slot was not allocated");
  }
  return this->write_resource(index, vk::DescriptorType::eStorageImage, info);
}

uint32_t DescriptorHeap::alloc_sampler(vk::SamplerCreateInfo info) {
  if (info.pNext == nullptr) {
    for (const auto& [cached_info, index] : this->sampler_cache_) {
      if (same_sampler(cached_info, info)) {
        return index;
      }
    }
  }
  if (this->sampler_index_ >= this->sampler_descriptor_limit_) {
    spdlog::error("DescriptorHeap sampler overflow (limit {})", this->sampler_descriptor_limit_);
    return UINT32_MAX;
  }
  const uint32_t index = this->sampler_index_++;
  auto status = this->write_sampler(index, info);
  if (!status) {
    --this->sampler_index_;
    spdlog::error("DescriptorHeap sampler write failed: {}", status.error().message);
    return UINT32_MAX;
  }
  if (info.pNext == nullptr) {
    this->sampler_cache_.emplace_back(info, index);
  }
  return index;
}

hierro::Status DescriptorHeap::write_sampler(uint32_t index, vk::SamplerCreateInfo info) {
  if (index >= this->sampler_descriptor_limit_) {
    return hierro::ResourceExhausted("DescriptorHeap sampler index out of range");
  }
  auto mapped = this->sampler_heap_buffer->mapped();
  if (mapped.empty()) {
    return hierro::NotInitialized("DescriptorHeap: sampler heap unmapped");
  }
  const size_t offset = static_cast<size_t>(this->sampler_heap_offset_)
    + size_t(index) * this->properties_.samplerDescriptorSize;
  const size_t size = this->properties_.samplerDescriptorSize;
  if (offset > mapped.size() || size > mapped.size() - offset) {
    return hierro::Internal("DescriptorHeap: sampler descriptor range exceeds mapped buffer");
  }
  auto heap_address_range =
    vk::HostAddressRangeEXT().setAddress(mapped.data() + offset).setSize(size);
  VK_RETURN_IF_ERROR(
    this->renderer_->device->device.writeSamplerDescriptorsEXT({ info }, { heap_address_range })
  );
  return this->sampler_heap_buffer->flush(offset, size);
}

TextureHandles DescriptorHeap::alloc_texture(Texture& texture) {
  uint32_t t = this->alloc_image(texture.image->image_view_info);
  if (t == UINT32_MAX) {
    return {};
  }
  uint32_t s = this->alloc_sampler(texture.sampler_info);
  if (s == UINT32_MAX) {
    // The next image allocation overwrites this slot.
    this->resource_index_ = t;
    return {};
  }
  return { t, s };
}

} // namespace hierro

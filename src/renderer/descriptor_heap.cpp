#include "hierro/renderer/descriptor_heap.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include <algorithm>
#include <spdlog/spdlog.h>

namespace hierro {
hierro::StatusOr<std::unique_ptr<DescriptorHeap>> DescriptorHeap::init(Renderer& renderer) {
  auto heap = std::make_unique<DescriptorHeap>(renderer);

  auto properties = renderer.device->physical_device.getProperties2<
    vk::PhysicalDeviceProperties2,
    vk::PhysicalDeviceDescriptorHeapPropertiesEXT>();
  heap->properties_ = properties.get<vk::PhysicalDeviceDescriptorHeapPropertiesEXT>();
  VkDeviceSize resHeapSize =
    heap->properties_.imageDescriptorSize * heap->resource_descriptor_limit_
    + heap->properties_.minResourceHeapReservedRange;
  VkDeviceSize sampHeapSize =
    heap->properties_.samplerDescriptorSize * heap->sampler_descriptor_limit_
    + heap->properties_.minSamplerHeapReservedRange;
  spdlog::debug(
    "DescriptorHeap: imageSize={} samplerSize={} resHeap={} sampHeap={}",
    heap->properties_.imageDescriptorSize,
    heap->properties_.samplerDescriptorSize,
    resHeapSize,
    sampHeapSize
  );
  ASSIGN_OR_RETURN(
    heap->resource_heap_buffer,
    Buffer::init(
      renderer,
      vk::BufferCreateInfo()
        .setSize(resHeapSize)
        .setUsage(
          vk::BufferUsageFlagBits::eDescriptorHeapEXT
          | vk::BufferUsageFlagBits::eShaderDeviceAddress
        )
        .setSharingMode(vk::SharingMode::eExclusive)

    )
  );
  ASSIGN_OR_RETURN(
    heap->sampler_heap_buffer,
    Buffer::init(
      renderer,
      vk::BufferCreateInfo()
        .setSize(sampHeapSize)
        .setUsage(
          vk::BufferUsageFlagBits::eDescriptorHeapEXT
          | vk::BufferUsageFlagBits::eShaderDeviceAddress
        )
        .setSharingMode(vk::SharingMode::eExclusive)
    )
  );
  if (heap->resource_heap_buffer->mapped().empty()) {
    return hierro::DeviceError("descriptor resource heap is not host-visible");
  }
  if (heap->sampler_heap_buffer->mapped().empty()) {
    return hierro::DeviceError("descriptor sampler heap is not host-visible");
  }
  std::ranges::fill(heap->resource_heap_buffer->mapped(), uint8_t(0));
  std::ranges::fill(heap->sampler_heap_buffer->mapped(), uint8_t(0));
  renderer.device->set_name(heap->resource_heap_buffer->buffer, "heap:resource");
  renderer.device->set_name(heap->sampler_heap_buffer->buffer, "heap:sampler");

  return heap;
}

void DescriptorHeap::bind(vk::raii::CommandBuffer& command_buffer) {
  auto resource_heap_info =
    vk::BindHeapInfoEXT()
      .setHeapRange(
        { this->resource_heap_buffer->get_address(), this->resource_heap_buffer->size() }
      )
      .setReservedRangeOffset(
        this->resource_heap_buffer->size() - this->properties_.minResourceHeapReservedRange
      )
      .setReservedRangeSize(this->properties_.minResourceHeapReservedRange);
  command_buffer.bindResourceHeapEXT(resource_heap_info);
  auto sampler_heap_info =
    vk::BindHeapInfoEXT()
      .setHeapRange({ this->sampler_heap_buffer->get_address(), this->sampler_heap_buffer->size() })
      .setReservedRangeOffset(
        this->sampler_heap_buffer->size() - this->properties_.minSamplerHeapReservedRange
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
  const size_t offset = size_t(index) * this->properties_.imageDescriptorSize;
  const size_t size = this->properties_.imageDescriptorSize;
  auto layout = type == vk::DescriptorType::eStorageImage
    ? vk::ImageLayout::eGeneral
    : vk::ImageLayout::eShaderReadOnlyOptimal;
  auto image = vk::ImageDescriptorInfoEXT().setPView(&info).setLayout(layout);
  auto descriptor_data = vk::ResourceDescriptorDataEXT().setPImage(&image);
  auto descriptor_info = vk::ResourceDescriptorInfoEXT().setType(type).setData(descriptor_data);
  auto heap_address_range = vk::HostAddressRangeEXT()
                              .setAddress(mapped.data() + offset)
                              .setSize(size);
  this->renderer_->device->device.writeResourceDescriptorsEXT(
    { descriptor_info },
    { heap_address_range }
  );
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
  const size_t offset = size_t(index) * this->properties_.samplerDescriptorSize;
  const size_t size = this->properties_.samplerDescriptorSize;
  auto heap_address_range = vk::HostAddressRangeEXT()
                              .setAddress(mapped.data() + offset)
                              .setSize(size);
  this->renderer_->device->device.writeSamplerDescriptorsEXT({ info }, { heap_address_range });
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

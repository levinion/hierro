#include "hierro/renderer/descriptor_heap.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include <cstring>

namespace hierro {
absl::StatusOr<std::unique_ptr<DescriptorHeap>>
DescriptorHeap::init(Renderer* renderer) {
  auto heap = std::make_unique<DescriptorHeap>(renderer);

  auto properties = renderer->device->physical_device.getProperties2<
    vk::PhysicalDeviceProperties2,
    vk::PhysicalDeviceDescriptorHeapPropertiesEXT>();
  heap->properties =
    properties.get<vk::PhysicalDeviceDescriptorHeapPropertiesEXT>();

  ASSIGN_OR_RETURN(
    heap->resource_heap_buffer,
    Buffer::init(
      renderer,
      vk::BufferCreateInfo()
        .setSize(
          heap->properties.imageDescriptorSize * heap->resource_descriptor_limit
        )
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
        .setSize(
          heap->properties.samplerDescriptorSize * heap->sampler_descriptor_limit
        )
        .setUsage(
          vk::BufferUsageFlagBits::eDescriptorHeapEXT
          | vk::BufferUsageFlagBits::eShaderDeviceAddress
        )
        .setSharingMode(vk::SharingMode::eExclusive)
    )
  );
  // ponytail: zero heap to avoid validation scanning garbage as PRESENT descriptors; clear if heap grows large
  memset(heap->resource_heap_buffer->get_mapped_data(), 0, heap->resource_heap_buffer->get_size());
  memset(heap->sampler_heap_buffer->get_mapped_data(), 0, heap->sampler_heap_buffer->get_size());

  return heap;
}

void DescriptorHeap::bind(vk::raii::CommandBuffer& command_buffer) {
  auto resource_heap_info =
    vk::BindHeapInfoEXT()
      .setHeapRange(
        { this->resource_heap_buffer->get_address(),
          this->resource_heap_buffer->get_size() }
      )
      .setReservedRangeOffset(
        this->resource_heap_buffer->get_size()
        - this->properties.minResourceHeapReservedRange
      )
      .setReservedRangeSize(this->properties.minResourceHeapReservedRange);
  command_buffer.bindResourceHeapEXT(resource_heap_info);
  auto sampler_heap_info =
    vk::BindHeapInfoEXT()
      .setHeapRange(
        { this->sampler_heap_buffer->get_address(),
          this->sampler_heap_buffer->get_size() }
      )
      .setReservedRangeOffset(
        this->sampler_heap_buffer->get_size()
        - this->properties.minSamplerHeapReservedRange
      )
      .setReservedRangeSize(this->properties.minSamplerHeapReservedRange);
  command_buffer.bindSamplerHeapEXT(sampler_heap_info);
}

uint32_t DescriptorHeap::alloc_image(vk::ImageViewCreateInfo info) {
  auto index = this->resoruce_index++;

  auto sampled_image = vk::ImageDescriptorInfoEXT().setPView(&info).setLayout(
    vk::ImageLayout::eGeneral
  );
  auto descriptor_data =
    vk::ResourceDescriptorDataEXT().setPImage(&sampled_image);
  auto descriptor_info = vk::ResourceDescriptorInfoEXT()
                           .setType(vk::DescriptorType::eSampledImage)
                           .setData(descriptor_data);

  auto heap_address_range = vk::HostAddressRangeEXT()
                              .setAddress(
                                this->resource_heap_buffer->get_mapped_data()
                                + (index * this->properties.imageDescriptorSize)
                              )
                              .setSize(this->properties.imageDescriptorSize);

  this->renderer->device->device.writeResourceDescriptorsEXT(
    { descriptor_info },
    { heap_address_range }
  );

  return index;
}

uint32_t DescriptorHeap::alloc_sampler(vk::SamplerCreateInfo info) {
  auto index = this->sampler_index++;

  auto heap_address_range =
    vk::HostAddressRangeEXT()
      .setAddress(
        this->sampler_heap_buffer->get_mapped_data()
        + (index * this->properties.samplerDescriptorSize)
      )
      .setSize(this->properties.samplerDescriptorSize);

  this->renderer->device->device.writeSamplerDescriptorsEXT(
    { info },
    { heap_address_range }
  );

  return index;
}

std::pair<uint32_t, uint32_t> DescriptorHeap::alloc_texture(Texture& texture) {
  return { this->alloc_image(texture.image->image_view_info),
           this->alloc_sampler(texture.sampler_info) };
}

} // namespace hierro

#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/renderer.hpp"

namespace hierro {

Buffer::Buffer(Renderer* renderer_) :
  renderer(renderer_),
  allocator(renderer_->allocator) {}

absl::StatusOr<std::unique_ptr<Buffer>>
Buffer::init(Renderer* renderer_, vk::BufferCreateInfo info) {
  auto buffer = std::make_unique<Buffer>(renderer_);

  auto alloc_info = VmaAllocationCreateInfo();
  alloc_info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
    | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT
    | VMA_ALLOCATION_CREATE_MAPPED_BIT;
  alloc_info.usage = VMA_MEMORY_USAGE_AUTO;

  auto vk_buffer = VkBuffer();

  auto result = vmaCreateBuffer(
    buffer->allocator->allocator,
    info,
    &alloc_info,
    &vk_buffer,
    &buffer->allocation,
    &buffer->alloc_info
  );

  if (result != VK_SUCCESS) {
    return absl::InternalError("failed to alloc buffer");
  }

  buffer->buffer = vk::Buffer(vk_buffer);

  return buffer;
}

void Buffer::write(const void* data, size_t size) {
  memcpy(this->alloc_info.pMappedData, data, size);
}

Buffer::~Buffer() {
  if (this->buffer && this->allocator)
    vmaDestroyBuffer(
      this->allocator->allocator,
      this->buffer,
      this->allocation
    );
}

GpuAddress Buffer::get_address() {
  auto address_info = vk::BufferDeviceAddressInfo().setBuffer(this->buffer);
  return static_cast<GpuAddress>(
    this->renderer->device->device.getBufferAddress(address_info)
  );
}

vk::DeviceSize Buffer::get_size() {
  return this->alloc_info.size;
}

uint8_t* Buffer::get_mapped_data() {
  return static_cast<uint8_t*>(this->alloc_info.pMappedData);
}

} // namespace hierro

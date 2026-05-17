#include "hierro/renderer/buffer.hpp"

namespace hierro {

absl::StatusOr<std::unique_ptr<Buffer>> Buffer::init(
  std::shared_ptr<Allocator> allocator,
  const VkBufferCreateInfo* buffer_info
) {
  auto buffer = std::make_unique<Buffer>();
  buffer->allocator = allocator;
  buffer->alloc_info = new VmaAllocationInfo();

  auto alloc_info = VmaAllocationCreateInfo();
  alloc_info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
    | VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT
    | VMA_ALLOCATION_CREATE_MAPPED_BIT;
  alloc_info.usage = VMA_MEMORY_USAGE_AUTO;

  auto vk_buffer = VkBuffer();

  auto result = vmaCreateBuffer(
    allocator->allocator,
    buffer_info,
    &alloc_info,
    &vk_buffer,
    &buffer->allocation,
    buffer->alloc_info
  );

  if (result != VK_SUCCESS) {
    return absl::InternalError("failed to alloc buffer");
  }

  buffer->buffer = vk::Buffer(vk_buffer);

  return buffer;
}

void Buffer::write(const void* data, size_t size) {
  memcpy(this->alloc_info->pMappedData, data, size);
}

Buffer::~Buffer() {
  if (this->buffer)
    this->allocator->destroy(this->buffer, this->allocation);
  if (this->alloc_info)
    delete this->alloc_info;
}
}; // namespace hierro

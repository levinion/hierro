#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/renderer.hpp"
#include <cstring>

namespace hierro {

Buffer::Buffer(Renderer& renderer_) : renderer_(&renderer_), allocator_(renderer_.allocator) {}

hierro::StatusOr<std::unique_ptr<Buffer>>
Buffer::init(Renderer& renderer_, vk::BufferCreateInfo info, HostAccess access) {
  auto buffer = std::make_unique<Buffer>(renderer_);

  // Must stay host-visible: callers rely on mapped() being non-empty
  // (transient ring, descriptor heaps, staging, readback). Do NOT add
  // ALLOW_TRANSFER_INSTEAD here — that lets VMA return non-mappable memory.
  auto alloc_info = VmaAllocationCreateInfo();
  alloc_info.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT
    | (access == HostAccess::eRandom ? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT
                                     : VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
  alloc_info.usage = VMA_MEMORY_USAGE_AUTO;

  auto vk_buffer = VkBuffer();

  auto result = vmaCreateBuffer(
    buffer->allocator_->allocator,
    info,
    &alloc_info,
    &vk_buffer,
    &buffer->allocation_,
    &buffer->alloc_info_
  );

  if (result != VK_SUCCESS) {
    return hierro::ResourceExhausted("failed to alloc buffer");
  }

  buffer->buffer = vk::Buffer(vk_buffer);

  return buffer;
}

hierro::Status Buffer::write(const void* data, size_t size) {
  return this->write(0, data, size);
}

hierro::Status Buffer::write(size_t offset, const void* data, size_t size) {
  if (
    size > static_cast<size_t>(this->alloc_info_.size) || offset > size_t(this->alloc_info_.size)
    || offset + size > size_t(this->alloc_info_.size)
  ) {
    return hierro::ResourceExhausted(
      "Buffer::write: " + std::to_string(size) + " bytes at " + std::to_string(offset) + " into "
      + std::to_string(this->alloc_info_.size) + "-byte buffer"
    );
  }
  if (size > 0) {
    if (!data || !this->alloc_info_.pMappedData) {
      return hierro::InvalidArgument("Buffer::write: null pointer");
    }
    memcpy(static_cast<char*>(this->alloc_info_.pMappedData) + offset, data, size);
  }
  // Required on non-coherent memory; no-op on coherent.
  VkResult result =
    vmaFlushAllocation(this->allocator_->allocator, this->allocation_, 0, VK_WHOLE_SIZE);
  if (result != VK_SUCCESS) {
    return hierro::DeviceError("Buffer::write flush failed: " + std::to_string((int)result));
  }
  return hierro::Ok();
}

hierro::Status Buffer::invalidate() {
  if (!this->allocator_ || !this->allocation_) {
    return hierro::NotInitialized("Buffer::invalidate: not allocated");
  }
  VkResult result =
    vmaInvalidateAllocation(this->allocator_->allocator, this->allocation_, 0, VK_WHOLE_SIZE);
  if (result != VK_SUCCESS) {
    return hierro::DeviceError("Buffer::invalidate failed: " + std::to_string((int)result));
  }
  return hierro::Ok();
}

Buffer::~Buffer() {
  if (this->buffer && this->allocator_)
    vmaDestroyBuffer(this->allocator_->allocator, this->buffer, this->allocation_);
}

hierro::StatusOr<std::unique_ptr<Buffer>>
Buffer::init_device_local(Renderer& renderer_, vk::BufferCreateInfo info) {
  auto buffer = std::make_unique<Buffer>(renderer_);

  auto alloc_info = VmaAllocationCreateInfo();
  alloc_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

  auto vk_buffer = VkBuffer();
  auto result = vmaCreateBuffer(
    buffer->allocator_->allocator,
    info,
    &alloc_info,
    &vk_buffer,
    &buffer->allocation_,
    &buffer->alloc_info_
  );
  if (result != VK_SUCCESS) {
    return hierro::ResourceExhausted("failed to alloc device-local buffer");
  }
  buffer->buffer = vk::Buffer(vk_buffer);
  return buffer;
}

hierro::Status Buffer::flush(size_t offset, size_t size) {
  if (!this->allocator_ || !this->allocation_) {
    return hierro::NotInitialized("Buffer::flush: not allocated");
  }
  if (size == 0) {
    return hierro::Ok();
  }
  size_t capacity = static_cast<size_t>(this->alloc_info_.size);
  if (offset > capacity || size > capacity - offset) {
    return hierro::ResourceExhausted("Buffer::flush: range out of bounds");
  }
  VkResult result =
    vmaFlushAllocation(this->allocator_->allocator, this->allocation_, offset, size);
  if (result != VK_SUCCESS) {
    return hierro::DeviceError("Buffer::flush failed: " + std::to_string((int)result));
  }
  return hierro::Ok();
}

GpuAddress Buffer::get_address() const {
  auto address_info = vk::BufferDeviceAddressInfo().setBuffer(this->buffer);
  return static_cast<GpuAddress>(this->renderer_->device->device.getBufferAddress(address_info));
}

vk::DeviceSize Buffer::size() const {
  return this->alloc_info_.size;
}

std::span<uint8_t> Buffer::mapped() {
  if (!this->alloc_info_.pMappedData) {
    return {};
  }
  return { static_cast<uint8_t*>(this->alloc_info_.pMappedData),
           static_cast<size_t>(this->alloc_info_.size) };
}

std::span<const uint8_t> Buffer::mapped() const {
  if (!this->alloc_info_.pMappedData) {
    return {};
  }
  return { static_cast<const uint8_t*>(this->alloc_info_.pMappedData),
           static_cast<size_t>(this->alloc_info_.size) };
}

} // namespace hierro

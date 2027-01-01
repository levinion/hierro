#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/vulkan/device/gpu_context.hpp"
#include "hierro/render/vulkan/graph/renderer_internal.hpp"
#include <cstring>

namespace hierro {

BufferInternal::BufferInternal(GpuContext& gpu) : gpu_(&gpu), allocator_(gpu.allocator) {}

hierro::StatusOr<std::unique_ptr<BufferInternal>>
BufferInternal::init(GpuContext& gpu, vk::BufferCreateInfo info, HostAccess access) {
  auto buffer = std::make_unique<BufferInternal>(gpu);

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
  buffer->size_ = info.size;
  if ((info.usage & vk::BufferUsageFlagBits::eShaderDeviceAddress) != vk::BufferUsageFlags {}) {
    buffer->address_ = static_cast<GpuAddress>(
      gpu.device->device.getBufferAddress(
        vk::BufferDeviceAddressInfo().setBuffer(buffer->buffer)
      )
    );
  }

  return buffer;
}

hierro::Status BufferInternal::write(const void* data, size_t size) {
  return this->write(0, data, size);
}

hierro::Status BufferInternal::write(size_t offset, const void* data, size_t size) {
  if (offset > this->size_ || size > this->size_ - offset) {
    return hierro::ResourceExhausted(
      "Buffer::write: " + std::to_string(size) + " bytes at " + std::to_string(offset) + " into "
      + std::to_string(this->size_) + "-byte buffer"
    );
  }
  if (size == 0) {
    return hierro::Ok();
  }
  if (!data || !this->alloc_info_.pMappedData) {
    return hierro::InvalidArgument("Buffer::write: null pointer");
  }
  memcpy(static_cast<char*>(this->alloc_info_.pMappedData) + offset, data, size);
  // Required on non-coherent memory; no-op on coherent.
  VkResult result =
    vmaFlushAllocation(this->allocator_->allocator, this->allocation_, offset, size);
  if (result != VK_SUCCESS) {
    return hierro::DeviceError("Buffer::write flush failed: " + std::to_string((int)result));
  }
  return hierro::Ok();
}

hierro::Status BufferInternal::invalidate() {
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

BufferInternal::~BufferInternal() {
  if (this->buffer && this->allocator_)
    vmaDestroyBuffer(this->allocator_->allocator, this->buffer, this->allocation_);
}

hierro::StatusOr<std::unique_ptr<BufferInternal>>
BufferInternal::init_device_local(GpuContext& gpu, vk::BufferCreateInfo info) {
  auto buffer = std::make_unique<BufferInternal>(gpu);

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
  buffer->size_ = info.size;
  if ((info.usage & vk::BufferUsageFlagBits::eShaderDeviceAddress) != vk::BufferUsageFlags {}) {
    buffer->address_ = static_cast<GpuAddress>(
      gpu.device->device.getBufferAddress(
        vk::BufferDeviceAddressInfo().setBuffer(buffer->buffer)
      )
    );
  }
  return buffer;
}

hierro::Status BufferInternal::flush(size_t offset, size_t size) {
  if (!this->allocator_ || !this->allocation_) {
    return hierro::NotInitialized("Buffer::flush: not allocated");
  }
  if (size == 0) {
    return hierro::Ok();
  }
  size_t capacity = static_cast<size_t>(this->size_);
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

GpuAddress BufferInternal::get_address() const {
  return this->address_;
}

vk::DeviceSize BufferInternal::size() const {
  return this->size_;
}

std::span<uint8_t> BufferInternal::mapped() {
  if (!this->alloc_info_.pMappedData) {
    return {};
  }
  return { static_cast<uint8_t*>(this->alloc_info_.pMappedData), static_cast<size_t>(this->size_) };
}

std::span<const uint8_t> BufferInternal::mapped() const {
  if (!this->alloc_info_.pMappedData) {
    return {};
  }
  return { static_cast<const uint8_t*>(this->alloc_info_.pMappedData),
           static_cast<size_t>(this->size_) };
}

} // namespace hierro

namespace hierro {

Buffer::Buffer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Buffer::~Buffer() = default;

Buffer::Buffer(Buffer&&) noexcept = default;

Buffer& Buffer::operator=(Buffer&&) noexcept = default;

hierro::StatusOr<std::unique_ptr<Buffer>> create_buffer(GpuContext& gpu, BufferDesc desc) {
  if (desc.size == 0) {
    return hierro::InvalidArgument("Buffer::create: size must be non-zero");
  }
  vk::BufferUsageFlags usage {};
  if (has_flag(desc.usage, BufferUsage::eStorage)) {
    usage |= vk::BufferUsageFlagBits::eStorageBuffer;
  }
  if (has_flag(desc.usage, BufferUsage::eUniform)) {
    usage |= vk::BufferUsageFlagBits::eUniformBuffer;
  }
  if (has_flag(desc.usage, BufferUsage::eTransferSrc)) {
    usage |= vk::BufferUsageFlagBits::eTransferSrc;
  }
  if (has_flag(desc.usage, BufferUsage::eTransferDst)) {
    usage |= vk::BufferUsageFlagBits::eTransferDst;
  }
  if (has_flag(desc.usage, BufferUsage::eDeviceAddress)) {
    usage |= vk::BufferUsageFlagBits::eShaderDeviceAddress;
  }
  if (has_flag(desc.usage, BufferUsage::eIndirect)) {
    usage |= vk::BufferUsageFlagBits::eIndirectBuffer;
  }
  if (usage == vk::BufferUsageFlags {}) {
    return hierro::InvalidArgument("Buffer::create: no usage flags selected");
  }

  auto info = vk::BufferCreateInfo().setSize(desc.size).setUsage(usage);
  auto impl = std::make_unique<Buffer::Impl>();
  if (desc.host_visible) {
    auto access = desc.host_random_access ? BufferInternal::HostAccess::eRandom
                                          : BufferInternal::HostAccess::eSequentialWrite;
    HIERRO_ASSIGN_OR_RETURN(impl->buffer, BufferInternal::init(gpu, info, access));
  } else {
    HIERRO_ASSIGN_OR_RETURN(impl->buffer, BufferInternal::init_device_local(gpu, info));
  }
  return BufferInternalAccess::create(std::move(impl));
}

std::unique_ptr<Buffer> BufferInternalAccess::create(std::unique_ptr<Buffer::Impl> impl) {
  return std::unique_ptr<Buffer>(new Buffer(std::move(impl)));
}

hierro::StatusOr<std::unique_ptr<Buffer>> Buffer::create(Renderer& renderer, BufferDesc desc) {
  return create_buffer(RendererInternal::gpu(renderer), std::move(desc));
}

hierro::Status Buffer::write(const void* data, size_t size) {
  return this->impl_->buffer->write(data, size);
}

hierro::Status Buffer::write(size_t offset, const void* data, size_t size) {
  return this->impl_->buffer->write(offset, data, size);
}

hierro::Status Buffer::flush(size_t offset, size_t size) {
  return this->impl_->buffer->flush(offset, size);
}

hierro::Status Buffer::invalidate() {
  return this->impl_->buffer->invalidate();
}

GpuAddress Buffer::address() const {
  return this->impl_->buffer->get_address();
}

uint64_t Buffer::size() const {
  return this->impl_->buffer->size();
}

std::span<uint8_t> Buffer::mapped() {
  return this->impl_->buffer->mapped();
}

std::span<const uint8_t> Buffer::mapped() const {
  return this->impl_->buffer->mapped();
}

Buffer::Impl& BufferInternalAccess::get(Buffer& buffer) {
  return *buffer.impl_;
}

const Buffer::Impl& BufferInternalAccess::get(const Buffer& buffer) {
  return *buffer.impl_;
}

} // namespace hierro

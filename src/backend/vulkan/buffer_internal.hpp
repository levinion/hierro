#pragma once

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>
#include <span>
#include "backend/vulkan/allocator.hpp"
#include "hierro/renderer/buffer.hpp"
#include "hierro/status.hpp"
#include "hierro/types.hpp"

namespace hierro {

class GpuContext;

class BufferInternal {
public:
  // Prefer write-combined memory for uploads, cached memory for readbacks.
  enum class HostAccess {
    eSequentialWrite,
    eRandom,
  };

  explicit BufferInternal(GpuContext& gpu);

  static hierro::StatusOr<std::unique_ptr<BufferInternal>> init(
    GpuContext& gpu,
    vk::BufferCreateInfo info,
    HostAccess access = HostAccess::eSequentialWrite
  );
  // Device-local, never mapped.
  static hierro::StatusOr<std::unique_ptr<BufferInternal>>
  init_device_local(GpuContext& gpu, vk::BufferCreateInfo info);

  ~BufferInternal();

  // Bounds-checked, flushed for non-coherent memory.
  hierro::Status write(const void* data, size_t size);
  hierro::Status write(size_t offset, const void* data, size_t size);
  // Flush a sub-range previously written via mapped(). No-op on coherent.
  hierro::Status flush(size_t offset, size_t size);

  // Invalidates non-coherent host cache after GPU completion. Callers must also record a
  // GPU-to-HOST memory dependency before the fence; invalidation alone is not synchronization.
  hierro::Status invalidate();

  GpuAddress get_address() const;

  // Logical buffer size (not VMA's potentially larger allocation size).
  vk::DeviceSize size() const;
  // Persistently mapped allocation (empty when unmapped).
  std::span<uint8_t> mapped();
  std::span<const uint8_t> mapped() const;

  vk::Buffer buffer = nullptr;

private:
  friend class AccelerationStructure;

  GpuContext* gpu_ = nullptr;
  std::shared_ptr<Allocator> allocator_;
  VmaAllocation allocation_ = nullptr;
  VmaAllocationInfo alloc_info_;
  vk::DeviceSize size_ = 0;
};

struct Buffer::Impl {
  std::unique_ptr<BufferInternal> buffer;
};

struct BufferInternalAccess {
  static std::unique_ptr<Buffer> create(std::unique_ptr<Buffer::Impl> impl);
  static Buffer::Impl& get(Buffer& buffer);
  static const Buffer::Impl& get(const Buffer& buffer);
};

hierro::StatusOr<std::unique_ptr<Buffer>> create_buffer(GpuContext& gpu, BufferDesc desc);

} // namespace hierro

#pragma once

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>
#include <span>
#include "hierro/renderer/allocator.hpp"
#include "hierro/status.hpp"
#include "hierro/types.hpp"

namespace hierro {

class GpuContext;
class Renderer;

class Buffer {
public:
  // Prefer write-combined memory for uploads, cached memory for readbacks.
  enum class HostAccess {
    eSequentialWrite,
    eRandom,
  };

  Buffer(GpuContext& gpu);
  Buffer(Renderer& renderer);

  static hierro::StatusOr<std::unique_ptr<Buffer>> init(
    GpuContext& gpu,
    vk::BufferCreateInfo info,
    HostAccess access = HostAccess::eSequentialWrite
  );
  static hierro::StatusOr<std::unique_ptr<Buffer>> init(
    Renderer& renderer,
    vk::BufferCreateInfo info,
    HostAccess access = HostAccess::eSequentialWrite
  );
  // Device-local, never mapped.
  static hierro::StatusOr<std::unique_ptr<Buffer>>
  init_device_local(GpuContext& gpu, vk::BufferCreateInfo info);
  static hierro::StatusOr<std::unique_ptr<Buffer>>
  init_device_local(Renderer& renderer, vk::BufferCreateInfo info);

  ~Buffer();

  // Bounds-checked, flushed for non-coherent memory.
  hierro::Status write(const void* data, size_t size);
  hierro::Status write(size_t offset, const void* data, size_t size);
  // Flush a sub-range previously written via mapped(). No-op on coherent.
  hierro::Status flush(size_t offset, size_t size);

  // Invalidates non-coherent host cache after GPU completion. Callers must also record a
  // GPU-to-HOST memory dependency before the fence; invalidation alone is not synchronization.
  hierro::Status invalidate();

  GpuAddress get_address() const;

  // Logical VkBuffer size (not VMA's potentially larger allocation size).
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
} // namespace hierro

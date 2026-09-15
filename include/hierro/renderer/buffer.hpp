#pragma once

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>
#include <span>
#include "hierro/renderer/allocator.hpp"
#include "hierro/status.hpp"
#include "hierro/types.hpp"

namespace hierro {

class Buffer {
public:
  // Host-mapping preference: uploads want write-combined (eSequentialWrite),
  // readbacks want cached memory (eRandom) because host reads from
  // write-combined memory run at a few hundred MB/s.
  enum class HostAccess {
    eSequentialWrite,
    eRandom,
  };

  Buffer(Renderer& renderer_);

  static hierro::StatusOr<std::unique_ptr<Buffer>> init(
    Renderer& renderer_,
    vk::BufferCreateInfo info,
    HostAccess access = HostAccess::eSequentialWrite
  );
  // Device-local, never mapped. For vertex/index data copied via staging.
  static hierro::StatusOr<std::unique_ptr<Buffer>>
  init_device_local(Renderer& renderer_, vk::BufferCreateInfo info);

  ~Buffer();

  // Bounds-checked, flushed for non-coherent memory.
  hierro::Status write(const void* data, size_t size);
  hierro::Status write(size_t offset, const void* data, size_t size);
  // Flush a sub-range previously written via mapped(). No-op on coherent.
  hierro::Status flush(size_t offset, size_t size);

  // Makes GPU writes visible to the host. No-op on coherent memory.
  hierro::Status invalidate();

  GpuAddress get_address() const;

  vk::DeviceSize size() const;
  // Persistently mapped allocation (empty when unmapped).
  std::span<uint8_t> mapped();
  std::span<const uint8_t> mapped() const;

  vk::Buffer buffer = nullptr;

private:
  Renderer* renderer_ = nullptr;
  std::shared_ptr<Allocator> allocator_;
  VmaAllocation allocation_ = nullptr;
  VmaAllocationInfo alloc_info_;
};
} // namespace hierro

#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/core/base/types.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace hierro {

class Renderer;

enum class BufferUsage : uint32_t {
  eStorage = 1u << 0,
  eUniform = 1u << 1,
  eTransferSrc = 1u << 2,
  eTransferDst = 1u << 3,
  eDeviceAddress = 1u << 4,
  eIndirect = 1u << 5,
};

constexpr BufferUsage operator|(BufferUsage a, BufferUsage b) {
  return static_cast<BufferUsage>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

constexpr BufferUsage operator&(BufferUsage a, BufferUsage b) {
  return static_cast<BufferUsage>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
}

constexpr BufferUsage& operator|=(BufferUsage& a, BufferUsage b) {
  a = a | b;
  return a;
}

constexpr bool has_flag(BufferUsage value, BufferUsage flag) {
  return (value & flag) == flag;
}

struct BufferDesc {
  uint64_t size = 0;
  BufferUsage usage = BufferUsage::eStorage;
  bool host_visible = true;
  bool host_random_access = false; // true: cached readback, false: sequential write
};

class Buffer {
public:
  static hierro::StatusOr<std::unique_ptr<Buffer>> create(Renderer& renderer, BufferDesc desc);

  ~Buffer();
  Buffer(const Buffer&) = delete;
  Buffer& operator=(const Buffer&) = delete;
  Buffer(Buffer&&) noexcept;
  Buffer& operator=(Buffer&&) noexcept;

  // Bounds-checked; flushes non-coherent host writes.
  hierro::Status write(const void* data, size_t size);
  hierro::Status write(size_t offset, const void* data, size_t size);
  hierro::Status flush(size_t offset, size_t size);

  // Invalidates non-coherent host caches after device completion.
  hierro::Status invalidate();

  GpuAddress address() const;
  uint64_t size() const;
  std::span<uint8_t> mapped();
  std::span<const uint8_t> mapped() const;

  struct Impl;

private:
  friend class BufferInternal;
  friend struct BufferInternalAccess;
  explicit Buffer(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro

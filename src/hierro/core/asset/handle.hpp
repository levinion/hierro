#pragma once

#include <cstdint>
#include <functional>

namespace hierro {

template<typename Tag>
struct Handle {
  uint32_t index = 0;
  uint32_t generation = 0; // 0 == invalid

  explicit operator bool() const noexcept {
    return generation != 0;
  }

  bool valid() const noexcept {
    return generation != 0;
  }

  bool operator==(const Handle& other) const noexcept {
    return index == other.index && generation == other.generation;
  }

  bool operator!=(const Handle& other) const noexcept {
    return !(*this == other);
  }
};

struct TextureTag {};

struct MeshTag {};

struct BufferTag {};

using TextureHandle = Handle<TextureTag>;
using MeshHandle = Handle<MeshTag>;
using BufferHandle = Handle<BufferTag>;

} // namespace hierro

namespace std {
template<typename Tag>
struct hash<hierro::Handle<Tag>> {
  size_t operator()(hierro::Handle<Tag> handle) const noexcept {
    const uint64_t packed = (uint64_t(handle.generation) << 32) | uint64_t(handle.index);
    return std::hash<uint64_t> {}(packed);
  }
};
} // namespace std

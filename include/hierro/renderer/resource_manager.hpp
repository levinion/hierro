#pragma once
#include <cstdint>
#include <vulkan/vulkan.hpp>

namespace hierro {

struct ImageId {
  uint32_t id = 0;

  bool operator==(const ImageId& o) const noexcept {
    return id == o.id;
  }

  bool operator!=(const ImageId& o) const noexcept {
    return id != o.id;
  }
};

struct BufferId {
  uint32_t id = 0;

  bool operator==(const BufferId& o) const noexcept {
    return id == o.id;
  }
};

} // namespace hierro

template<>
struct std::hash<hierro::ImageId> {
  size_t operator()(hierro::ImageId x) const noexcept {
    return std::hash<uint32_t> {}(x.id);
  }
};

template<>
struct std::hash<hierro::BufferId> {
  size_t operator()(hierro::BufferId x) const noexcept {
    return std::hash<uint32_t> {}(x.id);
  }
};

namespace hierro {
inline constexpr ImageId SWAPCHAIN_ID { 0 }; // reserved
inline constexpr ImageId INVALID_IMAGE_ID { 0xFFFFFFFFu };
inline constexpr BufferId INVALID_BUFFER_ID { 0xFFFFFFFFu };
} // namespace hierro

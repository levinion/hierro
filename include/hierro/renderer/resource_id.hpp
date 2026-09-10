#pragma once
#include <cstdint>
#include <functional>

namespace hierro {

// Opaque handle to a render-graph image. 0 is the swapchain, so graph-owned
// targets start at 1 (see RenderGraph::next_image_id_).
struct ImageId {
  uint32_t id = 0;

  bool operator==(const ImageId& o) const noexcept {
    return id == o.id;
  }

  bool operator!=(const ImageId& o) const noexcept {
    return id != o.id;
  }
};

} // namespace hierro

template<>
struct std::hash<hierro::ImageId> {
  size_t operator()(hierro::ImageId x) const noexcept {
    return std::hash<uint32_t> {}(x.id);
  }
};

namespace hierro {
inline constexpr ImageId SWAPCHAIN_ID { 0 }; // reserved
inline constexpr ImageId INVALID_IMAGE_ID { 0xFFFFFFFFu };
} // namespace hierro

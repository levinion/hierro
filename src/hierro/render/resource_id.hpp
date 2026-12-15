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

// Opaque handle to a render-graph buffer. Graph-owned ids start at 1.
struct BufferId {
  uint32_t id = 0;

  bool operator==(const BufferId& o) const noexcept {
    return id == o.id;
  }

  bool operator!=(const BufferId& o) const noexcept {
    return id != o.id;
  }
};

// Opaque handle to a render-graph pass. Graph-owned ids start at 1.
struct PassId {
  uint32_t id = 0;

  bool operator==(const PassId& o) const noexcept {
    return id == o.id;
  }

  bool operator!=(const PassId& o) const noexcept {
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

template<>
struct std::hash<hierro::BufferId> {
  size_t operator()(hierro::BufferId x) const noexcept {
    return std::hash<uint32_t> {}(x.id);
  }
};

template<>
struct std::hash<hierro::PassId> {
  size_t operator()(hierro::PassId x) const noexcept {
    return std::hash<uint32_t> {}(x.id);
  }
};

namespace hierro {
inline constexpr ImageId SWAPCHAIN_ID { 0 }; // reserved
inline constexpr ImageId INVALID_IMAGE_ID { 0xFFFFFFFFu };
inline constexpr BufferId INVALID_BUFFER_ID { 0xFFFFFFFFu };
inline constexpr PassId INVALID_PASS_ID { 0xFFFFFFFFu };
} // namespace hierro

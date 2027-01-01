#pragma once
#include <cstdint>
#include <functional>

namespace hierro {

// Opaque handle to a render-graph image. 0 is the swapchain, so graph-owned
// targets start at 1 (see RenderGraph::next_image_id_).
struct ImageId {
  static constexpr uint32_t kInvalid = 0xFFFFFFFFu;
  static constexpr uint32_t kSwapchain = 0u;

  uint32_t id = kInvalid;

  [[nodiscard]] constexpr bool valid() const noexcept {
    return id != kInvalid;
  }

  [[nodiscard]] constexpr explicit operator bool() const noexcept {
    return valid();
  }

  [[nodiscard]] constexpr bool is_swapchain() const noexcept {
    return id == kSwapchain;
  }

  [[nodiscard]] static constexpr ImageId swapchain() noexcept {
    return ImageId { kSwapchain };
  }

  constexpr bool operator==(const ImageId&) const noexcept = default;
};

// Opaque handle to a render-graph buffer. Graph-owned ids start at 1.
struct BufferId {
  static constexpr uint32_t kInvalid = 0xFFFFFFFFu;

  uint32_t id = kInvalid;

  [[nodiscard]] constexpr bool valid() const noexcept {
    return id != kInvalid;
  }

  [[nodiscard]] constexpr explicit operator bool() const noexcept {
    return valid();
  }

  constexpr bool operator==(const BufferId&) const noexcept = default;
};

// Opaque handle to a render-graph pass. Graph-owned ids start at 1.
struct PassId {
  static constexpr uint32_t kInvalid = 0xFFFFFFFFu;

  uint32_t id = kInvalid;

  [[nodiscard]] constexpr bool valid() const noexcept {
    return id != kInvalid;
  }

  [[nodiscard]] constexpr explicit operator bool() const noexcept {
    return valid();
  }

  constexpr bool operator==(const PassId&) const noexcept = default;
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

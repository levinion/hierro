#pragma once

#include "hierro/render/rhi/resource_id.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/core/base/types.hpp"
#include <concepts>
#include <cstddef>
#include <memory>
#include <type_traits>

namespace hierro {

class Buffer;
class Pipeline;

template<typename T>
concept GpuTrivialData =
  std::is_trivially_copyable_v<T> && std::is_standard_layout_v<T>;

template<typename T>
concept GpuPushConstant = GpuTrivialData<T> && (sizeof(T) <= 128);

template<typename T>
concept GpuUniform =
  GpuTrivialData<T> && (alignof(T) >= 16) && (sizeof(T) % 16 == 0);

struct DrawIndirectCommand {
  uint32_t vertex_count = 0;
  uint32_t instance_count = 0;
  uint32_t first_vertex = 0;
  uint32_t first_instance = 0;
};

static_assert(sizeof(DrawIndirectCommand) == 16);

// Per-pass recording facade. Backend command objects stay private.
class RenderContext {
public:
  ~RenderContext();
  RenderContext(const RenderContext&) = delete;
  RenderContext& operator=(const RenderContext&) = delete;
  RenderContext(RenderContext&&) noexcept;
  RenderContext& operator=(RenderContext&&) noexcept;

  hierro::Extent2D extent() const;
  // Alias used by full-screen passes; equals extent().
  hierro::Extent2D pass_extent() const;
  float aspect_ratio() const;
  // Format of the active pass's primary color attachment, or the swapchain /
  // external target format when the pass has no color attachment.
  hierro::Format target_format() const;
  // Sample count of the active pass's primary color attachment (default e1).
  hierro::SampleCount target_samples() const;
  // Active render area; the full pass extent unless a sub-rect is set.
  hierro::Rect2D render_area() const;
  // Monotonic serial of the currently recording render frame. Stable for all
  // passes in one frame and changes on the next render_frame() submission.
  uint64_t frame_serial() const;

  hierro::Status bind_pipeline(Pipeline* pipeline);

  template<GpuPushConstant T>
  void push_data(const T& data) {
    this->push_data_bytes(&data, sizeof(T));
  }

  hierro::StatusOr<GpuAddress> upload_transient(const void* data, size_t size, size_t align = 16);

  template<GpuTrivialData T>
  hierro::StatusOr<GpuAddress> upload_transient(const T& data) {
    return this->upload_transient(&data, sizeof(T), alignof(T));
  }

  // Sets a pass-local scissor rectangle, clamped to the pass extent.
  void set_scissor(int32_t x, int32_t y, uint32_t width, uint32_t height);

  // Makes prior storage writes visible to host reads from this buffer.
  hierro::Status host_read(Buffer& buffer);

  // Recorded inside the current pass; requires Renderer::enable_occlusion_queries.
  hierro::Status begin_occlusion_query(uint32_t query_index);
  hierro::Status end_occlusion_query(uint32_t query_index);

  hierro::StatusOr<SampledImage> sampled(ImageId id);
  hierro::StatusOr<uint32_t> storage(ImageId id);
  hierro::StatusOr<uint32_t> sampler(Sampler preset);

  void draw(
    uint32_t vertex_count,
    uint32_t instance_count = 1,
    uint32_t first_vertex = 0,
    uint32_t first_instance = 0
  );
  // Records vkCmdDrawIndirect. draw_count > 1 requires device multiDrawIndirect
  // support, which the engine enables when available.
  void draw_indirect(
    const Buffer& buffer,
    uint64_t offset,
    uint32_t draw_count = 1,
    uint32_t stride = sizeof(DrawIndirectCommand)
  );
  // Records vkCmdDrawIndirectCount when supported; falls back to multi-draw
  // or per-command indirect draws when unavailable.
  void draw_indirect_count(
    const Buffer& buffer,
    uint64_t offset,
    const Buffer& count_buffer,
    uint64_t count_offset,
    uint32_t max_draw_count,
    uint32_t stride = sizeof(DrawIndirectCommand)
  );

  // Ceil-divides groups; rejects zero local size.
  void dispatch(uint32_t x, uint32_t y = 1, uint32_t z = 1);
  hierro::Status dispatch_2d(uint32_t width, uint32_t height, uint32_t local_x, uint32_t local_y);

  struct Impl;

private:
  friend struct RenderContextInternal;
  explicit RenderContext(std::unique_ptr<Impl> impl);
  void push_data_bytes(const void* data, size_t size);
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro

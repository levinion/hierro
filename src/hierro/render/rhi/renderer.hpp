#pragma once

#include "hierro/render/app/geometry.hpp"
#include "hierro/render/rhi/acceleration_structure.hpp"
#include "hierro/render/rhi/pipeline.hpp"
#include "hierro/render/app/present_mode.hpp"
#include "hierro/render/rhi/render_graph.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include "hierro/render/rhi/readback.hpp"
#include "hierro/render/rhi/texture.hpp"
#include "hierro/core/base/function.hpp"
#include "hierro/core/asset/handle.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/core/input/surface_provider.hpp"
#include "hierro/core/base/types.hpp"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hierro {

// Latest completed GPU-frame occlusion query results. Backend-free.
struct OcclusionQueryResults {
  uint64_t generation = 0;
  std::vector<uint64_t> samples;
  std::vector<uint8_t> available;
};

struct PassTiming {
  std::string name;
  float gpu_ms = 0.f;
};

struct RenderCpuTimings {
  float wait_ms = 0.f;    // acquireNextImage + begin_frame/image fence waits
  float record_ms = 0.f;  // RenderGraph::execute command recording
  float submit_ms = 0.f;  // queue.submit2 submission
  float present_ms = 0.f; // queue.presentKHR presentation
};

struct ShaderReloadResult {
  uint32_t reloaded_pipelines = 0;
  uint32_t failed_pipelines = 0;
  std::string last_error;
};

class ResourceManager;
struct MeshData;

class Renderer {
public:
  static hierro::StatusOr<std::unique_ptr<Renderer>>
  init(std::shared_ptr<SurfaceProvider> provider);
  static hierro::StatusOr<std::unique_ptr<Renderer>>
  init_headless(Extent2D extent, Format format = Format::eR8G8B8A8Srgb);

  ~Renderer();
  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;
  Renderer(Renderer&&) = delete;
  Renderer& operator=(Renderer&&) = delete;

  RenderGraph& graph();
  // Owns long-lived textures/meshes; the graph borrows from it.
  ResourceManager& resources();

  bool is_headless() const;
  bool has_surface() const;
  bool ray_query_enabled() const;
  bool supports_multi_draw_indirect() const;
  bool supports_draw_indirect_first_instance() const;
  bool supports_draw_indirect_count() const;

  // Registers a top-level acceleration structure in the bindless RT table.
  // The returned index stays valid until unregister_acceleration_structure().
  hierro::StatusOr<uint32_t> register_acceleration_structure(const AccelerationStructure& tlas);
  hierro::Status update_acceleration_structure(uint32_t index, const AccelerationStructure& tlas);
  void unregister_acceleration_structure(uint32_t index);
  SampleCount clamp_sample_count(SampleCount requested) const;
  // Swapchain extent when windowed, configured extent when headless.
  hierro::Extent2D get_extent() const;
  // Resizes headless/offscreen renderers.
  hierro::Status resize_headless(hierro::Extent2D extent);

  // Enables per-frame hardware occlusion query pools. Safe to call during
  // startup before the first frame; re-calling with a different capacity waits
  // for idle and recreates the pools.
  hierro::Status enable_occlusion_queries(uint32_t capacity);
  uint32_t occlusion_query_capacity() const;
  const OcclusionQueryResults& occlusion_results() const;
  uint64_t current_occlusion_generation() const;
  bool gpu_timings_supported() const;
  const std::vector<PassTiming>& pass_timings() const;
  float total_gpu_ms() const;
  RenderCpuTimings cpu_timings() const;
  float gpu_frame_ms() const;

  // Batch replacement of existing textures (same shape and format) in one submit.
  hierro::Status upload_textures(std::span<const TextureUpload> uploads);

  // Timeline-backed deferred release: every GPU submission made by
  // render_frame()/render_frame_to_external() is assigned a monotonically
  // increasing serial (starting from 1). Callbacks queued with
  // defer_release() run once the GPU has completed the given serial.
  uint64_t last_submitted_serial() const;
  void defer_release(uint64_t serial, MoveOnlyFunction<void()> callback);
  // Defaults to last_submitted_serial().
  void defer_release(MoveOnlyFunction<void()> callback);
  // Runs every queued callback whose serial has completed; returns how many ran.
  size_t collect_released();
  // Number of deferred release callbacks that have not executed yet.
  size_t pending_release_count() const;
  bool has_pending_releases() const;
  // Waits up to `timeout_ns` for `serial`, then collects released callbacks.
  // Timed-out waits return hierro::DeadlineExceeded and collect nothing.
  hierro::Status wait_serial(uint64_t serial, uint64_t timeout_ns);

  hierro::Status recreate_swapchain();

  // Changes the requested presentation mode. Windowed renderers recreate the
  // swapchain only when the setting changes; headless renderers retain it.
  // Call outside a recording frame. Unsupported modes fall back to Fifo.
  hierro::Status set_present_mode(PresentMode mode);
  PresentMode present_mode() const;

  // Rebuilds cached pipelines whose resolved .spv changed on disk. The
  // Pipeline* addresses stay stable; failed rebuilds leave the old pipeline
  // untouched. force reloads every cached pipeline.
  hierro::StatusOr<ShaderReloadResult> reload_modified_pipelines(bool force = false);

  // Borrowed, cached, valid for renderer lifetime. Prefer pass.attach_pipeline().
  hierro::StatusOr<Pipeline*> create_pipeline(PipelineDesc desc);

  hierro::StatusOr<Geometry> create_geometry(MeshData parsed);

  // Windowed presents; headless renders and waits (readback right after is safe).
  hierro::Status render_frame();
  // Blocks until all submitted GPU work on this renderer has completed.
  void wait_idle();

  // After render_frame(): top-left-origin RGBA/BGRA8 as uint8_t, or
  // RGBA16F/32F as float. readback_all() copies all ids in one submit.
  template<typename T>
  hierro::StatusOr<std::vector<T>> readback(ImageId id);
  template<typename T>
  hierro::StatusOr<std::vector<std::vector<T>>> readback_all(std::span<const ImageId> ids);
  // readback() + extent. Does NOT render.
  hierro::StatusOr<ReadbackImage> readback_image(ImageId id);
  // Copies a sub-rectangle of `id` directly into caller-owned memory without
  // intermediate vector allocation. `dst_stride == 0` means tightly packed.
  // A zero-area region is a no-op and returns Ok. Does NOT render.
  hierro::Status readback_region(
    ImageId id,
    Rect2D region,
    std::span<uint8_t> dst,
    uint32_t dst_stride = 0
  );
  // Reads back a mip-0 sub-rectangle from a 2D TextureHandle into caller-owned
  // bytes (dst_stride == 0 means tightly packed width * texel_bytes).
  // Assumes the texture is in shader-read layout and restores it to shader-read.
  hierro::Status readback_texture(
    TextureHandle handle,
    Rect2D region,
    std::span<uint8_t> dst,
    uint32_t dst_stride = 0
  );

  // Imported images keep their sampler; graph targets use linear-clamp.
  // Storage images occupy separate descriptor slots.
  hierro::StatusOr<SampledImage> sampled(ImageId id);
  hierro::StatusOr<uint32_t> storage(ImageId id);

  // 4 MiB per in-flight frame; errors on overflow/unmapped memory.
  hierro::StatusOr<GpuAddress> alloc_transient(const void* data, size_t size, size_t align = 16);
  hierro::StatusOr<uint32_t> get_sampler(Sampler sampler);

  struct Impl;

private:
  friend struct RendererInternal;
  Renderer();
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro

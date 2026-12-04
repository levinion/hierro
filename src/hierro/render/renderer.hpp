#pragma once

#include "hierro/render/geometry.hpp"
#include "hierro/render/acceleration_structure.hpp"
#include "hierro/render/pipeline.hpp"
#include "hierro/render/render_graph.hpp"
#include "hierro/render/resource_id.hpp"
#include "hierro/render/snapshot.hpp"
#include "hierro/render/texture.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/surface_provider.hpp"
#include "hierro/core/types.hpp"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hierro {

constexpr int MAX_FRAMES_IN_FLIGHT = 3;

// Latest completed GPU-frame occlusion query results. Backend-free.
struct OcclusionQuerySnapshot {
  uint64_t generation = 0;
  std::vector<uint64_t> samples;
  std::vector<uint8_t> available;
};

struct PassTiming {
  std::string name;
  float gpu_ms = 0.f;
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
  const OcclusionQuerySnapshot& occlusion_results() const;
  uint64_t current_occlusion_generation() const;
  bool gpu_timings_supported() const;
  const std::vector<PassTiming>& pass_timings() const;
  float total_gpu_ms() const;

  // Batch replacement of existing textures (same shape and format) in one submit.
  hierro::Status upload_textures(std::span<const TextureUpload> uploads);

  hierro::Status recreate_swapchain();

  // Rebuilds cached pipelines whose resolved .spv changed on disk. The
  // Pipeline* addresses stay stable; failed rebuilds leave the old pipeline
  // untouched. force reloads every cached pipeline.
  hierro::StatusOr<ShaderReloadResult> reload_modified_pipelines(bool force = false);

  // Borrowed, cached, valid for renderer lifetime. Prefer pass.attach_pipeline().
  hierro::StatusOr<Pipeline*> create_pipeline(PipelineDesc desc);

  hierro::StatusOr<Geometry> create_geometry(MeshData parsed);

  // Windowed presents; headless renders and waits (readback right after is safe).
  hierro::Status render_frame();

  // After render_frame(): top-left-origin RGBA/BGRA8 as uint8_t, or
  // RGBA16F/32F as float. readback_all() copies all ids in one submit.
  template<typename T>
  hierro::StatusOr<std::vector<T>> readback(ImageId id);
  template<typename T>
  hierro::StatusOr<std::vector<std::vector<T>>> readback_all(std::span<const ImageId> ids);
  // readback() + extent. Does NOT render.
  hierro::StatusOr<Snapshot> snapshot(ImageId id);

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

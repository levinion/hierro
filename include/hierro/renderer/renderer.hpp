#pragma once

#include "hierro/renderer/canvas.hpp"
#include "hierro/renderer/geometry.hpp"
#include "hierro/renderer/pipeline.hpp"
#include "hierro/renderer/render_graph.hpp"
#include "hierro/renderer/resource_id.hpp"
#include "hierro/renderer/snapshot.hpp"
#include "hierro/renderer/texture.hpp"
#include "hierro/status.hpp"
#include "hierro/types.hpp"
#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hierro {

constexpr int MAX_FRAMES_IN_FLIGHT = 3;

class ResourceManager;
struct MeshData;

class Renderer {
public:
  static hierro::StatusOr<std::unique_ptr<Renderer>> init(Canvas& canvas);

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
  // Swapchain extent when windowed, canvas size when headless.
  hierro::Extent2D get_extent() const;

  // Batch replacement of existing textures (same shape and format) in one submit.
  hierro::Status upload_textures(std::span<const TextureUpload> uploads);

  hierro::Status recreate_swapchain();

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

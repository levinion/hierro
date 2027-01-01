#pragma once

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include "hierro/core/base/status.hpp"
#include "hierro/core/base/types.hpp"
#include "hierro/render/rhi/buffer.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/app/geometry.hpp"
#include "hierro/render/app/vertex.hpp"
#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/rhi/pipeline.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include "hierro/render/rhi/texture.hpp"
#include "hierro/render/vulkan/device/allocator.hpp"
#include "hierro/render/vulkan/resource/image.hpp"
#include "hierro/render/vulkan/resource/slot_pool.hpp"

namespace hierro {

class GpuContext;
class Renderer;
class AccelerationStructure;
class DescriptorBackend;
class TransferManager;
class FrameScheduler;

class GpuContext;

vk::AccelerationStructureKHR
acceleration_structure_handle(const AccelerationStructure& acceleration_structure);

class BufferInternal {
public:
  // Prefer write-combined memory for uploads, cached memory for readbacks.
  enum class HostAccess {
    eSequentialWrite,
    eRandom,
  };

  explicit BufferInternal(GpuContext& gpu);

  static hierro::StatusOr<std::unique_ptr<BufferInternal>> init(
    GpuContext& gpu,
    vk::BufferCreateInfo info,
    HostAccess access = HostAccess::eSequentialWrite
  );
  // Device-local, never mapped.
  static hierro::StatusOr<std::unique_ptr<BufferInternal>>
  init_device_local(GpuContext& gpu, vk::BufferCreateInfo info);

  ~BufferInternal();

  // Bounds-checked, flushed for non-coherent memory.
  hierro::Status write(const void* data, size_t size);
  hierro::Status write(size_t offset, const void* data, size_t size);
  // Flush a sub-range previously written via mapped(). No-op on coherent.
  hierro::Status flush(size_t offset, size_t size);

  // Invalidates non-coherent host cache after GPU completion. Callers must also record a
  // GPU-to-HOST memory dependency before the fence; invalidation alone is not synchronization.
  hierro::Status invalidate();

  GpuAddress get_address() const;

  // Logical buffer size (not VMA's potentially larger allocation size).
  vk::DeviceSize size() const;
  // Persistently mapped allocation (empty when unmapped).
  std::span<uint8_t> mapped();
  std::span<const uint8_t> mapped() const;

  vk::Buffer buffer = nullptr;

private:
  friend class AccelerationStructure;

  GpuContext* gpu_ = nullptr;
  std::shared_ptr<Allocator> allocator_;
  VmaAllocation allocation_ = nullptr;
  VmaAllocationInfo alloc_info_;
  vk::DeviceSize size_ = 0;
  GpuAddress address_ = 0;
};

struct Buffer::Impl {
  std::unique_ptr<BufferInternal> buffer;
};

struct BufferInternalAccess {
  static std::unique_ptr<Buffer> create(std::unique_ptr<Buffer::Impl> impl);
  static Buffer::Impl& get(Buffer& buffer);
  static const Buffer::Impl& get(const Buffer& buffer);
};

hierro::StatusOr<std::unique_ptr<Buffer>> create_buffer(GpuContext& gpu, BufferDesc desc);

class Renderer;

struct RenderContext::Impl {
  vk::raii::CommandBuffer* cmd = nullptr;
  Renderer* renderer = nullptr;
  hierro::Extent2D extent;
  std::span<Image*> images {};
  hierro::Format target_format = Format::eUndefined;
  hierro::Rect2D render_area {};
  hierro::SampleCount target_samples = SampleCount::e1;
};

struct RenderContextInternal {
  static std::unique_ptr<RenderContext> create(
    vk::raii::CommandBuffer& command_buffer,
    Renderer& renderer,
    hierro::Extent2D extent,
    std::span<Image*> images,
    hierro::Format target_format = Format::eUndefined,
    hierro::Rect2D render_area = {},
    hierro::SampleCount target_samples = SampleCount::e1
  );
  static RenderContext::Impl& get(RenderContext& context);
  static const RenderContext::Impl& get(const RenderContext& context);
  static hierro::StatusOr<Image*> get_image(RenderContext& context, ImageId id);
};

struct Geometry::Impl {
  std::unique_ptr<BufferInternal> vertex_buffer;
  std::unique_ptr<BufferInternal> index_buffer;
  std::unique_ptr<BufferInternal> skin_weights_buffer;
  uint32_t index_count = 0;
  MeshBounds bounds {};
};

struct GeometryInternal {
  static Geometry create(std::unique_ptr<Geometry::Impl> impl);
  static Geometry::Impl& get(Geometry& geometry);
  static const Geometry::Impl& get(const Geometry& geometry);
};

class RenderContext;
class Renderer;

struct Pass::Impl {
  Renderer* renderer = nullptr;
  bool is_compute = false;
  bool is_copy = false;
  ImageId copy_src = ImageId{};
  ImageId copy_dst = ImageId{};
  bool preserve = false;
  bool enabled = true;
  std::optional<int32_t> phase;
  std::vector<ImageId> image_reads;
  ImageId dynamic_read = ImageId{};
  std::vector<ImageId> image_writes;
  std::vector<BufferId> buffer_reads;
  std::vector<BufferId> buffer_writes;
  std::unordered_map<ImageId, ColorAttachment> color_attachments;
  std::unordered_map<ImageId, DepthAttachment> depth_attachments;
  std::vector<Pass*> dependencies;
  std::optional<vk::ClearColorValue> clear_color_value;
  std::optional<vk::ClearDepthStencilValue> clear_depth_value;
  std::vector<vk::RenderingAttachmentInfo> color_infos;
  std::optional<vk::RenderingAttachmentInfo> depth_info;
  std::function<hierro::Status(RenderContext&)> ctx_callback;

  hierro::StatusOr<vk::RenderingInfo> build_rendering_info(
    RenderContext& ctx,
    hierro::Extent2D pass_extent,
    std::span<const uint8_t> initialized
  );
};

struct PassInternal {
  static Pass::Impl& get(Pass& pass);
  static const Pass::Impl& get(const Pass& pass);
};

struct Pipeline::Impl {
  vk::raii::Pipeline pipeline = nullptr;
  bool is_compute = false;
};

struct PipelineInternal {
  static std::unique_ptr<Pipeline> create(std::unique_ptr<Pipeline::Impl> impl);
  static Pipeline::Impl& get(Pipeline& pipeline);
  static const Pipeline::Impl& get(const Pipeline& pipeline);
  static std::unique_ptr<Pipeline::Impl> take_impl(Pipeline& pipeline);
  static void replace_impl(Pipeline& pipeline, std::unique_ptr<Pipeline::Impl> impl);
};

hierro::StatusOr<std::unique_ptr<Pipeline>> create_pipeline_impl(
  GpuContext& gpu,
  DescriptorBackend& descriptors,
  PipelineDesc desc,
  vk::Format fallback_color_format
);

struct ResourceManager::Impl {
  GpuContext* gpu = nullptr;
  TransferManager* transfer = nullptr;
  DescriptorBackend* descriptors = nullptr;
  FrameScheduler* scheduler = nullptr;

  SlotPool<TextureHandle, std::unique_ptr<Texture>> textures;
  SlotPool<MeshHandle, std::unique_ptr<Geometry>> meshes;
  SlotPool<BufferHandle, std::unique_ptr<Buffer>> buffers;

  std::unordered_map<std::string, TextureHandle> texture_names;
  std::unordered_map<std::string, MeshHandle> mesh_names;
  std::unordered_map<std::string, BufferHandle> buffer_names;
  std::unordered_map<TextureHandle, uint32_t> texture_refs;
  std::unordered_map<MeshHandle, uint32_t> mesh_refs;
  std::unordered_map<BufferHandle, uint32_t> buffer_refs;
  std::unordered_map<MeshHandle, CpuMeshGeometry> cpu_geometries;
  uint32_t next_uploaded_mesh_name = 0;
};

struct ResourceManagerInternal {
  static std::unique_ptr<ResourceManager> create(
    GpuContext& gpu,
    TransferManager& transfer,
    DescriptorBackend& descriptors,
    FrameScheduler& scheduler
  );
  static ResourceManager::Impl& get(ResourceManager& manager);
  static const ResourceManager::Impl& get(const ResourceManager& manager);
};

struct Texture::Impl {
  std::unique_ptr<Image> image;
  vk::SamplerCreateInfo sampler_info;
  GpuContext* gpu = nullptr;
  TransferManager* transfer = nullptr;
  DescriptorBackend* descriptors = nullptr;
  TextureInfo info;
  uint32_t cached_texture_handle = UINT32_MAX;
  uint32_t cached_sampler_handle = UINT32_MAX;
  // Current layout of an externally owned image, tracked by the native
  // external seam (graph state tracking does not cover those images).
  vk::ImageLayout tracked_layout = vk::ImageLayout::eShaderReadOnlyOptimal;
};

struct TextureInternal {
  static std::unique_ptr<Texture>
  create(GpuContext& gpu, TransferManager& transfer, DescriptorBackend& descriptors);
  static hierro::StatusOr<std::unique_ptr<Texture>> load(
    GpuContext& gpu,
    TransferManager& transfer,
    DescriptorBackend& descriptors,
    const std::filesystem::path& path,
    bool srgb
  );
  static hierro::StatusOr<std::unique_ptr<Texture>> load_memory(
    GpuContext& gpu,
    TransferManager& transfer,
    DescriptorBackend& descriptors,
    std::span<const uint8_t> encoded_bytes,
    bool srgb
  );
  static hierro::StatusOr<std::unique_ptr<Texture>> create(
    GpuContext& gpu,
    TransferManager& transfer,
    DescriptorBackend& descriptors,
    const TextureDesc& desc,
    bool mipmapped = false
  );
  static hierro::StatusOr<std::unique_ptr<Texture>> create_cubemap(
    GpuContext& gpu,
    TransferManager& transfer,
    DescriptorBackend& descriptors,
    const CubemapDesc& desc
  );
  static Texture::Impl& get(Texture& texture);
  static const Texture::Impl& get(const Texture& texture);
};

} // namespace hierro

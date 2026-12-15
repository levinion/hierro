#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>
#include "hierro/render/vulkan/vulkan_internal.hpp"
#include "hierro/render/texture.hpp"
#include "hierro/render/resource_id.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/types.hpp"

namespace hierro {

class GpuContext;
class RenderGraph;
class Texture;
struct Geometry;
struct MeshData;

// Staging, upload and readback paths. Lives above GpuContext and below
// Texture/Geometry/ResourceManager.
class TransferManager {
public:
  explicit TransferManager(GpuContext& gpu) : gpu_(&gpu) {}

  enum class StagingPurpose { eUpload, eReadback };

  struct StagingBuffer {
    // Large uploads are owned by the caller until its synchronous submit finishes.
    std::unique_ptr<BufferInternal> temporary;
    BufferInternal* buffer = nullptr;
  };

  // Uploads cache at most 16 MiB; larger requests use an exact-size temporary.
  // Readback keeps its separate host-cached buffer.
  hierro::StatusOr<StagingBuffer> staging_buffer(vk::DeviceSize size, StagingPurpose purpose);

  hierro::Status upload_buffer_to_image(
    vk::Buffer staging_buffer,
    vk::Image image,
    uint32_t width,
    uint32_t height,
    uint32_t mip_levels,
    vk::Format format
  );
  // Uploads optional [mip * 6 + face] cube subresources. Missing texels are
  // zero-filled and missing mips are generated from the previous level.
  hierro::Status upload_cubemap_image(
    vk::Image image,
    uint32_t face_size,
    uint32_t mip_levels,
    vk::Format format,
    std::span<const std::span<const uint8_t>> mip_face_data
  );
  // Replaces mip 0 of an already sampled image without recreating it.
  hierro::Status update_texture(Texture& texture, vk::Buffer staging_buffer);
  // Packs every region tightly into one staging buffer (source strides are
  // honoured) and records a single multi-region copy into mip 0.
  hierro::Status update_texture_regions(
    Texture& texture,
    std::span<const TextureRegionUpload> regions
  );

  hierro::Status upload_textures(std::span<const TextureUpload> uploads, RenderGraph& graph);

  hierro::StatusOr<Geometry> upload_geometry(MeshData parsed);

  template<typename T>
  hierro::StatusOr<std::vector<std::vector<T>>>
  readback_images(std::span<const ImageId> ids, RenderGraph& graph);

  // Copies one sub-rectangle of a graph image into caller-owned memory,
  // row by row, honouring `dst_stride` (0 = tightly packed).
  hierro::Status readback_region(
    ImageId id,
    Rect2D region,
    std::span<uint8_t> dst,
    uint32_t dst_stride,
    RenderGraph& graph
  );

  // Copies one mip-0 sub-rectangle of a 2D texture into caller-owned memory,
  // restoring shader-read layout afterwards and honouring `dst_stride`.
  hierro::Status readback_texture(
    Texture& texture,
    Rect2D region,
    std::span<uint8_t> dst,
    uint32_t dst_stride
  );

  hierro::StatusOr<vk::Extent2D> image_extent(const RenderGraph& graph, ImageId id) const;

private:
  GpuContext* gpu_ = nullptr;
  std::unique_ptr<BufferInternal> upload_staging_;
  std::unique_ptr<BufferInternal> readback_staging_;
};

} // namespace hierro

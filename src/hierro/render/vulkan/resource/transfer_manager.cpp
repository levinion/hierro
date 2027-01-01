#include "hierro/render/vulkan/resource/transfer_manager.hpp"

#include "hierro/render/vulkan/device/gpu_context.hpp"
#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/vulkan/graph/render_graph_internal.hpp"
#include "hierro/render/rhi/renderer.hpp"
#include "hierro/render/app/vertex.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/render/vulkan/resource/texture_data.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <unordered_set>
#include <vector>

namespace hierro {
namespace {
  template<typename T>
  struct ReadbackTraits;

  template<>
  struct ReadbackTraits<uint8_t> {
    static hierro::StatusOr<uint32_t> bytes_per_pixel(vk::Format format) {
      switch (format) {
        case vk::Format::eR8Unorm:
          return 1;
        case vk::Format::eR8G8Unorm:
          return 2;
        case vk::Format::eR8G8B8A8Unorm:
        case vk::Format::eR8G8B8A8Srgb:
        case vk::Format::eB8G8R8A8Unorm:
        case vk::Format::eB8G8R8A8Srgb:
        case vk::Format::eA2B10G10R10UnormPack32:
        case vk::Format::eA2R10G10B10UnormPack32:
          return 4;
        default:
          return hierro::Unsupported(
            "readback<uint8_t>: unsupported image format " + std::to_string((int)format)
            + " (need 8-bit R/RG/RGBA/BGRA or 10-bit packed)"
          );
      }
    }

    static std::vector<uint8_t>
    decode(const uint8_t* bytes, size_t count, uint32_t bytes_per_pixel, vk::Format) {
      return std::vector<uint8_t>(bytes, bytes + count * bytes_per_pixel);
    }
  };

  // Half-float decode without an external image dependency.
  float half_to_float(uint16_t h) {
    uint32_t sign = uint32_t(h & 0x8000u) << 16;
    uint32_t exp = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x3FFu;
    uint32_t bits;
    if (exp == 0) {
      if (mant == 0) {
        bits = sign;
      } else { // subnormal: normalise into a float
        exp = 127 - 15 + 1;
        while ((mant & 0x400u) == 0) {
          mant <<= 1;
          exp--;
        }
        mant &= 0x3FFu;
        bits = sign | (exp << 23) | (mant << 13);
      }
    } else if (exp == 31) {
      bits = sign | 0x7F800000u | (mant << 13);
    } else {
      bits = sign | ((exp + 127 - 15) << 23) | (mant << 13);
    }
    float out;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
  }

  template<>
  struct ReadbackTraits<float> {
    static hierro::StatusOr<uint32_t> bytes_per_pixel(vk::Format format) {
      switch (format) {
        case vk::Format::eR16Sfloat:
          return 2;
        case vk::Format::eR32Sfloat:
        case vk::Format::eR16G16Sfloat:
          return 4;
        case vk::Format::eR32G32Sfloat:
        case vk::Format::eR16G16B16A16Sfloat:
          return 8;
        case vk::Format::eR32G32B32A32Sfloat:
          return 16;
        default:
          return hierro::Unsupported(
            "readback<float>: unsupported image format " + std::to_string((int)format)
            + " (need R16F/R32F/RG16F/RG32F/RGBA16F/RGBA32F)"
          );
      }
    }

    static std::vector<float> decode(
      const uint8_t* bytes,
      size_t count,
      uint32_t bytes_per_pixel,
      vk::Format format
    ) {
      if (format == vk::Format::eR32Sfloat || format == vk::Format::eR32G32Sfloat
          || format == vk::Format::eR32G32B32A32Sfloat) {
        const size_t total_floats = (count * bytes_per_pixel) / sizeof(float);
        std::vector<float> out(total_floats, 0.f);
        std::memcpy(out.data(), bytes, total_floats * sizeof(float));
        return out;
      }
      const size_t channels = format == vk::Format::eR16G16B16A16Sfloat
        ? 4u
        : (format == vk::Format::eR16G16Sfloat ? 2u : 1u);
      const auto* halfs = reinterpret_cast<const uint16_t*>(bytes);
      std::vector<float> out(count * channels, 0.f);
      for (size_t i = 0; i < out.size(); ++i) {
        out[i] = half_to_float(halfs[i]);
      }
      return out;
    }
  };

  // ---- shared barrier / copy builders -------------------------------------
  inline vk::ImageSubresourceRange single_mip_color_range() {
    return vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1);
  }

  vk::ImageMemoryBarrier2 make_image_barrier(
    vk::Image image,
    vk::ImageSubresourceRange range,
    vk::ImageLayout old_layout,
    vk::ImageLayout new_layout,
    vk::PipelineStageFlags2 src_stage,
    vk::AccessFlags2 src_access,
    vk::PipelineStageFlags2 dst_stage,
    vk::AccessFlags2 dst_access
  ) {
    return vk::ImageMemoryBarrier2()
      .setImage(image)
      .setSubresourceRange(range)
      .setOldLayout(old_layout)
      .setNewLayout(new_layout)
      .setSrcStageMask(src_stage)
      .setSrcAccessMask(src_access)
      .setDstStageMask(dst_stage)
      .setDstAccessMask(dst_access);
  }

  void emit_image_barrier(
    vk::raii::CommandBuffer& command_buffer,
    const vk::ImageMemoryBarrier2& barrier
  ) {
    command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(barrier));
  }

  void emit_image_barriers(
    vk::raii::CommandBuffer& command_buffer,
    std::span<const vk::ImageMemoryBarrier2> barriers
  ) {
    if (!barriers.empty()) {
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(barriers));
    }
  }

  void emit_buffer_barrier(
    vk::raii::CommandBuffer& command_buffer,
    const vk::BufferMemoryBarrier2& barrier
  ) {
    command_buffer.pipelineBarrier2(vk::DependencyInfo().setBufferMemoryBarriers(barrier));
  }

  vk::BufferImageCopy make_buffer_image_copy(
    vk::DeviceSize buffer_offset,
    uint32_t mip_level,
    uint32_t base_array_layer,
    vk::Offset3D image_offset,
    vk::Extent3D image_extent
  ) {
    return vk::BufferImageCopy()
      .setBufferOffset(buffer_offset)
      .setBufferRowLength(0)
      .setBufferImageHeight(0)
      .setImageSubresource(
        vk::ImageSubresourceLayers()
          .setAspectMask(vk::ImageAspectFlagBits::eColor)
          .setMipLevel(mip_level)
          .setBaseArrayLayer(base_array_layer)
          .setLayerCount(1)
      )
      .setImageOffset(image_offset)
      .setImageExtent(image_extent);
  }

  vk::BufferMemoryBarrier2 make_host_read_barrier(
    vk::Buffer buffer,
    vk::DeviceSize offset,
    vk::DeviceSize size
  ) {
    return vk::BufferMemoryBarrier2()
      .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
      .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
      .setDstAccessMask(vk::AccessFlagBits2::eHostRead)
      .setBuffer(buffer)
      .setOffset(offset)
      .setSize(size);
  }

  vk::ImageMemoryBarrier2 make_acquire_transfer_dst(
    vk::Image image,
    vk::ImageSubresourceRange range
  ) {
    return make_image_barrier(
      image,
      range,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      vk::ImageLayout::eTransferDstOptimal,
      vk::PipelineStageFlagBits2::eAllCommands,
      vk::AccessFlagBits2::eShaderRead,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferWrite
    );
  }

  vk::ImageMemoryBarrier2 make_release_transfer_dst(
    vk::Image image,
    vk::ImageSubresourceRange range
  ) {
    return make_image_barrier(
      image,
      range,
      vk::ImageLayout::eTransferDstOptimal,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferWrite,
      vk::PipelineStageFlagBits2::eAllCommands,
      vk::AccessFlagBits2::eShaderRead
    );
  }

  // Shared validation for single-mip texture updates.
  hierro::Status validate_texture_region_update(const Texture& texture, const char* what) {
    const auto& impl = TextureInternal::get(texture);
    if (!impl.image || impl.image->image == nullptr) {
      return hierro::InvalidArgument(std::string(what) + ": texture has no image");
    }
    if (impl.image->image_view_info.subresourceRange.levelCount != 1) {
      return hierro::InvalidArgument(
        std::string(what) + ": only single-mip textures can be updated"
      );
    }
    const auto& info = texture.info();
    if (info.width == 0 || info.height == 0) {
      return hierro::InvalidArgument(std::string(what) + ": texture has no recorded shape");
    }
    return hierro::Ok();
  }

  // Shared validation for readback destinations (graph image or texture).
  struct ReadbackRegionLayout {
    uint64_t row_bytes = 0;
    uint64_t stride = 0;
  };

  hierro::StatusOr<ReadbackRegionLayout> validate_readback_region_layout(
    Rect2D region,
    uint32_t extent_width,
    uint32_t extent_height,
    uint32_t bytes_per_pixel,
    std::span<uint8_t> dst,
    uint32_t dst_stride,
    const char* what
  ) {
    if (region.x < 0 || region.y < 0) {
      return hierro::InvalidArgument(
        std::string(what) + ": region origin must be non-negative"
      );
    }
    if (
      uint64_t(region.x) + region.width > extent_width
      || uint64_t(region.y) + region.height > extent_height
    ) {
      return hierro::InvalidArgument(std::string(what) + ": region is outside the image");
    }
    if (bytes_per_pixel == 0) {
      return hierro::InvalidArgument(std::string(what) + ": unsupported texel size");
    }
    const uint64_t row_bytes = uint64_t(region.width) * bytes_per_pixel;
    const uint64_t stride = dst_stride == 0 ? row_bytes : uint64_t(dst_stride);
    if (stride < row_bytes) {
      return hierro::InvalidArgument(
        std::string(what) + ": dst_stride is smaller than one row of texels"
      );
    }
    const uint64_t required = uint64_t(region.height - 1) * stride + row_bytes;
    if (uint64_t(dst.size()) < required) {
      return hierro::InvalidArgument(
        std::string(what) + ": destination buffer is too small"
      );
    }
    return ReadbackRegionLayout { row_bytes, stride };
  }

  // Shared single-mip region upload: acquire (shader-read -> transfer-dst),
  // copy every region from the staging buffer, then release back to
  // shader-read.
  hierro::Status record_texture_region_upload(
    vk::raii::CommandBuffer& command_buffer,
    vk::Buffer staging_buffer,
    vk::Image image,
    std::span<const vk::BufferImageCopy> copies
  ) {
    const auto range = single_mip_color_range();
    emit_image_barrier(command_buffer, make_acquire_transfer_dst(image, range));
    command_buffer.copyBufferToImage(
      staging_buffer,
      image,
      vk::ImageLayout::eTransferDstOptimal,
      copies
    );
    emit_image_barrier(command_buffer, make_release_transfer_dst(image, range));
    return hierro::Ok();
  }

  vk::ImageMemoryBarrier2 make_batched_acquire_transfer_dst(vk::Image image) {
    return make_image_barrier(
      image,
      single_mip_color_range(),
      vk::ImageLayout::eShaderReadOnlyOptimal,
      vk::ImageLayout::eTransferDstOptimal,
      vk::PipelineStageFlagBits2::eAllGraphics | vk::PipelineStageFlagBits2::eComputeShader,
      vk::AccessFlagBits2::eShaderSampledRead,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferWrite
    );
  }

  vk::ImageMemoryBarrier2 make_batched_release_transfer_dst(vk::Image image) {
    return make_image_barrier(
      image,
      single_mip_color_range(),
      vk::ImageLayout::eTransferDstOptimal,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferWrite,
      vk::PipelineStageFlagBits2::eAllGraphics | vk::PipelineStageFlagBits2::eComputeShader,
      vk::AccessFlagBits2::eShaderSampledRead
    );
  }

  vk::ImageMemoryBarrier2 make_upload_overwrite_barrier(vk::Image image) {
    return make_image_barrier(
      image,
      single_mip_color_range(),
      vk::ImageLayout::eTransferDstOptimal,
      vk::ImageLayout::eTransferDstOptimal,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferWrite,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferWrite
    );
  }
} // namespace


namespace {

hierro::StatusOr<vk::DeviceSize> reserve_aligned_staging(
  vk::DeviceSize& total,
  vk::DeviceSize size,
  vk::DeviceSize alignment,
  const char* align_overflow_msg,
  const char* size_overflow_msg
) {
  const auto max_size = std::numeric_limits<vk::DeviceSize>::max();
  if (total > max_size - (alignment - 1)) {
    return hierro::ResourceExhausted(align_overflow_msg);
  }
  const vk::DeviceSize aligned = (total + alignment - 1) / alignment * alignment;
  if (size > max_size - aligned) {
    return hierro::ResourceExhausted(size_overflow_msg);
  }
  total = aligned + size;
  return aligned;
}

hierro::Status copy_readback_rows(
  BufferInternal& staging,
  vk::DeviceSize staging_size,
  uint32_t height,
  ReadbackRegionLayout layout,
  std::span<uint8_t> dst,
  const char* what
) {
  // No-op on coherent memory.
  HIERRO_RETURN_IF_ERROR(staging.invalidate());
  const auto mapped = staging.mapped();
  if (mapped.size() < staging_size) {
    return hierro::Internal(
      std::string(what) + ": staging buffer is smaller than the copy"
    );
  }
  for (uint32_t row = 0; row < height; ++row) {
    std::memcpy(
      dst.data() + size_t(row) * size_t(layout.stride),
      mapped.data() + size_t(row) * size_t(layout.row_bytes),
      size_t(layout.row_bytes)
    );
  }
  return hierro::Ok();
}

hierro::StatusOr<Image*> validate_graph_image_readable(
  RenderGraph& graph,
  ImageId id,
  const char* what
) {
  auto& impl = RenderGraphInternal::get(graph);
  auto* image = impl.image_of(id);
  if (!image) {
    return hierro::NotFound(
      std::string(what) + ": " + impl.describe(id)
      + " not allocated yet (call render_frame() first?)"
    );
  }
  if (!impl.is_initialized(id)) {
    return hierro::FailedPrecondition(
      std::string(what) + ": " + impl.describe(id) + " has never been written"
    );
  }
  return image;
}

RenderGraph::Impl::ImageTracingState transfer_read_image_state() {
  return RenderGraph::Impl::ImageTracingState {
    vk::PipelineStageFlagBits2::eTransfer,
    vk::AccessFlagBits2::eTransferRead,
    vk::ImageLayout::eTransferSrcOptimal,
  };
}

std::optional<vk::ImageMemoryBarrier2> transition_graph_image_to_transfer_src(
  RenderGraph& graph,
  ImageId id,
  vk::Image image
) {
  auto& impl = RenderGraphInternal::get(graph);
  RenderGraph::Impl::ImageTracingState current {};
  if (id == ImageId::swapchain()) {
    for (const auto& [candidate, state] : impl.swapchain_states_) {
      if (candidate == image) {
        current = state;
        break;
      }
    }
  } else {
    if (id.id >= impl.current_image_states_.size()) {
      impl.current_image_states_.resize(id.id + 1);
    }
    current = impl.current_image_states_[id.id];
  }
  const auto transfer_read = transfer_read_image_state();
  return RenderGraph::Impl::transition_barrier(
    current,
    transfer_read,
    image,
    single_mip_color_range(),
    vk::PipelineStageFlagBits2::eTopOfPipe
  );
}

void mark_graph_image_transfer_src(RenderGraph& graph, ImageId id) {
  auto& impl = RenderGraphInternal::get(graph);
  const auto transfer_read = transfer_read_image_state();
  if (id == ImageId::swapchain()) {
    auto* image = impl.image_of(id);
    if (!image) {
      return;
    }
    for (auto& [candidate, state] : impl.swapchain_states_) {
      if (candidate == image->image) {
        state = transfer_read;
        return;
      }
    }
    impl.swapchain_states_.emplace_back(image->image, transfer_read);
    return;
  }
  if (id.id >= impl.current_image_states_.size()) {
    impl.current_image_states_.resize(id.id + 1);
  }
  impl.current_image_states_[id.id] = transfer_read;
}

void record_texture_readback(
  vk::raii::CommandBuffer& command_buffer,
  vk::Image image,
  vk::Buffer staging_buffer,
  Rect2D region,
  vk::DeviceSize staging_size
) {
  const auto range = single_mip_color_range();
  emit_image_barrier(
    command_buffer,
    make_image_barrier(
      image,
      range,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      vk::ImageLayout::eTransferSrcOptimal,
      vk::PipelineStageFlagBits2::eAllCommands,
      vk::AccessFlagBits2::eShaderRead,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferRead
    )
  );
  const auto copy_region = make_buffer_image_copy(
    0,
    0,
    0,
    vk::Offset3D(region.x, region.y, 0),
    vk::Extent3D(region.width, region.height, 1)
  );
  command_buffer.copyImageToBuffer(
    image,
    vk::ImageLayout::eTransferSrcOptimal,
    staging_buffer,
    copy_region
  );
  emit_image_barrier(
    command_buffer,
    make_image_barrier(
      image,
      range,
      vk::ImageLayout::eTransferSrcOptimal,
      vk::ImageLayout::eShaderReadOnlyOptimal,
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferRead,
      vk::PipelineStageFlagBits2::eAllCommands,
      vk::AccessFlagBits2::eShaderRead
    )
  );
  emit_buffer_barrier(
    command_buffer,
    make_host_read_barrier(staging_buffer, 0, staging_size)
  );
}

struct ReadbackImageCopy {
  ImageId id;
  Image* image = nullptr;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t bytes_per_pixel = 0;
  vk::DeviceSize offset = 0;
};

template<typename T>
hierro::StatusOr<std::vector<ReadbackImageCopy>> plan_readback_images(
  const TransferManager& manager,
  std::span<const ImageId> ids,
  RenderGraph& graph,
  vk::DeviceSize& total
) {
  // Conservatively align image-to-buffer copy offsets to 256B.
  constexpr vk::DeviceSize kAlignment = 256;
  total = 0;
  std::vector<ReadbackImageCopy> copies;
  copies.reserve(ids.size());
  for (auto id : ids) {
    HIERRO_ASSIGN_OR_RETURN(auto* image, validate_graph_image_readable(graph, id, "readback"));
    HIERRO_ASSIGN_OR_RETURN(
      auto bytes_per_pixel,
      ReadbackTraits<T>::bytes_per_pixel(image->image_view_info.format)
    );
    HIERRO_ASSIGN_OR_RETURN(auto extent, manager.image_extent(graph, id));
    const auto max_size = std::numeric_limits<vk::DeviceSize>::max();
    if (vk::DeviceSize(extent.width) > max_size / extent.height) {
      return hierro::ResourceExhausted("readback: image pixel count overflows VkDeviceSize");
    }
    const vk::DeviceSize pixels = vk::DeviceSize(extent.width) * extent.height;
    if (pixels > max_size / bytes_per_pixel) {
      return hierro::ResourceExhausted("readback: staging size overflows VkDeviceSize");
    }
    const vk::DeviceSize copy_size = pixels * bytes_per_pixel;
    HIERRO_ASSIGN_OR_RETURN(
      auto offset,
      reserve_aligned_staging(
        total,
        copy_size,
        kAlignment,
        "readback: staging size overflows VkDeviceSize",
        "readback: staging size overflows VkDeviceSize"
      )
    );
    copies.push_back(ReadbackImageCopy {
      id,
      image,
      extent.width,
      extent.height,
      bytes_per_pixel,
      offset,
    });
  }
  return copies;
}

void record_readback_images(
  vk::raii::CommandBuffer& command_buffer,
  RenderGraph& graph,
  vk::Buffer staging_buffer,
  std::span<const ReadbackImageCopy> copies,
  vk::DeviceSize total_size
) {
  std::vector<vk::ImageMemoryBarrier2> barriers;
  barriers.reserve(copies.size());
  std::unordered_set<ImageId> barrier_ids;
  for (const auto& copy : copies) {
    if (!barrier_ids.insert(copy.id).second) {
      continue; // Multiple output planes can read the same image; barrier it once.
    }
    if (
      auto barrier = transition_graph_image_to_transfer_src(graph, copy.id, copy.image->image)
    ) {
      barriers.push_back(*barrier);
    }
  }
  emit_image_barriers(command_buffer, barriers);
  for (const auto& copy : copies) {
    const auto region = make_buffer_image_copy(
      copy.offset,
      0,
      0,
      vk::Offset3D(0, 0, 0),
      vk::Extent3D(copy.width, copy.height, 1)
    );
    command_buffer.copyImageToBuffer(
      copy.image->image,
      vk::ImageLayout::eTransferSrcOptimal,
      staging_buffer,
      region
    );
  }
  emit_buffer_barrier(
    command_buffer,
    make_host_read_barrier(staging_buffer, 0, total_size)
  );
}

} // namespace

hierro::StatusOr<TransferManager::StagingBuffer>
TransferManager::staging_buffer(vk::DeviceSize size, StagingPurpose purpose) {
  if (size == 0) {
    return hierro::InvalidArgument("staging_buffer: zero-size request");
  }
  const bool upload = purpose == StagingPurpose::eUpload;
  const auto usage =
    upload ? vk::BufferUsageFlagBits::eTransferSrc : vk::BufferUsageFlagBits::eTransferDst;
  const auto access =
    upload ? BufferInternal::HostAccess::eSequentialWrite : BufferInternal::HostAccess::eRandom;
  constexpr vk::DeviceSize kMaxCachedUploadSize = 16u << 20;
  if (upload && size > kMaxCachedUploadSize) {
    HIERRO_ASSIGN_OR_RETURN(
      auto temporary,
      BufferInternal::init(
        *this->gpu_,
        vk::BufferCreateInfo().setSize(size).setUsage(usage),
        access
      )
    );
    auto* raw = temporary.get();
    return StagingBuffer { std::move(temporary), raw };
  }
  std::unique_ptr<BufferInternal>& buffer =
    upload ? this->upload_staging_ : this->readback_staging_;
  if (buffer != nullptr && buffer->size() >= size) {
    return StagingBuffer { nullptr, buffer.get() };
  }
  vk::DeviceSize want = 1u << 20;
  while (want < size) {
    if (want > std::numeric_limits<vk::DeviceSize>::max() / 2) {
      return hierro::ResourceExhausted("staging_buffer: requested size overflows VkDeviceSize");
    }
    want *= 2;
  }
  HIERRO_ASSIGN_OR_RETURN(
    buffer,
    BufferInternal::init(*this->gpu_, vk::BufferCreateInfo().setSize(want).setUsage(usage), access)
  );
  return StagingBuffer { nullptr, buffer.get() };
}

hierro::Status TransferManager::upload_buffer_to_image(
  vk::Buffer staging_buffer,
  vk::Image image,
  uint32_t width,
  uint32_t height,
  uint32_t mip_levels,
  vk::Format image_format
) {
  if (mip_levels == 0) {
    return hierro::InvalidArgument("upload_buffer_to_image: mip level count must be non-zero");
  }
  if (mip_levels > 1) {
    const auto properties = this->gpu_->device->physical_device.getFormatProperties(image_format);
    if (!(properties.optimalTilingFeatures
          & vk::FormatFeatureFlagBits::eSampledImageFilterLinear)) {
      return hierro::Unsupported("texture image format does not support linear blitting");
    }
  }

  return this->gpu_->submit_immediate(
    [&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      const auto initialize = make_image_barrier(
        image,
        vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, mip_levels, 0, 1),
        vk::ImageLayout::eUndefined,
        vk::ImageLayout::eTransferDstOptimal,
        vk::PipelineStageFlagBits2::eTopOfPipe,
        {},
        vk::PipelineStageFlagBits2::eTransfer,
        vk::AccessFlagBits2::eTransferWrite
      );
      emit_image_barrier(command_buffer, initialize);

      const auto region = make_buffer_image_copy(
        0,
        0,
        0,
        vk::Offset3D(0, 0, 0),
        vk::Extent3D(width, height, 1)
      );
      command_buffer
        .copyBufferToImage(staging_buffer, image, vk::ImageLayout::eTransferDstOptimal, region);

      auto transition = [&](
                          uint32_t level,
                          vk::ImageLayout old_layout,
                          vk::ImageLayout new_layout,
                          vk::AccessFlags2 src_access,
                          vk::AccessFlags2 dst_access
                        ) {
        const vk::PipelineStageFlags2 dst_stage =
          new_layout == vk::ImageLayout::eShaderReadOnlyOptimal
          ? vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eAllCommands)
          : vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eTransfer);
        emit_image_barrier(
          command_buffer,
          make_image_barrier(
            image,
            vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, level, 1, 0, 1),
            old_layout,
            new_layout,
            vk::PipelineStageFlagBits2::eTransfer,
            src_access,
            dst_stage,
            dst_access
          )
        );
      };

      uint32_t mip_width = width;
      uint32_t mip_height = height;
      for (uint32_t level = 1; level < mip_levels; ++level) {
        transition(
          level - 1,
          vk::ImageLayout::eTransferDstOptimal,
          vk::ImageLayout::eTransferSrcOptimal,
          vk::AccessFlagBits2::eTransferWrite,
          vk::AccessFlagBits2::eTransferRead
        );
        vk::ArrayWrapper1D<vk::Offset3D, 2> src_offsets, dst_offsets;
        src_offsets[0] = vk::Offset3D(0, 0, 0);
        src_offsets[1] =
          vk::Offset3D(static_cast<int32_t>(mip_width), static_cast<int32_t>(mip_height), 1);
        dst_offsets[0] = vk::Offset3D(0, 0, 0);
        dst_offsets[1] = vk::Offset3D(
          static_cast<int32_t>(std::max(1u, mip_width / 2)),
          static_cast<int32_t>(std::max(1u, mip_height / 2)),
          1
        );
        vk::ImageBlit blit = { {}, src_offsets, {}, dst_offsets };
        blit.srcSubresource =
          vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor, level - 1, 0, 1);
        blit.dstSubresource =
          vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor, level, 0, 1);
        command_buffer.blitImage(
          image,
          vk::ImageLayout::eTransferSrcOptimal,
          image,
          vk::ImageLayout::eTransferDstOptimal,
          { blit },
          vk::Filter::eLinear
        );
        transition(
          level - 1,
          vk::ImageLayout::eTransferSrcOptimal,
          vk::ImageLayout::eShaderReadOnlyOptimal,
          vk::AccessFlagBits2::eTransferRead,
          vk::AccessFlagBits2::eShaderRead
        );
        mip_width = std::max(1u, mip_width / 2);
        mip_height = std::max(1u, mip_height / 2);
      }
      transition(
        mip_levels - 1,
        vk::ImageLayout::eTransferDstOptimal,
        vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::AccessFlagBits2::eTransferWrite,
        vk::AccessFlagBits2::eShaderRead
      );
      return hierro::Ok();
    }
  );
}

namespace {

struct CubemapFaceCopy {
  vk::DeviceSize offset = 0;
  uint32_t level = 0;
  uint32_t face = 0;
  uint32_t extent = 0;
  std::span<const uint8_t> data;
};

struct CubemapUploadPlan {
  std::vector<CubemapFaceCopy> copies;
  vk::DeviceSize total_size = 0;
};

uint32_t cubemap_mip_extent(uint32_t face_size, uint32_t level) {
  return std::max(1u, face_size >> level);
}

std::span<const uint8_t> cubemap_face_data(
  std::span<const std::span<const uint8_t>> mip_face_data,
  uint32_t level,
  uint32_t face
) {
  const size_t index = size_t(level) * 6u + face;
  return index < mip_face_data.size() ? mip_face_data[index] : std::span<const uint8_t> {};
}

bool cubemap_has_upload_data(
  std::span<const std::span<const uint8_t>> mip_face_data,
  uint32_t mip_levels
) {
  for (uint32_t level = 0; level < mip_levels; ++level) {
    for (uint32_t face = 0; face < 6u; ++face) {
      if (!cubemap_face_data(mip_face_data, level, face).empty()) {
        return true;
      }
    }
  }
  return false;
}

hierro::StatusOr<CubemapUploadPlan> plan_cubemap_upload(
  uint32_t face_size,
  uint32_t mip_levels,
  uint32_t texel_bytes,
  std::span<const std::span<const uint8_t>> mip_face_data
) {
  uint32_t max_mips = 1;
  for (uint32_t size = face_size; size > 1; size >>= 1) {
    ++max_mips;
  }
  if (mip_levels > max_mips) {
    return hierro::InvalidArgument(
      "upload_cubemap_image: too many mip levels for face size"
    );
  }
  const size_t expected_slots = size_t(mip_levels) * 6u;
  if (mip_face_data.size() > expected_slots) {
    return hierro::InvalidArgument(
      "upload_cubemap_image: mip_face_data has more than mip_levels * 6 entries"
    );
  }

  CubemapUploadPlan plan;
  plan.copies.reserve(mip_face_data.size());
  const auto max_size = std::numeric_limits<vk::DeviceSize>::max();
  for (uint32_t level = 0; level < mip_levels; ++level) {
    const uint32_t extent = cubemap_mip_extent(face_size, level);
    HIERRO_ASSIGN_OR_RETURN(
      auto expected_size,
      texture_data::data_size(extent, extent, texel_bytes)
    );
    for (uint32_t face = 0; face < 6u; ++face) {
      const auto data = cubemap_face_data(mip_face_data, level, face);
      if (data.empty()) {
        continue;
      }
      if (data.size() != expected_size) {
        return hierro::InvalidArgument(
          "upload_cubemap_image: face data size does not match its mip dimensions"
        );
      }
      if (plan.total_size > max_size - 3u) {
        return hierro::ResourceExhausted("upload_cubemap_image: staging size overflow");
      }
      const vk::DeviceSize aligned = (plan.total_size + 3u) & ~vk::DeviceSize(3u);
      if (data.size() > max_size - aligned) {
        return hierro::ResourceExhausted("upload_cubemap_image: staging size overflow");
      }
      plan.copies.push_back(CubemapFaceCopy { aligned, level, face, extent, data });
      plan.total_size = aligned + vk::DeviceSize(data.size());
    }
  }
  return plan;
}

void blit_missing_cubemap_mips(
  vk::raii::CommandBuffer& command_buffer,
  vk::Image image,
  vk::ImageSubresourceRange full_range,
  uint32_t face_size,
  uint32_t mip_levels,
  std::span<const std::span<const uint8_t>> mip_face_data,
  bool linear_blit
) {
  if (!cubemap_has_upload_data(mip_face_data, mip_levels)) {
    return;
  }
  for (uint32_t level = 1; level < mip_levels; ++level) {
    bool has_missing_face = false;
    for (uint32_t face = 0; face < 6u; ++face) {
      if (cubemap_face_data(mip_face_data, level, face).empty()) {
        has_missing_face = true;
        break;
      }
    }
    if (!has_missing_face) {
      continue;
    }
    emit_image_barrier(
      command_buffer,
      make_image_barrier(
        image,
        full_range,
        vk::ImageLayout::eGeneral,
        vk::ImageLayout::eGeneral,
        vk::PipelineStageFlagBits2::eTransfer,
        vk::AccessFlagBits2::eTransferWrite,
        vk::PipelineStageFlagBits2::eTransfer,
        vk::AccessFlagBits2::eTransferRead | vk::AccessFlagBits2::eTransferWrite
      )
    );
    const uint32_t previous_extent = cubemap_mip_extent(face_size, level - 1);
    const uint32_t current_extent = cubemap_mip_extent(face_size, level);
    for (uint32_t face = 0; face < 6u; ++face) {
      if (!cubemap_face_data(mip_face_data, level, face).empty()) {
        continue;
      }
      vk::ArrayWrapper1D<vk::Offset3D, 2> src_offsets, dst_offsets;
      src_offsets[0] = vk::Offset3D(0, 0, 0);
      src_offsets[1] = vk::Offset3D(
        static_cast<int32_t>(previous_extent),
        static_cast<int32_t>(previous_extent),
        1
      );
      dst_offsets[0] = vk::Offset3D(0, 0, 0);
      dst_offsets[1] = vk::Offset3D(
        static_cast<int32_t>(current_extent),
        static_cast<int32_t>(current_extent),
        1
      );
      vk::ImageBlit blit = { {}, src_offsets, {}, dst_offsets };
      blit.srcSubresource =
        vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor, level - 1, face, 1);
      blit.dstSubresource =
        vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor, level, face, 1);
      command_buffer.blitImage(
        image,
        vk::ImageLayout::eGeneral,
        image,
        vk::ImageLayout::eGeneral,
        { blit },
        linear_blit ? vk::Filter::eLinear : vk::Filter::eNearest
      );
    }
  }
}

void record_cubemap_upload(
  vk::raii::CommandBuffer& command_buffer,
  vk::Image image,
  vk::Buffer staging_buffer,
  uint32_t face_size,
  uint32_t mip_levels,
  std::span<const std::span<const uint8_t>> mip_face_data,
  const CubemapUploadPlan& plan,
  bool linear_blit
) {
  const auto full_range =
    vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, mip_levels, 0, 6);
  const auto initialize = make_image_barrier(
    image,
    full_range,
    vk::ImageLayout::eUndefined,
    vk::ImageLayout::eGeneral,
    vk::PipelineStageFlagBits2::eTopOfPipe,
    {},
    vk::PipelineStageFlagBits2::eTransfer,
    vk::AccessFlagBits2::eTransferWrite
  );
  emit_image_barrier(command_buffer, initialize);

  const vk::ClearColorValue clear {};
  const std::array<vk::ImageSubresourceRange, 1> full_ranges { full_range };
  command_buffer.clearColorImage(
    image,
    vk::ImageLayout::eGeneral,
    clear,
    full_ranges
  );

  std::vector<vk::BufferImageCopy> regions;
  regions.reserve(plan.copies.size());
  for (const auto& copy : plan.copies) {
    regions.push_back(make_buffer_image_copy(
      copy.offset,
      copy.level,
      copy.face,
      vk::Offset3D(0, 0, 0),
      vk::Extent3D(copy.extent, copy.extent, 1)
    ));
  }
  if (!regions.empty()) {
    command_buffer.copyBufferToImage(
      staging_buffer,
      image,
      vk::ImageLayout::eGeneral,
      regions
    );
  }

  if (!plan.copies.empty()) {
    blit_missing_cubemap_mips(
      command_buffer,
      image,
      full_range,
      face_size,
      mip_levels,
      mip_face_data,
      linear_blit
    );
  }

  const auto release = make_image_barrier(
    image,
    full_range,
    vk::ImageLayout::eGeneral,
    vk::ImageLayout::eShaderReadOnlyOptimal,
    vk::PipelineStageFlagBits2::eTransfer,
    vk::AccessFlagBits2::eTransferWrite,
    vk::PipelineStageFlagBits2::eAllCommands,
    vk::AccessFlagBits2::eShaderRead
  );
  emit_image_barrier(command_buffer, release);
}

} // namespace

hierro::Status TransferManager::upload_cubemap_image(
  vk::Image image,
  uint32_t face_size,
  uint32_t mip_levels,
  vk::Format format,
  std::span<const std::span<const uint8_t>> mip_face_data
) {
  if (!image || face_size == 0 || mip_levels == 0) {
    return hierro::InvalidArgument("upload_cubemap_image: invalid image or dimensions");
  }
  const auto texel_bytes = texture_data::texel_size(format);
  if (!texel_bytes) {
    return hierro::InvalidArgument("upload_cubemap_image: unsupported format");
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto plan,
    plan_cubemap_upload(face_size, mip_levels, *texel_bytes, mip_face_data)
  );

  StagingBuffer staging;
  if (plan.total_size > 0) {
    HIERRO_ASSIGN_OR_RETURN(
      staging,
      this->staging_buffer(plan.total_size, StagingPurpose::eUpload)
    );
    for (const auto& copy : plan.copies) {
      HIERRO_RETURN_IF_ERROR(
        staging.buffer->write(copy.offset, copy.data.data(), copy.data.size())
      );
    }
  }

  const bool linear_blit =
    (this->gpu_->device->physical_device.getFormatProperties(format).optimalTilingFeatures
     & vk::FormatFeatureFlagBits::eSampledImageFilterLinear)
    == vk::FormatFeatureFlagBits::eSampledImageFilterLinear;

  return this->gpu_->submit_immediate(
    [&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      const vk::Buffer staging_buffer =
        staging.buffer ? staging.buffer->buffer : vk::Buffer {};
      record_cubemap_upload(
        command_buffer,
        image,
        staging_buffer,
        face_size,
        mip_levels,
        mip_face_data,
        plan,
        linear_blit
      );
      return hierro::Ok();
    }
  );
}
hierro::Status TransferManager::update_texture(Texture& texture, vk::Buffer staging_buffer) {
  HIERRO_RETURN_IF_ERROR(this->flush_pending_uploads());
  HIERRO_RETURN_IF_ERROR(validate_texture_region_update(texture, "update_texture"));
  auto& impl = TextureInternal::get(texture);
  const auto& info = texture.info();
  const std::array<vk::BufferImageCopy, 1> copies {
    make_buffer_image_copy(
      0,
      0,
      0,
      vk::Offset3D(0, 0, 0),
      vk::Extent3D(info.width, info.height, 1)
    ),
  };
  const vk::Image image = impl.image->image;
  return this->gpu_->submit_immediate(
    [&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      return record_texture_region_upload(command_buffer, staging_buffer, image, copies);
    }
  );
}

hierro::Status TransferManager::update_texture_regions(
  Texture& texture,
  std::span<const TextureRegionUpload> regions
) {
  HIERRO_RETURN_IF_ERROR(validate_texture_region_update(texture, "update_texture_regions"));
  auto& impl = TextureInternal::get(texture);
  const auto& info = texture.info();
  if (info.texel_bytes == 0) {
    return hierro::InvalidArgument("update_texture_regions: texture has no recorded shape");
  }
  HIERRO_RETURN_IF_ERROR(texture_data::validate_region_uploads(
    info.width,
    info.height,
    info.texel_bytes,
    regions
  ));

  // Pack every region's rows tightly (dropping any source padding) into one
  // staging buffer, aligned like the batched upload_textures path.
  constexpr vk::DeviceSize kAlignment = 256;
  struct PackedRegion {
    const TextureRegionUpload* region = nullptr;
    vk::DeviceSize offset = 0;
  };
  std::vector<PackedRegion> packed;
  packed.reserve(regions.size());
  vk::DeviceSize total = 0;
  for (const auto& region : regions) {
    if (region.width == 0 || region.height == 0) {
      continue;
    }
    const uint64_t packed_size = uint64_t(region.width) * region.height * info.texel_bytes;
    if (packed_size > std::numeric_limits<vk::DeviceSize>::max()) {
      return hierro::ResourceExhausted("update_texture_regions: staging size overflow");
    }
    HIERRO_ASSIGN_OR_RETURN(
      auto offset,
      reserve_aligned_staging(
        total,
        static_cast<vk::DeviceSize>(packed_size),
        kAlignment,
        "update_texture_regions: staging size overflow",
        "update_texture_regions: staging size overflow"
      )
    );
    packed.push_back(PackedRegion { &region, offset });
  }
  if (packed.empty()) {
    return hierro::Ok();
  }

  // Pending uploads can outlive this call (until the next frame records them),
  // so each queued upload owns its own staging buffer rather than reusing the
  // synchronous upload cache.
  HIERRO_ASSIGN_OR_RETURN(
    auto staging,
    BufferInternal::init(
      *this->gpu_,
      vk::BufferCreateInfo().setSize(total).setUsage(vk::BufferUsageFlagBits::eTransferSrc),
      BufferInternal::HostAccess::eSequentialWrite
    )
  );
  for (const auto& entry : packed) {
    const auto& region = *entry.region;
    const uint64_t row_bytes = uint64_t(region.width) * info.texel_bytes;
    const uint64_t stride = texture_data::region_row_stride(region, info.texel_bytes);
    if (stride == row_bytes) {
      // Tightly packed: the rows are contiguous in the source span.
      HIERRO_RETURN_IF_ERROR(staging->write(
        static_cast<size_t>(entry.offset),
        region.pixels.data(),
        size_t(region.height) * size_t(row_bytes)
      ));
      continue;
    }
    for (uint32_t row = 0; row < region.height; ++row) {
      HIERRO_RETURN_IF_ERROR(staging->write(
        static_cast<size_t>(entry.offset) + size_t(row) * size_t(row_bytes),
        region.pixels.data() + size_t(row) * size_t(stride),
        size_t(row_bytes)
      ));
    }
  }

  std::vector<vk::BufferImageCopy> copies;
  copies.reserve(packed.size());
  for (const auto& entry : packed) {
    const auto& region = *entry.region;
    copies.push_back(make_buffer_image_copy(
      entry.offset,
      0,
      0,
      vk::Offset3D(static_cast<int32_t>(region.x), static_cast<int32_t>(region.y), 0),
      vk::Extent3D(region.width, region.height, 1)
    ));
  }

  const vk::Image image = impl.image->image;
  this->pending_region_uploads_.push_back(
    PendingRegionUpload { image, std::move(staging), std::move(copies) }
  );
  return hierro::Ok();
}

void TransferManager::record_pending_uploads(
  vk::CommandBuffer cb,
  std::vector<std::unique_ptr<BufferInternal>>& retired_stagings
) {
  if (this->pending_region_uploads_.empty()) {
    return;
  }

  std::vector<vk::Image> unique_images;
  unique_images.reserve(this->pending_region_uploads_.size());
  std::unordered_set<VkImage> seen;
  seen.reserve(this->pending_region_uploads_.size());
  for (const auto& upload : this->pending_region_uploads_) {
    const VkImage raw = static_cast<VkImage>(upload.image);
    if (seen.insert(raw).second) {
      unique_images.push_back(upload.image);
    }
  }

  std::vector<vk::ImageMemoryBarrier2> acquire;
  acquire.reserve(unique_images.size());
  for (const auto image : unique_images) {
    acquire.push_back(make_batched_acquire_transfer_dst(image));
  }
  if (!acquire.empty()) {
    cb.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(acquire));
  }

  std::unordered_set<VkImage> written;
  written.reserve(unique_images.size());
  for (const auto& upload : this->pending_region_uploads_) {
    if (!written.insert(static_cast<VkImage>(upload.image)).second) {
      // The same image is updated multiple times before a frame renders;
      // serialize the later copy so the last submission wins.
      const auto barrier = make_upload_overwrite_barrier(upload.image);
      cb.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(barrier));
    }
    if (upload.staging && upload.staging->buffer) {
      cb.copyBufferToImage(
        upload.staging->buffer,
        upload.image,
        vk::ImageLayout::eTransferDstOptimal,
        upload.copies
      );
    }
  }

  std::vector<vk::ImageMemoryBarrier2> release;
  release.reserve(unique_images.size());
  for (const auto image : unique_images) {
    release.push_back(make_batched_release_transfer_dst(image));
  }
  if (!release.empty()) {
    cb.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(release));
  }

  for (auto& upload : this->pending_region_uploads_) {
    if (upload.staging) {
      retired_stagings.push_back(std::move(upload.staging));
    }
  }
  this->pending_region_uploads_.clear();
}

hierro::Status TransferManager::flush_pending_uploads() {
  if (this->pending_region_uploads_.empty()) {
    return hierro::Ok();
  }
  std::vector<std::unique_ptr<BufferInternal>> retired_stagings;
  return this->gpu_->submit_immediate(
    [&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      this->record_pending_uploads(*command_buffer, retired_stagings);
      return hierro::Ok();
    }
  );
}

void TransferManager::drop_pending_uploads_for(vk::Image image) {
  std::erase_if(
    this->pending_region_uploads_,
    [image](const PendingRegionUpload& upload) { return upload.image == image; }
  );
}

hierro::Status
TransferManager::upload_textures(std::span<const TextureUpload> uploads, RenderGraph& graph) {
  HIERRO_RETURN_IF_ERROR(this->flush_pending_uploads());
  if (uploads.empty()) {
    return hierro::InvalidArgument("upload_textures: no textures");
  }
  constexpr vk::DeviceSize kAlignment = 256;

  struct Copy {
    Texture* texture = nullptr;
    vk::DeviceSize offset = 0;
    vk::DeviceSize size = 0;
  };

  std::vector<Copy> copies;
  copies.reserve(uploads.size());
  std::unordered_set<Texture*> uploaded_textures;
  uploaded_textures.reserve(uploads.size());
  vk::DeviceSize total = 0;
  for (auto& upload : uploads) {
    if (upload.texture == nullptr || upload.data == nullptr) {
      return hierro::InvalidArgument("upload_textures: null texture or data");
    }
    if (TextureInternal::get(*upload.texture).image == nullptr) {
      return hierro::InvalidArgument("upload_textures: texture has no image");
    }
    if (
      TextureInternal::get(*upload.texture).image->image_view_info.subresourceRange.levelCount != 1
    ) {
      return hierro::InvalidArgument("upload_textures: only single-mip textures can be replaced");
    }
    if (!uploaded_textures.insert(upload.texture).second) {
      return hierro::InvalidArgument("upload_textures: duplicate texture in batch");
    }
    const TextureInfo& info = upload.texture->info();
    if (info.width == 0 || info.height == 0 || info.texel_bytes == 0) {
      return hierro::InvalidArgument("upload_textures: texture has no recorded shape");
    }
    HIERRO_ASSIGN_OR_RETURN(auto size, texture_data::data_size(info.width, info.height, info.texel_bytes));
    HIERRO_ASSIGN_OR_RETURN(
      auto offset,
      reserve_aligned_staging(
        total,
        size,
        kAlignment,
        "upload_textures: staging offset overflow",
        "upload_textures: staging size overflow"
      )
    );
    copies.push_back(Copy { upload.texture, offset, size });
  }

  HIERRO_ASSIGN_OR_RETURN(auto staging, this->staging_buffer(total, StagingPurpose::eUpload));
  for (size_t i = 0; i < copies.size(); i++) {
    HIERRO_RETURN_IF_ERROR(staging.buffer->write(copies[i].offset, uploads[i].data, copies[i].size));
  }

  std::vector<vk::ImageMemoryBarrier2> acquire;
  acquire.reserve(copies.size());
  for (auto& copy : copies) {
    acquire.push_back(make_acquire_transfer_dst(
      TextureInternal::get(*copy.texture).image->image,
      single_mip_color_range()
    ));
  }

  HIERRO_RETURN_IF_ERROR(
    this->gpu_->submit_immediate([&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      emit_image_barriers(command_buffer, acquire);
      for (auto& copy : copies) {
        const TextureInfo& info = copy.texture->info();
        const auto region = make_buffer_image_copy(
          copy.offset,
          0,
          0,
          vk::Offset3D(0, 0, 0),
          vk::Extent3D(info.width, info.height, 1)
        );
        command_buffer.copyBufferToImage(
          staging.buffer->buffer,
          TextureInternal::get(*copy.texture).image->image,
          vk::ImageLayout::eTransferDstOptimal,
          region
        );
      }
      std::vector<vk::ImageMemoryBarrier2> release;
      release.reserve(copies.size());
      for (auto& copy : copies) {
        release.push_back(make_release_transfer_dst(
          TextureInternal::get(*copy.texture).image->image,
          single_mip_color_range()
        ));
      }
      emit_image_barriers(command_buffer, release);
      return hierro::Ok();
    })
  );

  auto& graph_impl = RenderGraphInternal::get(graph);
  for (size_t index = 1; index < graph_impl.registered_.size(); ++index) {
    if (!graph_impl.registered_[index]) {
      continue;
    }
    auto& entry = *graph_impl.registered_[index];
    if (entry.texture && uploaded_textures.contains(entry.texture)) {
      if (index >= graph_impl.current_image_states_.size()) {
        graph_impl.current_image_states_.resize(index + 1);
      }
      graph_impl.current_image_states_[index] = {
        vk::PipelineStageFlagBits2::eAllCommands,
        vk::AccessFlagBits2::eShaderRead,
        vk::ImageLayout::eShaderReadOnlyOptimal,
      };
    }
  }
  return hierro::Ok();
}


namespace {

hierro::Status validate_mesh_data(const MeshData& parsed) {
  if (parsed.vertices.empty() || parsed.indices.empty()) {
    return hierro::InvalidArgument("create_geometry: vertices and indices must be non-empty");
  }
  if (parsed.indices.size() > std::numeric_limits<uint32_t>::max()) {
    return hierro::ResourceExhausted("create_geometry: index count exceeds uint32_t");
  }
  for (uint32_t index : parsed.indices) {
    if (index >= parsed.vertices.size()) {
      return hierro::InvalidArgument("create_geometry: index references a missing vertex");
    }
  }
  if (parsed.vertices.size() > std::numeric_limits<vk::DeviceSize>::max() / sizeof(Vertex)) {
    return hierro::ResourceExhausted("create_geometry: vertex buffer size overflows VkDeviceSize");
  }
  if (!parsed.skin_weights.empty() && parsed.skin_weights.size() != parsed.vertices.size()) {
    return hierro::InvalidArgument("create_geometry: skin weights must match vertex count");
  }
  if (
    parsed.skin_weights.size() > std::numeric_limits<vk::DeviceSize>::max() / sizeof(SkinVertex)
  ) {
    return hierro::ResourceExhausted("create_geometry: skin buffer size overflows VkDeviceSize");
  }
  return hierro::Ok();
}

MeshBounds compute_mesh_bounds(std::span<const Vertex> vertices) {
  MeshBounds bounds;
  bounds.aabb_min = vertices.front().pos;
  bounds.aabb_max = vertices.front().pos;
  for (const auto& vertex : vertices) {
    bounds.aabb_min = glm::min(bounds.aabb_min, vertex.pos);
    bounds.aabb_max = glm::max(bounds.aabb_max, vertex.pos);
  }
  bounds.sphere_center = (bounds.aabb_min + bounds.aabb_max) * 0.5f;
  float radius_sq = 0.f;
  for (const auto& vertex : vertices) {
    const glm::vec3 offset = vertex.pos - bounds.sphere_center;
    radius_sq = std::max(radius_sq, glm::dot(offset, offset));
  }
  bounds.sphere_radius = std::sqrt(radius_sq);
  bounds.valid = true;
  return bounds;
}

struct GeometryStagingLayout {
  vk::DeviceSize vertex_size = 0;
  vk::DeviceSize index_offset = 0;
  vk::DeviceSize index_size = 0;
  vk::DeviceSize skin_offset = 0;
  vk::DeviceSize skin_size = 0;
  vk::DeviceSize total_size = 0;
};

hierro::StatusOr<GeometryStagingLayout> compute_geometry_staging_layout(
  const MeshData& parsed
) {
  const vk::DeviceSize vertex_size = vk::DeviceSize(sizeof(Vertex)) * parsed.vertices.size();
  const vk::DeviceSize index_size = vk::DeviceSize(sizeof(uint32_t)) * parsed.indices.size();
  const vk::DeviceSize skin_size =
    vk::DeviceSize(sizeof(SkinVertex)) * parsed.skin_weights.size();
  if (vertex_size > std::numeric_limits<vk::DeviceSize>::max() - 15) {
    return hierro::ResourceExhausted(
      "create_geometry: aligned vertex size overflows VkDeviceSize"
    );
  }
  const vk::DeviceSize index_offset = (vertex_size + 3) & ~vk::DeviceSize(3);
  if (index_offset > std::numeric_limits<vk::DeviceSize>::max() - index_size - 15) {
    return hierro::ResourceExhausted(
      "create_geometry: staging buffer size overflows VkDeviceSize"
    );
  }
  const vk::DeviceSize skin_offset = (index_offset + index_size + 15) & ~vk::DeviceSize(15);
  if (skin_offset > std::numeric_limits<vk::DeviceSize>::max() - skin_size) {
    return hierro::ResourceExhausted(
      "create_geometry: staging buffer size overflows VkDeviceSize"
    );
  }
  return GeometryStagingLayout {
    vertex_size,
    index_offset,
    index_size,
    skin_offset,
    skin_size,
    skin_offset + skin_size,
  };
}

void record_geometry_upload(
  vk::raii::CommandBuffer& command_buffer,
  vk::Buffer staging_buffer,
  const GeometryStagingLayout& layout,
  vk::Buffer vertex_buffer,
  vk::Buffer index_buffer,
  vk::Buffer skin_weights_buffer,
  bool ray_query_enabled
) {
  command_buffer.copyBuffer(
    staging_buffer,
    vertex_buffer,
    vk::BufferCopy().setSrcOffset(0).setDstOffset(0).setSize(layout.vertex_size)
  );
  command_buffer.copyBuffer(
    staging_buffer,
    index_buffer,
    vk::BufferCopy()
      .setSrcOffset(layout.index_offset)
      .setDstOffset(0)
      .setSize(layout.index_size)
  );
  if (skin_weights_buffer) {
    command_buffer.copyBuffer(
      staging_buffer,
      skin_weights_buffer,
      vk::BufferCopy()
        .setSrcOffset(layout.skin_offset)
        .setDstOffset(0)
        .setSize(layout.skin_size)
    );
  }

  vk::PipelineStageFlags2 dst_stages =
    vk::PipelineStageFlagBits2::eAllGraphics | vk::PipelineStageFlagBits2::eComputeShader;
  vk::AccessFlags2 dst_access = vk::AccessFlagBits2::eShaderRead;
  if (ray_query_enabled) {
    dst_stages |= vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR;
    dst_access |= vk::AccessFlagBits2::eAccelerationStructureReadKHR;
  }
  const auto uploaded = vk::MemoryBarrier2()
                          .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
                          .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
                          .setDstStageMask(dst_stages)
                          .setDstAccessMask(dst_access);
  command_buffer.pipelineBarrier2(vk::DependencyInfo().setMemoryBarriers(uploaded));
}

} // namespace

hierro::StatusOr<Geometry> TransferManager::upload_geometry(MeshData parsed) {
  HIERRO_RETURN_IF_ERROR(validate_mesh_data(parsed));
  const MeshBounds bounds = compute_mesh_bounds(parsed.vertices);
  HIERRO_ASSIGN_OR_RETURN(auto layout, compute_geometry_staging_layout(parsed));

  vk::BufferUsageFlags usage =
    vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress;
  if (this->gpu_->device->ray_query_enabled) {
    usage |= vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR;
  }

  HIERRO_ASSIGN_OR_RETURN(
    auto staging,
    BufferInternal::init(
      *this->gpu_,
      vk::BufferCreateInfo()
        .setSize(layout.total_size)
        .setUsage(vk::BufferUsageFlagBits::eTransferSrc)
    )
  );
  HIERRO_RETURN_IF_ERROR(staging->write(parsed.vertices.data(), layout.vertex_size));
  HIERRO_RETURN_IF_ERROR(
    staging->write(layout.index_offset, parsed.indices.data(), layout.index_size)
  );
  if (layout.skin_size > 0) {
    HIERRO_RETURN_IF_ERROR(
      staging->write(layout.skin_offset, parsed.skin_weights.data(), layout.skin_size)
    );
  }

  HIERRO_ASSIGN_OR_RETURN(
    auto vertex_buffer,
    BufferInternal::init_device_local(
      *this->gpu_,
      vk::BufferCreateInfo()
        .setSize(layout.vertex_size)
        .setUsage(usage | vk::BufferUsageFlagBits::eTransferDst)
    )
  );
  HIERRO_ASSIGN_OR_RETURN(
    auto index_buffer,
    BufferInternal::init_device_local(
      *this->gpu_,
      vk::BufferCreateInfo()
        .setSize(layout.index_size)
        .setUsage(usage | vk::BufferUsageFlagBits::eTransferDst)
    )
  );
  std::unique_ptr<BufferInternal> skin_weights_buffer;
  if (layout.skin_size > 0) {
    HIERRO_ASSIGN_OR_RETURN(
      skin_weights_buffer,
      BufferInternal::init_device_local(
        *this->gpu_,
        vk::BufferCreateInfo().setSize(layout.skin_size).setUsage(
          usage | vk::BufferUsageFlagBits::eTransferDst
        )
      )
    );
  }
  const vk::Buffer skin_buffer =
    skin_weights_buffer ? skin_weights_buffer->buffer : vk::Buffer {};

  HIERRO_RETURN_IF_ERROR(
    this->gpu_->submit_immediate([&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      record_geometry_upload(
        command_buffer,
        staging->buffer,
        layout,
        vertex_buffer->buffer,
        index_buffer->buffer,
        skin_buffer,
        this->gpu_->device->ray_query_enabled
      );
      return hierro::Ok();
    })
  );

  auto geometry = std::make_unique<Geometry::Impl>();
  geometry->vertex_buffer = std::move(vertex_buffer);
  geometry->index_buffer = std::move(index_buffer);
  geometry->skin_weights_buffer = std::move(skin_weights_buffer);
  geometry->index_count = static_cast<uint32_t>(parsed.indices.size());
  geometry->bounds = bounds;
  return GeometryInternal::create(std::move(geometry));
}

hierro::StatusOr<vk::Extent2D>
TransferManager::image_extent(const RenderGraph& graph, ImageId id) const {
  if (id == ImageId::swapchain()) {
    auto* renderer = RenderGraphInternal::get(graph).renderer_;
    if (!renderer || !renderer->is_headless()) {
      return hierro::FailedPrecondition(
        "readback: swapchain image is only readable in headless mode"
      );
    }
    const auto extent = renderer->get_extent();
    if (extent.width == 0 || extent.height == 0) {
      return hierro::Internal("readback: headless swapchain has zero extent");
    }
    return vk::Extent2D { extent.width, extent.height };
  }
  auto* entry = RenderGraphInternal::get(graph).find(id);
  if (!entry) {
    return hierro::NotFound(RenderGraphInternal::get(graph).describe(id) + ": missing image info");
  }
  if (entry->borrowed) {
    return hierro::FailedPrecondition("readback: '" + entry->name + "' is imported (no readback)");
  }
  uint32_t width = entry->info.extent.width;
  uint32_t height = entry->info.extent.height;
  if (width == 0 || height == 0) {
    return hierro::Internal(RenderGraphInternal::get(graph).describe(id) + ": zero extent");
  }
  return vk::Extent2D { width, height };
}

hierro::Status TransferManager::readback_region(
  ImageId id,
  Rect2D region,
  std::span<uint8_t> dst,
  uint32_t dst_stride,
  RenderGraph& graph
) {
  HIERRO_RETURN_IF_ERROR(this->flush_pending_uploads());
  if (region.width == 0 || region.height == 0) {
    return hierro::Ok();
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto* image,
    validate_graph_image_readable(graph, id, "readback_region")
  );
  HIERRO_ASSIGN_OR_RETURN(
    auto bytes_per_pixel,
    ReadbackTraits<uint8_t>::bytes_per_pixel(image->image_view_info.format)
  );
  HIERRO_ASSIGN_OR_RETURN(auto extent, this->image_extent(graph, id));
  HIERRO_ASSIGN_OR_RETURN(
    auto layout,
    validate_readback_region_layout(
      region,
      extent.width,
      extent.height,
      bytes_per_pixel,
      dst,
      dst_stride,
      "readback_region"
    )
  );
  const vk::DeviceSize staging_size = vk::DeviceSize(layout.row_bytes) * region.height;
  HIERRO_ASSIGN_OR_RETURN(
    auto staging,
    this->staging_buffer(staging_size, StagingPurpose::eReadback)
  );
  HIERRO_RETURN_IF_ERROR(
    this->gpu_->submit_immediate([&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      if (
        auto barrier = transition_graph_image_to_transfer_src(graph, id, image->image)
      ) {
        emit_image_barrier(command_buffer, *barrier);
      }
      const auto copy_region = make_buffer_image_copy(
        0,
        0,
        0,
        vk::Offset3D(region.x, region.y, 0),
        vk::Extent3D(region.width, region.height, 1)
      );
      command_buffer.copyImageToBuffer(
        image->image,
        vk::ImageLayout::eTransferSrcOptimal,
        staging.buffer->buffer,
        copy_region
      );
      emit_buffer_barrier(
        command_buffer,
        make_host_read_barrier(staging.buffer->buffer, 0, staging_size)
      );
      return hierro::Ok();
    })
  );
  mark_graph_image_transfer_src(graph, id);
  HIERRO_RETURN_IF_ERROR(copy_readback_rows(
    *staging.buffer,
    staging_size,
    region.height,
    layout,
    dst,
    "readback_region"
  ));
  return hierro::Ok();
}

hierro::Status TransferManager::readback_texture(
  Texture& texture,
  Rect2D region,
  std::span<uint8_t> dst,
  uint32_t dst_stride
) {
  HIERRO_RETURN_IF_ERROR(this->flush_pending_uploads());
  auto& impl = TextureInternal::get(texture);
  if (!impl.image || impl.image->image == nullptr) {
    return hierro::InvalidArgument("readback_texture: texture has no image");
  }
  const auto& info = texture.info();
  if (info.is_cubemap) {
    return hierro::InvalidArgument("readback_texture: cubemap textures are not supported");
  }
  if (info.width == 0 || info.height == 0) {
    return hierro::InvalidArgument("readback_texture: texture has no recorded shape");
  }
  if (region.width == 0 || region.height == 0) {
    return hierro::Ok();
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto layout,
    validate_readback_region_layout(
      region,
      info.width,
      info.height,
      info.texel_bytes,
      dst,
      dst_stride,
      "readback_texture"
    )
  );
  const vk::DeviceSize staging_size = vk::DeviceSize(layout.row_bytes) * region.height;
  HIERRO_ASSIGN_OR_RETURN(
    auto staging,
    this->staging_buffer(staging_size, StagingPurpose::eReadback)
  );
  const vk::Image image = impl.image->image;
  HIERRO_RETURN_IF_ERROR(
    this->gpu_->submit_immediate([&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      record_texture_readback(
        command_buffer,
        image,
        staging.buffer->buffer,
        region,
        staging_size
      );
      return hierro::Ok();
    })
  );
  HIERRO_RETURN_IF_ERROR(copy_readback_rows(
    *staging.buffer,
    staging_size,
    region.height,
    layout,
    dst,
    "readback_texture"
  ));
  return hierro::Ok();
}

template<typename T>
hierro::StatusOr<std::vector<std::vector<T>>>
TransferManager::readback_images(std::span<const ImageId> ids, RenderGraph& graph) {
  HIERRO_RETURN_IF_ERROR(this->flush_pending_uploads());
  if (ids.empty()) {
    return hierro::InvalidArgument("readback: no images selected");
  }
  vk::DeviceSize total = 0;
  HIERRO_ASSIGN_OR_RETURN(
    auto copies,
    plan_readback_images<T>(*this, ids, graph, total)
  );

  HIERRO_ASSIGN_OR_RETURN(auto staging, this->staging_buffer(total, StagingPurpose::eReadback));
  HIERRO_RETURN_IF_ERROR(
    this->gpu_->submit_immediate([&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      record_readback_images(
        command_buffer,
        graph,
        staging.buffer->buffer,
        copies,
        total
      );
      return hierro::Ok();
    })
  );
  for (const auto& copy : copies) {
    mark_graph_image_transfer_src(graph, copy.id);
  }
  // No-op on coherent memory.
  HIERRO_RETURN_IF_ERROR(staging.buffer->invalidate());

  auto mapped = staging.buffer->mapped();
  std::vector<std::vector<T>> planes;
  planes.reserve(copies.size());
  for (const auto& copy : copies) {
    planes.push_back(
      ReadbackTraits<T>::decode(
        mapped.data() + copy.offset,
        size_t(copy.width) * copy.height,
        copy.bytes_per_pixel,
        copy.image->image_view_info.format
      )
    );
  }
  return planes;
}

template hierro::StatusOr<std::vector<std::vector<uint8_t>>>
TransferManager::readback_images<uint8_t>(std::span<const ImageId> ids, RenderGraph& graph);

template hierro::StatusOr<std::vector<std::vector<float>>>
TransferManager::readback_images<float>(std::span<const ImageId> ids, RenderGraph& graph);

} // namespace hierro

#include "hierro/render/vulkan/transfer_manager.hpp"

#include "hierro/render/vulkan/gpu_context.hpp"
#include "hierro/render/vulkan/vulkan_internal.hpp"
#include "hierro/render/vulkan/render_graph_internal.hpp"
#include "hierro/render/vertex.hpp"
#include "hierro/core/status.hpp"
#include "hierro/render/vulkan/texture_data.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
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
            + " (need 8-bit RGBA/BGRA or 10-bit packed)"
          );
      }
    }

    static std::vector<uint8_t>
    decode(const uint8_t* bytes, size_t count, uint32_t bytes_per_pixel) {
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
        case vk::Format::eR32G32B32A32Sfloat:
          return 16;
        case vk::Format::eR16G16B16A16Sfloat:
          return 8;
        default:
          return hierro::Unsupported(
            "readback<float>: unsupported image format " + std::to_string((int)format)
            + " (need RGBA32F or RGBA16F)"
          );
      }
    }

    static std::vector<float> decode(const uint8_t* bytes, size_t count, uint32_t bytes_per_pixel) {
      std::vector<float> out(count * 4, 0.f);
      if (bytes_per_pixel == 16) {
        std::memcpy(out.data(), bytes, count * 16);
      } else {
        auto* halfs = reinterpret_cast<const uint16_t*>(bytes);
        for (size_t i = 0; i < out.size(); i++) {
          out[i] = half_to_float(halfs[i]);
        }
      }
      return out;
    }
  };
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
      auto initialize =
        vk::ImageMemoryBarrier2()
          .setImage(image)
          .setOldLayout(vk::ImageLayout::eUndefined)
          .setNewLayout(vk::ImageLayout::eTransferDstOptimal)
          .setSrcAccessMask({})
          .setDstAccessMask(vk::AccessFlagBits2::eTransferWrite)
          .setSrcStageMask(vk::PipelineStageFlagBits2::eTopOfPipe)
          .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
          .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, mip_levels, 0, 1 });
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(initialize));

      auto region = vk::BufferImageCopy()
                      .setBufferOffset(0)
                      .setBufferRowLength(0)
                      .setBufferImageHeight(0)
                      .setImageSubresource(
                        vk::ImageSubresourceLayers()
                          .setAspectMask(vk::ImageAspectFlagBits::eColor)
                          .setMipLevel(0)
                          .setBaseArrayLayer(0)
                          .setLayerCount(1)
                      )
                      .setImageOffset({ 0, 0, 0 })
                      .setImageExtent({ width, height, 1 });
      command_buffer
        .copyBufferToImage(staging_buffer, image, vk::ImageLayout::eTransferDstOptimal, region);

      auto transition = [&](
                          uint32_t level,
                          vk::ImageLayout old_layout,
                          vk::ImageLayout new_layout,
                          vk::AccessFlags2 src_access,
                          vk::AccessFlags2 dst_access
                        ) {
        const auto barrier =
          vk::ImageMemoryBarrier2()
            .setImage(image)
            .setOldLayout(old_layout)
            .setNewLayout(new_layout)
            .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
            .setDstStageMask(
              new_layout == vk::ImageLayout::eShaderReadOnlyOptimal
                ? vk::PipelineStageFlagBits2::eAllCommands
                : vk::PipelineStageFlagBits2::eTransfer
            )
            .setSrcAccessMask(src_access)
            .setDstAccessMask(dst_access)
            .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, level, 1, 0, 1 });
        command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(barrier));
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

  uint32_t max_mips = 1;
  for (uint32_t size = face_size; size > 1; size >>= 1) {
    ++max_mips;
  }
  if (mip_levels > max_mips) {
    return hierro::InvalidArgument("upload_cubemap_image: too many mip levels for face size");
  }
  const size_t expected_slots = size_t(mip_levels) * 6u;
  if (mip_face_data.size() > expected_slots) {
    return hierro::InvalidArgument(
      "upload_cubemap_image: mip_face_data has more than mip_levels * 6 entries"
    );
  }

  const auto mip_extent = [face_size](uint32_t level) {
    return std::max(1u, face_size >> level);
  };
  const auto face_data = [&](uint32_t level, uint32_t face) -> std::span<const uint8_t> {
    const size_t index = size_t(level) * 6u + face;
    return index < mip_face_data.size() ? mip_face_data[index] : std::span<const uint8_t> {};
  };

  struct Copy {
    vk::DeviceSize offset = 0;
    uint32_t level = 0;
    uint32_t face = 0;
    uint32_t extent = 0;
    std::span<const uint8_t> data;
  };

  std::vector<Copy> copies;
  copies.reserve(mip_face_data.size());
  vk::DeviceSize total_size = 0;
  const auto max_size = std::numeric_limits<vk::DeviceSize>::max();
  for (uint32_t level = 0; level < mip_levels; ++level) {
    const uint32_t extent = mip_extent(level);
    HIERRO_ASSIGN_OR_RETURN(
      auto expected_size,
      texture_data::data_size(extent, extent, *texel_bytes)
    );
    for (uint32_t face = 0; face < 6u; ++face) {
      const auto data = face_data(level, face);
      if (data.empty()) {
        continue;
      }
      if (data.size() != expected_size) {
        return hierro::InvalidArgument(
          "upload_cubemap_image: face data size does not match its mip dimensions"
        );
      }
      if (total_size > max_size - 3u) {
        return hierro::ResourceExhausted("upload_cubemap_image: staging size overflow");
      }
      const vk::DeviceSize aligned = (total_size + 3u) & ~vk::DeviceSize(3u);
      if (data.size() > max_size - aligned) {
        return hierro::ResourceExhausted("upload_cubemap_image: staging size overflow");
      }
      copies.push_back(Copy { aligned, level, face, extent, data });
      total_size = aligned + vk::DeviceSize(data.size());
    }
  }

  StagingBuffer staging;
  if (total_size > 0) {
    HIERRO_ASSIGN_OR_RETURN(staging, this->staging_buffer(total_size, StagingPurpose::eUpload));
    for (const auto& copy : copies) {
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
      const auto full_range =
        vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, mip_levels, 0, 6);
      const auto initialize = vk::ImageMemoryBarrier2()
                                .setImage(image)
                                .setOldLayout(vk::ImageLayout::eUndefined)
                                .setNewLayout(vk::ImageLayout::eGeneral)
                                .setSrcStageMask(vk::PipelineStageFlagBits2::eTopOfPipe)
                                .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
                                .setSrcAccessMask({})
                                .setDstAccessMask(vk::AccessFlagBits2::eTransferWrite)
                                .setSubresourceRange(full_range);
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(initialize));

      const vk::ClearColorValue clear {};
      const std::array<vk::ImageSubresourceRange, 1> full_ranges { full_range };
      command_buffer.clearColorImage(
        image,
        vk::ImageLayout::eGeneral,
        clear,
        full_ranges
      );

      std::vector<vk::BufferImageCopy> regions;
      regions.reserve(copies.size());
      for (const auto& copy : copies) {
        regions.push_back(
          vk::BufferImageCopy()
            .setBufferOffset(copy.offset)
            .setBufferRowLength(0)
            .setBufferImageHeight(0)
            .setImageSubresource(
              vk::ImageSubresourceLayers()
                .setAspectMask(vk::ImageAspectFlagBits::eColor)
                .setMipLevel(copy.level)
                .setBaseArrayLayer(copy.face)
                .setLayerCount(1)
            )
            .setImageOffset({ 0, 0, 0 })
            .setImageExtent({ copy.extent, copy.extent, 1 })
        );
      }
      if (!regions.empty()) {
        command_buffer.copyBufferToImage(
          staging.buffer->buffer,
          image,
          vk::ImageLayout::eGeneral,
          regions
        );
      }

      const auto generation_barrier = [&]() {
        const auto barrier = vk::ImageMemoryBarrier2()
                               .setImage(image)
                               .setOldLayout(vk::ImageLayout::eGeneral)
                               .setNewLayout(vk::ImageLayout::eGeneral)
                               .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
                               .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
                               .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
                               .setDstAccessMask(
                                 vk::AccessFlagBits2::eTransferRead
                                 | vk::AccessFlagBits2::eTransferWrite
                               )
                               .setSubresourceRange(full_range);
        command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(barrier));
      };

      if (!copies.empty()) {
        for (uint32_t level = 1; level < mip_levels; ++level) {
          bool has_missing_face = false;
          for (uint32_t face = 0; face < 6u; ++face) {
            if (face_data(level, face).empty()) {
              has_missing_face = true;
              break;
            }
          }
          if (!has_missing_face) {
            continue;
          }
          generation_barrier();
          const uint32_t previous_extent = mip_extent(level - 1);
          const uint32_t current_extent = mip_extent(level);
          for (uint32_t face = 0; face < 6u; ++face) {
            if (!face_data(level, face).empty()) {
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

      const auto release = vk::ImageMemoryBarrier2()
                             .setImage(image)
                             .setOldLayout(vk::ImageLayout::eGeneral)
                             .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
                             .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
                             .setDstStageMask(vk::PipelineStageFlagBits2::eAllCommands)
                             .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
                             .setDstAccessMask(vk::AccessFlagBits2::eShaderRead)
                             .setSubresourceRange(full_range);
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(release));
      return hierro::Ok();
    }
  );
}

hierro::Status TransferManager::update_texture(Texture& texture, vk::Buffer staging_buffer) {
  auto& impl = TextureInternal::get(texture);
  if (!impl.image || impl.image->image == nullptr) {
    return hierro::InvalidArgument("update_texture: texture has no image");
  }
  if (impl.image->image_view_info.subresourceRange.levelCount != 1) {
    return hierro::InvalidArgument("update_texture: only single-mip textures can be updated");
  }
  const auto& info = texture.info();
  if (info.width == 0 || info.height == 0) {
    return hierro::InvalidArgument("update_texture: texture has no recorded shape");
  }
  return this->gpu_->submit_immediate(
    [&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      const auto range = vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1);
      const auto acquire = vk::ImageMemoryBarrier2()
                             .setImage(impl.image->image)
                             .setOldLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
                             .setNewLayout(vk::ImageLayout::eTransferDstOptimal)
                             .setSrcStageMask(vk::PipelineStageFlagBits2::eAllCommands)
                             .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
                             .setSrcAccessMask(vk::AccessFlagBits2::eShaderRead)
                             .setDstAccessMask(vk::AccessFlagBits2::eTransferWrite)
                             .setSubresourceRange(range);
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(acquire));
      const auto region = vk::BufferImageCopy()
                            .setBufferOffset(0)
                            .setBufferRowLength(0)
                            .setBufferImageHeight(0)
                            .setImageSubresource(
                              vk::ImageSubresourceLayers()
                                .setAspectMask(vk::ImageAspectFlagBits::eColor)
                                .setMipLevel(0)
                                .setBaseArrayLayer(0)
                                .setLayerCount(1)
                            )
                            .setImageOffset({ 0, 0, 0 })
                            .setImageExtent({ info.width, info.height, 1 });
      command_buffer.copyBufferToImage(
        staging_buffer,
        impl.image->image,
        vk::ImageLayout::eTransferDstOptimal,
        region
      );
      const auto release = vk::ImageMemoryBarrier2()
                             .setImage(impl.image->image)
                             .setOldLayout(vk::ImageLayout::eTransferDstOptimal)
                             .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
                             .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
                             .setDstStageMask(vk::PipelineStageFlagBits2::eAllCommands)
                             .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
                             .setDstAccessMask(vk::AccessFlagBits2::eShaderRead)
                             .setSubresourceRange(range);
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(release));
      return hierro::Ok();
    }
  );
}

hierro::Status TransferManager::update_texture_regions(
  Texture& texture,
  std::span<const TextureRegionUpload> regions
) {
  auto& impl = TextureInternal::get(texture);
  if (!impl.image || impl.image->image == nullptr) {
    return hierro::InvalidArgument("update_texture_regions: texture has no image");
  }
  const auto& info = texture.info();
  if (info.width == 0 || info.height == 0 || info.texel_bytes == 0) {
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
    if (total > std::numeric_limits<vk::DeviceSize>::max() - (kAlignment - 1)) {
      return hierro::ResourceExhausted("update_texture_regions: staging size overflow");
    }
    total = (total + kAlignment - 1) / kAlignment * kAlignment;
    if (packed_size > std::numeric_limits<vk::DeviceSize>::max() - total) {
      return hierro::ResourceExhausted("update_texture_regions: staging size overflow");
    }
    packed.push_back(PackedRegion { &region, total });
    total += packed_size;
  }
  if (packed.empty()) {
    return hierro::Ok();
  }

  HIERRO_ASSIGN_OR_RETURN(auto staging, this->staging_buffer(total, StagingPurpose::eUpload));
  for (const auto& entry : packed) {
    const auto& region = *entry.region;
    const uint64_t row_bytes = uint64_t(region.width) * info.texel_bytes;
    const uint64_t stride = texture_data::region_row_stride(region, info.texel_bytes);
    if (stride == row_bytes) {
      // Tightly packed: the rows are contiguous in the source span.
      HIERRO_RETURN_IF_ERROR(staging.buffer->write(
        static_cast<size_t>(entry.offset),
        region.pixels.data(),
        size_t(region.height) * size_t(row_bytes)
      ));
      continue;
    }
    for (uint32_t row = 0; row < region.height; ++row) {
      HIERRO_RETURN_IF_ERROR(staging.buffer->write(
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
    copies.push_back(
      vk::BufferImageCopy()
        .setBufferOffset(entry.offset)
        .setBufferRowLength(0)
        .setBufferImageHeight(0)
        .setImageSubresource(
          vk::ImageSubresourceLayers()
            .setAspectMask(vk::ImageAspectFlagBits::eColor)
            .setMipLevel(0)
            .setBaseArrayLayer(0)
            .setLayerCount(1)
        )
        .setImageOffset({
          static_cast<int32_t>(region.x),
          static_cast<int32_t>(region.y),
          0,
        })
        .setImageExtent({ region.width, region.height, 1 })
    );
  }

  return this->gpu_->submit_immediate(
    [&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      const auto range = vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1);
      const auto acquire = vk::ImageMemoryBarrier2()
                             .setImage(impl.image->image)
                             .setOldLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
                             .setNewLayout(vk::ImageLayout::eTransferDstOptimal)
                             .setSrcStageMask(vk::PipelineStageFlagBits2::eAllCommands)
                             .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
                             .setSrcAccessMask(vk::AccessFlagBits2::eShaderRead)
                             .setDstAccessMask(vk::AccessFlagBits2::eTransferWrite)
                             .setSubresourceRange(range);
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(acquire));
      command_buffer.copyBufferToImage(
        staging.buffer->buffer,
        impl.image->image,
        vk::ImageLayout::eTransferDstOptimal,
        copies
      );
      const auto release = vk::ImageMemoryBarrier2()
                             .setImage(impl.image->image)
                             .setOldLayout(vk::ImageLayout::eTransferDstOptimal)
                             .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
                             .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
                             .setDstStageMask(vk::PipelineStageFlagBits2::eAllCommands)
                             .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
                             .setDstAccessMask(vk::AccessFlagBits2::eShaderRead)
                             .setSubresourceRange(range);
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(release));
      return hierro::Ok();
    }
  );
}

hierro::Status
TransferManager::upload_textures(std::span<const TextureUpload> uploads, RenderGraph& graph) {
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
    if (total > std::numeric_limits<vk::DeviceSize>::max() - (kAlignment - 1)) {
      return hierro::ResourceExhausted("upload_textures: staging offset overflow");
    }
    total = (total + kAlignment - 1) / kAlignment * kAlignment;
    if (size > std::numeric_limits<vk::DeviceSize>::max() - total) {
      return hierro::ResourceExhausted("upload_textures: staging size overflow");
    }
    copies.push_back(Copy { upload.texture, total, size });
    total += size;
  }

  HIERRO_ASSIGN_OR_RETURN(auto staging, this->staging_buffer(total, StagingPurpose::eUpload));
  for (size_t i = 0; i < copies.size(); i++) {
    HIERRO_RETURN_IF_ERROR(staging.buffer->write(copies[i].offset, uploads[i].data, copies[i].size));
  }

  std::vector<vk::ImageMemoryBarrier2> acquire;
  acquire.reserve(copies.size());
  for (auto& copy : copies) {
    acquire.push_back(
      vk::ImageMemoryBarrier2()
        .setImage(TextureInternal::get(*copy.texture).image->image)
        .setOldLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
        .setNewLayout(vk::ImageLayout::eTransferDstOptimal)
        .setSrcStageMask(vk::PipelineStageFlagBits2::eAllCommands)
        .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
        .setSrcAccessMask(vk::AccessFlagBits2::eShaderRead)
        .setDstAccessMask(vk::AccessFlagBits2::eTransferWrite)
        .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 })
    );
  }

  HIERRO_RETURN_IF_ERROR(
    this->gpu_->submit_immediate([&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(acquire));
      for (auto& copy : copies) {
        const TextureInfo& info = copy.texture->info();
        auto region = vk::BufferImageCopy()
                        .setBufferOffset(copy.offset)
                        .setBufferRowLength(0)
                        .setBufferImageHeight(0)
                        .setImageSubresource(
                          vk::ImageSubresourceLayers()
                            .setAspectMask(vk::ImageAspectFlagBits::eColor)
                            .setMipLevel(0)
                            .setBaseArrayLayer(0)
                            .setLayerCount(1)
                        )
                        .setImageOffset({ 0, 0, 0 })
                        .setImageExtent({ info.width, info.height, 1 });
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
        release.push_back(
          vk::ImageMemoryBarrier2()
            .setImage(TextureInternal::get(*copy.texture).image->image)
            .setOldLayout(vk::ImageLayout::eTransferDstOptimal)
            .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
            .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
            .setDstStageMask(vk::PipelineStageFlagBits2::eAllCommands)
            .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
            .setDstAccessMask(vk::AccessFlagBits2::eShaderRead)
            .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 })
        );
      }
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(release));
      return hierro::Ok();
    })
  );

  for (auto& [id, entry] : RenderGraphInternal::get(graph).registered_) {
    if (entry.texture && uploaded_textures.contains(entry.texture)) {
      RenderGraphInternal::get(graph).current_image_states_[id] = {
        vk::PipelineStageFlagBits2::eAllCommands,
        vk::AccessFlagBits2::eShaderRead,
        vk::ImageLayout::eShaderReadOnlyOptimal,
      };
    }
  }
  return hierro::Ok();
}

hierro::StatusOr<Geometry> TransferManager::upload_geometry(MeshData parsed) {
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

  MeshBounds bounds;
  bounds.aabb_min = parsed.vertices.front().pos;
  bounds.aabb_max = parsed.vertices.front().pos;
  for (const auto& vertex : parsed.vertices) {
    bounds.aabb_min = glm::min(bounds.aabb_min, vertex.pos);
    bounds.aabb_max = glm::max(bounds.aabb_max, vertex.pos);
  }
  bounds.sphere_center = (bounds.aabb_min + bounds.aabb_max) * 0.5f;
  float radius_sq = 0.f;
  for (const auto& vertex : parsed.vertices) {
    const glm::vec3 offset = vertex.pos - bounds.sphere_center;
    radius_sq = std::max(radius_sq, glm::dot(offset, offset));
  }
  bounds.sphere_radius = std::sqrt(radius_sq);
  bounds.valid = true;

  const vk::DeviceSize vertex_size = vk::DeviceSize(sizeof(Vertex)) * parsed.vertices.size();
  const vk::DeviceSize index_size = vk::DeviceSize(sizeof(uint32_t)) * parsed.indices.size();
  const vk::DeviceSize skin_size = vk::DeviceSize(sizeof(SkinVertex)) * parsed.skin_weights.size();
  if (vertex_size > std::numeric_limits<vk::DeviceSize>::max() - 15) {
    return hierro::ResourceExhausted("create_geometry: aligned vertex size overflows VkDeviceSize");
  }
  const vk::DeviceSize index_offset = (vertex_size + 3) & ~vk::DeviceSize(3);
  if (index_offset > std::numeric_limits<vk::DeviceSize>::max() - index_size - 15) {
    return hierro::ResourceExhausted("create_geometry: staging buffer size overflows VkDeviceSize");
  }
  const vk::DeviceSize skin_offset = (index_offset + index_size + 15) & ~vk::DeviceSize(15);
  if (skin_offset > std::numeric_limits<vk::DeviceSize>::max() - skin_size) {
    return hierro::ResourceExhausted("create_geometry: staging buffer size overflows VkDeviceSize");
  }
  const vk::DeviceSize staging_size = skin_offset + skin_size;

  vk::BufferUsageFlags usage =
    vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress;
  if (this->gpu_->device->ray_query_enabled) {
    usage |= vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR;
  }

  HIERRO_ASSIGN_OR_RETURN(
    auto staging,
    BufferInternal::init(
      *this->gpu_,
      vk::BufferCreateInfo().setSize(staging_size).setUsage(vk::BufferUsageFlagBits::eTransferSrc)
    )
  );
  HIERRO_RETURN_IF_ERROR(staging->write(parsed.vertices.data(), vertex_size));
  HIERRO_RETURN_IF_ERROR(staging->write(index_offset, parsed.indices.data(), index_size));
  if (skin_size > 0) {
    HIERRO_RETURN_IF_ERROR(staging->write(skin_offset, parsed.skin_weights.data(), skin_size));
  }

  HIERRO_ASSIGN_OR_RETURN(
    auto vertex_buffer,
    BufferInternal::init_device_local(
      *this->gpu_,
      vk::BufferCreateInfo()
        .setSize(vertex_size)
        .setUsage(usage | vk::BufferUsageFlagBits::eTransferDst)
    )
  );
  HIERRO_ASSIGN_OR_RETURN(
    auto index_buffer,
    BufferInternal::init_device_local(
      *this->gpu_,
      vk::BufferCreateInfo()
        .setSize(index_size)
        .setUsage(usage | vk::BufferUsageFlagBits::eTransferDst)
    )
  );
  std::unique_ptr<BufferInternal> skin_weights_buffer;
  if (skin_size > 0) {
    HIERRO_ASSIGN_OR_RETURN(
      skin_weights_buffer,
      BufferInternal::init_device_local(
        *this->gpu_,
        vk::BufferCreateInfo().setSize(skin_size).setUsage(
          usage | vk::BufferUsageFlagBits::eTransferDst
        )
      )
    );
  }

  HIERRO_RETURN_IF_ERROR(
    this->gpu_->submit_immediate([&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      command_buffer.copyBuffer(
        staging->buffer,
        vertex_buffer->buffer,
        vk::BufferCopy().setSrcOffset(0).setDstOffset(0).setSize(vertex_size)
      );
      command_buffer.copyBuffer(
        staging->buffer,
        index_buffer->buffer,
        vk::BufferCopy().setSrcOffset(index_offset).setDstOffset(0).setSize(index_size)
      );
      if (skin_weights_buffer) {
        command_buffer.copyBuffer(
          staging->buffer,
          skin_weights_buffer->buffer,
          vk::BufferCopy().setSrcOffset(skin_offset).setDstOffset(0).setSize(skin_size)
        );
      }

      vk::PipelineStageFlags2 dst_stages =
        vk::PipelineStageFlagBits2::eAllGraphics | vk::PipelineStageFlagBits2::eComputeShader;
      vk::AccessFlags2 dst_access = vk::AccessFlagBits2::eShaderRead;
      if (this->gpu_->device->ray_query_enabled) {
        dst_stages |= vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR;
        dst_access |= vk::AccessFlagBits2::eAccelerationStructureReadKHR;
      }
      const auto uploaded = vk::MemoryBarrier2()
                              .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
                              .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
                              .setDstStageMask(dst_stages)
                              .setDstAccessMask(dst_access);
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setMemoryBarriers(uploaded));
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
  if (region.width == 0 || region.height == 0) {
    return hierro::Ok();
  }
  if (region.x < 0 || region.y < 0) {
    return hierro::InvalidArgument("readback_region: region origin must be non-negative");
  }
  auto* image = RenderGraphInternal::get(graph).image_of(id);
  if (!image) {
    return hierro::NotFound(
      "readback_region: " + RenderGraphInternal::get(graph).describe(id)
      + " not allocated yet (call render_frame() first?)"
    );
  }
  if (!RenderGraphInternal::get(graph).is_initialized(id)) {
    return hierro::FailedPrecondition(
      "readback_region: " + RenderGraphInternal::get(graph).describe(id)
      + " has never been written"
    );
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto bytes_per_pixel,
    ReadbackTraits<uint8_t>::bytes_per_pixel(image->image_view_info.format)
  );
  HIERRO_ASSIGN_OR_RETURN(auto extent, this->image_extent(graph, id));
  if (
    uint64_t(region.x) + region.width > extent.width
    || uint64_t(region.y) + region.height > extent.height
  ) {
    return hierro::InvalidArgument("readback_region: region is outside the image");
  }
  const uint64_t row_bytes = uint64_t(region.width) * bytes_per_pixel;
  const uint64_t effective_stride = dst_stride == 0 ? row_bytes : uint64_t(dst_stride);
  if (effective_stride < row_bytes) {
    return hierro::InvalidArgument(
      "readback_region: dst_stride is smaller than one row of texels"
    );
  }
  const uint64_t required = uint64_t(region.height - 1) * effective_stride + row_bytes;
  if (uint64_t(dst.size()) < required) {
    return hierro::InvalidArgument("readback_region: destination buffer is too small");
  }
  const vk::DeviceSize staging_size = vk::DeviceSize(row_bytes) * region.height;

  HIERRO_ASSIGN_OR_RETURN(auto staging, this->staging_buffer(staging_size, StagingPurpose::eReadback));
  HIERRO_RETURN_IF_ERROR(
    this->gpu_->submit_immediate([&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      const RenderGraph::Impl::ImageTracingState transfer_read {
        vk::PipelineStageFlagBits2::eTransfer,
        vk::AccessFlagBits2::eTransferRead,
        vk::ImageLayout::eTransferSrcOptimal,
      };
      auto state_it = RenderGraphInternal::get(graph).current_image_states_.find(id);
      RenderGraph::Impl::ImageTracingState current =
        state_it == RenderGraphInternal::get(graph).current_image_states_.end()
          ? RenderGraph::Impl::ImageTracingState {}
          : state_it->second;
      if (
        auto barrier = RenderGraph::Impl::transition_barrier(
          current,
          transfer_read,
          image->image,
          vk::ImageSubresourceRange { vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 },
          vk::PipelineStageFlagBits2::eTopOfPipe
        )
      ) {
        command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(*barrier));
      }
      const auto copy_region = vk::BufferImageCopy()
                                 .setBufferOffset(0)
                                 .setBufferRowLength(0)
                                 .setBufferImageHeight(0)
                                 .setImageSubresource(
                                   vk::ImageSubresourceLayers()
                                     .setAspectMask(vk::ImageAspectFlagBits::eColor)
                                     .setMipLevel(0)
                                     .setBaseArrayLayer(0)
                                     .setLayerCount(1)
                                 )
                                 .setImageOffset({ region.x, region.y, 0 })
                                 .setImageExtent({ region.width, region.height, 1 });
      command_buffer.copyImageToBuffer(
        image->image,
        vk::ImageLayout::eTransferSrcOptimal,
        staging.buffer->buffer,
        copy_region
      );
      const auto host_read = vk::BufferMemoryBarrier2()
                               .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
                               .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
                               .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
                               .setDstAccessMask(vk::AccessFlagBits2::eHostRead)
                               .setBuffer(staging.buffer->buffer)
                               .setOffset(0)
                               .setSize(staging_size);
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setBufferMemoryBarriers(host_read));
      return hierro::Ok();
    })
  );
  RenderGraphInternal::get(graph).current_image_states_[id] = {
    vk::PipelineStageFlagBits2::eTransfer,
    vk::AccessFlagBits2::eTransferRead,
    vk::ImageLayout::eTransferSrcOptimal,
  };
  // No-op on coherent memory.
  HIERRO_RETURN_IF_ERROR(staging.buffer->invalidate());

  const auto mapped = staging.buffer->mapped();
  if (mapped.size() < staging_size) {
    return hierro::Internal("readback_region: staging buffer is smaller than the copy");
  }
  for (uint32_t row = 0; row < region.height; ++row) {
    std::memcpy(
      dst.data() + size_t(row) * size_t(effective_stride),
      mapped.data() + size_t(row) * size_t(row_bytes),
      size_t(row_bytes)
    );
  }
  return hierro::Ok();
}

template<typename T>
hierro::StatusOr<std::vector<std::vector<T>>>
TransferManager::readback_images(std::span<const ImageId> ids, RenderGraph& graph) {
  if (ids.empty()) {
    return hierro::InvalidArgument("readback: no images selected");
  }
  // Conservatively align image-to-buffer copy offsets to 256B.
  constexpr vk::DeviceSize kAlignment = 256;

  struct Copy {
    ImageId id;
    Image* image = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bytes_per_pixel = 0;
    vk::DeviceSize offset = 0;
  };

  std::vector<Copy> copies;
  copies.reserve(ids.size());
  vk::DeviceSize total = 0;
  for (auto id : ids) {
    auto* image = RenderGraphInternal::get(graph).image_of(id);
    if (!image) {
      return hierro::NotFound(
        "readback: " + RenderGraphInternal::get(graph).describe(id)
        + " not allocated yet (call render_frame() first?)"
      );
    }
    if (!RenderGraphInternal::get(graph).is_initialized(id)) {
      return hierro::FailedPrecondition(
        "readback: " + RenderGraphInternal::get(graph).describe(id) + " has never been written"
      );
    }
    HIERRO_ASSIGN_OR_RETURN(
      auto bytes_per_pixel,
      ReadbackTraits<T>::bytes_per_pixel(image->image_view_info.format)
    );
    HIERRO_ASSIGN_OR_RETURN(auto extent, this->image_extent(graph, id));
    const auto max_size = std::numeric_limits<vk::DeviceSize>::max();
    if (vk::DeviceSize(extent.width) > max_size / extent.height) {
      return hierro::ResourceExhausted("readback: image pixel count overflows VkDeviceSize");
    }
    const vk::DeviceSize pixels = vk::DeviceSize(extent.width) * extent.height;
    if (pixels > max_size / bytes_per_pixel || total > max_size - (kAlignment - 1)) {
      return hierro::ResourceExhausted("readback: staging size overflows VkDeviceSize");
    }
    total = (total + kAlignment - 1) / kAlignment * kAlignment;
    const vk::DeviceSize copy_size = pixels * bytes_per_pixel;
    if (copy_size > max_size - total) {
      return hierro::ResourceExhausted("readback: staging size overflows VkDeviceSize");
    }
    copies.push_back(Copy { id, image, extent.width, extent.height, bytes_per_pixel, total });
    total += copy_size;
  }

  HIERRO_ASSIGN_OR_RETURN(auto staging, this->staging_buffer(total, StagingPurpose::eReadback));
  HIERRO_RETURN_IF_ERROR(
    this->gpu_->submit_immediate([&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      std::vector<vk::ImageMemoryBarrier2> barriers;
      barriers.reserve(copies.size());
      std::unordered_set<ImageId> barrier_ids;
      const RenderGraph::Impl::ImageTracingState transfer_read {
        vk::PipelineStageFlagBits2::eTransfer,
        vk::AccessFlagBits2::eTransferRead,
        vk::ImageLayout::eTransferSrcOptimal,
      };
      for (auto& copy : copies) {
        if (!barrier_ids.insert(copy.id).second) {
          continue; // Multiple output planes can read the same image; barrier it once.
        }
        auto state_it = RenderGraphInternal::get(graph).current_image_states_.find(copy.id);
        RenderGraph::Impl::ImageTracingState current =
          state_it == RenderGraphInternal::get(graph).current_image_states_.end()
          ? RenderGraph::Impl::ImageTracingState {}
          : state_it->second;
        if (
          auto barrier = RenderGraph::Impl::transition_barrier(
            current,
            transfer_read,
            copy.image->image,
            vk::ImageSubresourceRange { vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 },
            vk::PipelineStageFlagBits2::eTopOfPipe
          )
        ) {
          barriers.push_back(*barrier);
        }
      }
      if (!barriers.empty()) {
        command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(barriers));
      }
      for (auto& copy : copies) {
        auto region = vk::BufferImageCopy()
                        .setBufferOffset(copy.offset)
                        .setBufferRowLength(0)
                        .setBufferImageHeight(0)
                        .setImageSubresource(
                          vk::ImageSubresourceLayers()
                            .setAspectMask(vk::ImageAspectFlagBits::eColor)
                            .setMipLevel(0)
                            .setBaseArrayLayer(0)
                            .setLayerCount(1)
                        )
                        .setImageOffset({ 0, 0, 0 })
                        .setImageExtent({ copy.width, copy.height, 1 });
        command_buffer.copyImageToBuffer(
          copy.image->image,
          vk::ImageLayout::eTransferSrcOptimal,
          staging.buffer->buffer,
          region
        );
      }
      const auto host_read = vk::BufferMemoryBarrier2()
                               .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
                               .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
                               .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
                               .setDstAccessMask(vk::AccessFlagBits2::eHostRead)
                               .setBuffer(staging.buffer->buffer)
                               .setOffset(0)
                               .setSize(total);
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setBufferMemoryBarriers(host_read));
      return hierro::Ok();
    })
  );
  for (auto& copy : copies) {
    RenderGraphInternal::get(graph).current_image_states_[copy.id] = {
      vk::PipelineStageFlagBits2::eTransfer,
      vk::AccessFlagBits2::eTransferRead,
      vk::ImageLayout::eTransferSrcOptimal,
    };
  }
  // No-op on coherent memory.
  HIERRO_RETURN_IF_ERROR(staging.buffer->invalidate());

  auto mapped = staging.buffer->mapped();
  std::vector<std::vector<T>> planes;
  planes.reserve(copies.size());
  for (auto& copy : copies) {
    planes.push_back(
      ReadbackTraits<T>::decode(
        mapped.data() + copy.offset,
        size_t(copy.width) * copy.height,
        copy.bytes_per_pixel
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

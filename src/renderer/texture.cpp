#include "hierro/renderer/texture.hpp"

#include "hierro/renderer/format.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include <algorithm>
#include <cmath>
#include <memory>
#include <limits>
#include <optional>
#include <unordered_set>
#include <stb_image.h>

namespace hierro {
namespace {
  hierro::StatusOr<vk::DeviceSize>
  texture_data_size(uint32_t width, uint32_t height, uint32_t bytes_per_texel) {
    if (width == 0 || height == 0 || bytes_per_texel == 0) {
      return hierro::InvalidArgument("texture dimensions and texel size must be non-zero");
    }
    const auto max_size = std::numeric_limits<vk::DeviceSize>::max();
    if (vk::DeviceSize(width) > max_size / height) {
      return hierro::ResourceExhausted("texture byte size overflows VkDeviceSize");
    }
    const vk::DeviceSize pixels = vk::DeviceSize(width) * height;
    if (pixels > max_size / bytes_per_texel) {
      return hierro::ResourceExhausted("texture byte size overflows VkDeviceSize");
    }
    return pixels * bytes_per_texel;
  }
} // namespace

hierro::StatusOr<std::unique_ptr<Texture>>
Texture::load(Renderer& renderer_, const std::filesystem::path& path) {
  auto texture = std::make_unique<Texture>(renderer_);

  std::string path_str = path.string();
  int tex_width, tex_height, tex_channels;
  auto* raw_pixels =
    stbi_load(path_str.c_str(), &tex_width, &tex_height, &tex_channels, STBI_rgb_alpha);
  if (!raw_pixels) {
    return hierro::IoError(
      "failed to load texture image! (" + path_str
      + "): " + std::string(stbi_failure_reason() ? stbi_failure_reason() : "unknown")
    );
  }
  std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(raw_pixels, &stbi_image_free);
  if (tex_width <= 0 || tex_height <= 0) {
    return hierro::IoError("invalid texture dimensions: " + path_str);
  }
  const uint32_t width = static_cast<uint32_t>(tex_width);
  const uint32_t height = static_cast<uint32_t>(tex_height);
  const uint32_t mip_levels =
    static_cast<uint32_t>(std::floor(std::log2(std::max(width, height)))) + 1;
  const TextureDesc desc { width, height, Format::eR8G8B8A8Srgb, pixels.get() };
  RETURN_IF_ERROR(texture->initialize_image(desc, mip_levels));

  auto properties = texture->renderer_->device->physical_device.getProperties();
  texture->sampler_info = vk::SamplerCreateInfo()
                            .setMagFilter(vk::Filter::eLinear)
                            .setMinFilter(vk::Filter::eLinear)
                            .setMipmapMode(vk::SamplerMipmapMode::eLinear)
                            .setAddressModeU(vk::SamplerAddressMode::eRepeat)
                            .setAddressModeV(vk::SamplerAddressMode::eRepeat)
                            .setAddressModeW(vk::SamplerAddressMode::eRepeat)
                            .setMipLodBias(0.0f)
                            .setAnisotropyEnable(vk::True)
                            .setMaxAnisotropy(properties.limits.maxSamplerAnisotropy)
                            .setCompareEnable(vk::False)
                            .setCompareOp(vk::CompareOp::eAlways)
                            .setMinLod(0.0f)
                            .setMaxLod(vk::LodClampNone);
  return texture;
}

namespace {
  std::optional<uint32_t> texel_size(vk::Format format) {
    switch (format) {
      case vk::Format::eR32G32B32A32Sfloat:
        return 16;
      case vk::Format::eR32G32Sfloat:
        return 8;
      case vk::Format::eR32Sfloat:
        return 4;
      case vk::Format::eR16G16B16A16Sfloat:
        return 8;
      case vk::Format::eR8G8B8A8Unorm:
      case vk::Format::eR8G8B8A8Srgb:
        return 4;
      default:
        return std::nullopt;
    }
  }
} // namespace

hierro::Status Texture::initialize_image(const TextureDesc& desc, uint32_t mip_levels) {
  if (desc.data == nullptr || desc.width == 0 || desc.height == 0 || mip_levels == 0) {
    return hierro::InvalidArgument("Texture::initialize_image: invalid texels or dimensions");
  }
  const vk::Format format = to_vk(desc.format);
  const auto texel_bytes = texel_size(format);
  if (!texel_bytes) {
    return hierro::InvalidArgument("Texture::initialize_image: unsupported format");
  }
  ASSIGN_OR_RETURN(auto image_size, texture_data_size(desc.width, desc.height, *texel_bytes));
  if (image_size > std::numeric_limits<size_t>::max()) {
    return hierro::ResourceExhausted("Texture::initialize_image: image size exceeds host address space");
  }
  Renderer& renderer = *this->renderer_;
  ASSIGN_OR_RETURN(
    this->image,
    Image::init(
      renderer,
      vk::ImageCreateInfo()
        .setImageType(vk::ImageType::e2D)
        .setFormat(format)
        .setExtent({ desc.width, desc.height, 1 })
        .setArrayLayers(1)
        .setTiling(vk::ImageTiling::eOptimal)
        .setUsage(
          vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled
          | vk::ImageUsageFlagBits::eTransferSrc
        )
        .setSharingMode(vk::SharingMode::eExclusive)
        .setMipLevels(mip_levels)
        .setSamples(vk::SampleCountFlagBits::e1)
        .setInitialLayout(vk::ImageLayout::eUndefined)
    )
  );
  ASSIGN_OR_RETURN(
    auto staging,
    renderer.staging_buffer(image_size, Renderer::StagingPurpose::eUpload)
  );
  RETURN_IF_ERROR(staging.buffer->write(desc.data, static_cast<size_t>(image_size)));
  RETURN_IF_ERROR(renderer.upload_buffer_to_image(
    staging.buffer->buffer, this->image->image, desc.width, desc.height, mip_levels, format
  ));
  this->info_ = TextureInfo { desc.width, desc.height, desc.format, *texel_bytes };
  return hierro::Ok();
}

hierro::StatusOr<std::unique_ptr<Texture>>
Texture::create(Renderer& renderer_, const TextureDesc& desc) {
  auto texture = std::make_unique<Texture>(renderer_);
  RETURN_IF_ERROR(texture->initialize_image(desc, 1));

  texture->sampler_info = vk::SamplerCreateInfo()
                            .setMagFilter(vk::Filter::eLinear)
                            .setMinFilter(vk::Filter::eLinear)
                            .setMipmapMode(vk::SamplerMipmapMode::eNearest)
                            .setAddressModeU(vk::SamplerAddressMode::eClampToEdge)
                            .setAddressModeV(vk::SamplerAddressMode::eClampToEdge)
                            .setAddressModeW(vk::SamplerAddressMode::eClampToEdge)
                            .setAnisotropyEnable(vk::False)
                            .setCompareEnable(vk::False)
                            .setCompareOp(vk::CompareOp::eAlways)
                            .setMinLod(0.0f)
                            .setMaxLod(0.0f);
  return texture;
}

hierro::StatusOr<TextureHandles> Texture::handles() {
  if (this->cached_texture_handle_ != UINT32_MAX && this->cached_sampler_handle_ != UINT32_MAX) {
    return TextureHandles { this->cached_texture_handle_, this->cached_sampler_handle_ };
  }
  auto handles = this->renderer_->descriptor_backend->alloc_texture(*this);
  if (handles.texture == UINT32_MAX || handles.sampler == UINT32_MAX) {
    return hierro::ResourceExhausted("descriptor heap exhausted");
  }
  this->cached_texture_handle_ = handles.texture;
  this->cached_sampler_handle_ = handles.sampler;
  return handles;
}

hierro::StatusOr<Renderer::StagingBuffer> Renderer::staging_buffer(
  vk::DeviceSize size,
  StagingPurpose purpose
) {
  if (size == 0) {
    return hierro::InvalidArgument("staging_buffer: zero-size request");
  }
  const bool upload = purpose == StagingPurpose::eUpload;
  const auto usage = upload ? vk::BufferUsageFlagBits::eTransferSrc
                            : vk::BufferUsageFlagBits::eTransferDst;
  const auto access = upload ? Buffer::HostAccess::eSequentialWrite : Buffer::HostAccess::eRandom;
  constexpr vk::DeviceSize kMaxCachedUploadSize = 16u << 20;
  if (upload && size > kMaxCachedUploadSize) {
    ASSIGN_OR_RETURN(
      auto temporary,
      Buffer::init(*this, vk::BufferCreateInfo().setSize(size).setUsage(usage), access)
    );
    auto* raw = temporary.get();
    return StagingBuffer { std::move(temporary), raw };
  }
  std::unique_ptr<Buffer>& buffer = upload ? this->upload_staging_ : this->readback_staging_;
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
  ASSIGN_OR_RETURN(
    buffer,
    Buffer::init(*this, vk::BufferCreateInfo().setSize(want).setUsage(usage), access)
  );
  return StagingBuffer { nullptr, buffer.get() };
}

hierro::Status Renderer::upload_textures(std::span<const TextureUpload> uploads) {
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
    if (upload.texture->renderer_ != this) {
      return hierro::InvalidArgument("upload_textures: texture belongs to a different Renderer");
    }
    if (!uploaded_textures.insert(upload.texture).second) {
      return hierro::InvalidArgument("upload_textures: duplicate texture in batch");
    }
    const TextureInfo& info = upload.texture->info();
    if (info.width == 0 || info.height == 0 || info.texel_bytes == 0) {
      return hierro::InvalidArgument("upload_textures: texture has no recorded shape");
    }
    ASSIGN_OR_RETURN(auto size, texture_data_size(info.width, info.height, info.texel_bytes));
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

  ASSIGN_OR_RETURN(
    auto staging,
    this->staging_buffer(total, StagingPurpose::eUpload)
  );
  for (size_t i = 0; i < copies.size(); i++) {
    RETURN_IF_ERROR(staging.buffer->write(copies[i].offset, uploads[i].data, copies[i].size));
  }

  ASSIGN_OR_RETURN(auto command_buffer, this->begin_single_time_commands());
  for (auto& copy : copies) {
    const TextureInfo& info = copy.texture->info();
    auto* image = copy.texture->image.get();
    auto acquire = vk::ImageMemoryBarrier2()
                     .setImage(image->image)
                     .setOldLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
                     .setNewLayout(vk::ImageLayout::eTransferDstOptimal)
                     .setSrcStageMask(vk::PipelineStageFlagBits2::eAllCommands)
                     .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
                     .setSrcAccessMask(vk::AccessFlagBits2::eShaderRead)
                     .setDstAccessMask(vk::AccessFlagBits2::eTransferWrite)
                     .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(acquire));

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
      image->image,
      vk::ImageLayout::eTransferDstOptimal,
      region
    );

    auto release = vk::ImageMemoryBarrier2()
                     .setImage(image->image)
                     .setOldLayout(vk::ImageLayout::eTransferDstOptimal)
                     .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
                     .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
                     .setDstStageMask(vk::PipelineStageFlagBits2::eAllCommands)
                     .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
                     .setDstAccessMask(vk::AccessFlagBits2::eShaderRead)
                     .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(release));
  }
  RETURN_IF_ERROR(this->end_single_time_commands(std::move(command_buffer)));
  for (auto& [id, entry] : this->render_graph->registered_) {
    if (entry.texture && uploaded_textures.contains(entry.texture)) {
      this->render_graph->current_image_states_[id] = {
        vk::PipelineStageFlagBits2::eAllCommands,
        vk::AccessFlagBits2::eShaderRead,
        vk::ImageLayout::eShaderReadOnlyOptimal,
      };
    }
  }
  return hierro::Ok();
}

hierro::Status Renderer::upload_buffer_to_image(
  vk::Buffer buffer,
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
    const auto properties = this->device->physical_device.getFormatProperties(image_format);
    if (!(properties.optimalTilingFeatures
          & vk::FormatFeatureFlagBits::eSampledImageFilterLinear)) {
      return hierro::Unsupported("texture image format does not support linear blitting");
    }
  }

  ASSIGN_OR_RETURN(auto command_buffer, this->begin_single_time_commands());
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
  command_buffer.copyBufferToImage(buffer, image, vk::ImageLayout::eTransferDstOptimal, region);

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
    blit.dstSubresource = vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor, level, 0, 1);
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
  return this->end_single_time_commands(std::move(command_buffer));
}

} // namespace hierro

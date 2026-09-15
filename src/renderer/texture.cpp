#include "hierro/renderer/texture.hpp"

#include "hierro/renderer/format.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <stb_image.h>

namespace hierro {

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
  // RAII so early returns below cannot leak the stb buffer.
  std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(raw_pixels, &stbi_image_free);
  if (tex_width <= 0 || tex_height <= 0) {
    return hierro::IoError("invalid texture dimensions: " + path_str);
  }
  // size_t first: int multiplication would overflow on very large textures.
  vk::DeviceSize image_size = vk::DeviceSize(tex_width) * vk::DeviceSize(tex_height) * 4;

  uint32_t mip_levels =
    static_cast<uint32_t>(std::floor(std::log2(std::max(tex_width, tex_height)))) + 1;

  ASSIGN_OR_RETURN(
    auto staging_buffer,
    Buffer::init(
      *texture->renderer_,
      vk::BufferCreateInfo().setSize(image_size).setUsage(vk::BufferUsageFlagBits::eTransferSrc)
    )
  );
  RETURN_IF_ERROR(staging_buffer->write(pixels.get(), image_size));

  ASSIGN_OR_RETURN(
    texture->image,
    Image::init(
      *texture->renderer_,
      vk::ImageCreateInfo()
        .setImageType(vk::ImageType::e2D)
        .setFormat(vk::Format::eR8G8B8A8Srgb)
        .setExtent({ static_cast<uint32_t>(tex_width), static_cast<uint32_t>(tex_height), 1 })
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

  ASSIGN_OR_RETURN(auto command_buffer, texture->renderer_->begin_single_time_commands());
  auto barrier = vk::ImageMemoryBarrier2()
                   .setImage(texture->image->image)
                   .setOldLayout(vk::ImageLayout::eUndefined)
                   .setNewLayout(vk::ImageLayout::eGeneral)
                   .setSrcAccessMask({})
                   .setDstAccessMask(vk::AccessFlagBits2::eTransferWrite)
                   .setSrcStageMask(vk::PipelineStageFlagBits2::eTopOfPipe)
                   .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
                   .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, mip_levels, 0, 1 });
  auto dep_info = vk::DependencyInfo().setImageMemoryBarriers(barrier);
  command_buffer.pipelineBarrier2(dep_info);
  RETURN_IF_ERROR(texture->renderer_->end_single_time_commands(std::move(command_buffer)));

  RETURN_IF_ERROR(
    texture->renderer_
      ->copy_buffer_to_image(staging_buffer->buffer, texture->image->image, tex_width, tex_height)
  );

  RETURN_IF_ERROR(texture->renderer_->generate_mipmaps(
    texture->image->image,
    vk::Format::eR8G8B8A8Srgb,
    tex_width,
    tex_height,
    mip_levels
  ));

  texture->info_ =
    TextureInfo { uint32_t(tex_width), uint32_t(tex_height), Format::eR8G8B8A8Srgb, 4 };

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

hierro::StatusOr<std::unique_ptr<Texture>>
Texture::create(Renderer& renderer_, const TextureDesc& desc) {
  if (desc.width == 0 || desc.height == 0) {
    return hierro::InvalidArgument("Texture::create: zero extent");
  }
  if (desc.data == nullptr) {
    return hierro::InvalidArgument("Texture::create: null pixels");
  }
  vk::Format format = to_vk(desc.format);
  auto texel = texel_size(format);
  if (!texel) {
    return hierro::InvalidArgument("Texture::create: unsupported format");
  }
  auto texture = std::make_unique<Texture>(renderer_);

  ASSIGN_OR_RETURN(
    texture->image,
    Image::init(
      renderer_,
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
        .setMipLevels(1)
        .setSamples(vk::SampleCountFlagBits::e1)
        .setInitialLayout(vk::ImageLayout::eUndefined)
    )
  );

  vk::DeviceSize image_size = vk::DeviceSize(desc.width) * desc.height * *texel;
  ASSIGN_OR_RETURN(
    auto staging_buffer,
    Buffer::init(
      renderer_,
      vk::BufferCreateInfo().setSize(image_size).setUsage(vk::BufferUsageFlagBits::eTransferSrc)
    )
  );
  RETURN_IF_ERROR(staging_buffer->write(desc.data, image_size));

  ASSIGN_OR_RETURN(auto command_buffer, renderer_.begin_single_time_commands());
  auto barrier = vk::ImageMemoryBarrier2()
                   .setImage(texture->image->image)
                   .setOldLayout(vk::ImageLayout::eUndefined)
                   .setNewLayout(vk::ImageLayout::eGeneral)
                   .setSrcAccessMask({})
                   .setDstAccessMask(vk::AccessFlagBits2::eTransferWrite)
                   .setSrcStageMask(vk::PipelineStageFlagBits2::eTopOfPipe)
                   .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
                   .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
  command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(barrier));
  RETURN_IF_ERROR(renderer_.end_single_time_commands(std::move(command_buffer)));

  RETURN_IF_ERROR(
    renderer_
      .copy_buffer_to_image(staging_buffer->buffer, texture->image->image, desc.width, desc.height)
  );

  texture->info_ = TextureInfo { desc.width, desc.height, desc.format, *texel };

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
  auto handles = this->renderer_->descriptor_heap->alloc_texture(*this);
  if (handles.texture == UINT32_MAX || handles.sampler == UINT32_MAX) {
    return hierro::ResourceExhausted("descriptor heap exhausted");
  }
  this->cached_texture_handle_ = handles.texture;
  this->cached_sampler_handle_ = handles.sampler;
  return handles;
}

hierro::StatusOr<Buffer*> Renderer::staging_buffer(
  vk::DeviceSize size,
  vk::BufferUsageFlags usage,
  Buffer::HostAccess access
) {
  const bool host_cached = access == Buffer::HostAccess::eRandom;
  std::unique_ptr<Buffer>& buffer = host_cached ? this->readback_staging_ : this->upload_staging_;
  vk::DeviceSize& capacity =
    host_cached ? this->readback_staging_size_ : this->upload_staging_size_;
  if (buffer != nullptr && capacity >= size) {
    return buffer.get();
  }
  vk::DeviceSize want = 1u << 20;
  while (want < size) {
    want *= 2;
  }
  ASSIGN_OR_RETURN(
    buffer,
    Buffer::init(*this, vk::BufferCreateInfo().setSize(want).setUsage(usage), access)
  );
  capacity = want;
  return buffer.get();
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
  vk::DeviceSize total = 0;
  for (auto& upload : uploads) {
    if (upload.texture == nullptr || upload.data == nullptr) {
      return hierro::InvalidArgument("upload_textures: null texture or data");
    }
    const TextureInfo& info = upload.texture->info();
    if (info.width == 0 || info.height == 0 || info.texel_bytes == 0) {
      return hierro::InvalidArgument("upload_textures: texture has no recorded shape");
    }
    vk::DeviceSize size = vk::DeviceSize(info.width) * info.height * info.texel_bytes;
    total = (total + kAlignment - 1) / kAlignment * kAlignment;
    copies.push_back(Copy { upload.texture, total, size });
    total += size;
  }

  ASSIGN_OR_RETURN(
    Buffer * staging,
    this->staging_buffer(
      total,
      vk::BufferUsageFlagBits::eTransferSrc,
      Buffer::HostAccess::eSequentialWrite
    )
  );
  for (size_t i = 0; i < copies.size(); i++) {
    RETURN_IF_ERROR(staging->write(copies[i].offset, uploads[i].data, copies[i].size));
  }

  ASSIGN_OR_RETURN(auto command_buffer, this->begin_single_time_commands());
  for (auto& copy : copies) {
    const TextureInfo& info = copy.texture->info();
    auto* image = copy.texture->image.get();
    // The texture was last read by a compute pass (or written by a previous
    // upload): make that visible to the copy, then publish the new texels to
    // every later reader. The graph sees the same {read, General} state before
    // and after, so it will not add a barrier of its own.
    auto acquire = vk::ImageMemoryBarrier2()
                     .setImage(image->image)
                     .setOldLayout(vk::ImageLayout::eGeneral)
                     .setNewLayout(vk::ImageLayout::eGeneral)
                     .setSrcStageMask(vk::PipelineStageFlagBits2::eAllCommands)
                     .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
                     .setSrcAccessMask(
                       vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite
                       | vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eTransferRead
                     )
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
    command_buffer
      .copyBufferToImage(staging->buffer, image->image, vk::ImageLayout::eGeneral, region);

    auto release = vk::ImageMemoryBarrier2()
                     .setImage(image->image)
                     .setOldLayout(vk::ImageLayout::eGeneral)
                     .setNewLayout(vk::ImageLayout::eGeneral)
                     .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
                     .setDstStageMask(vk::PipelineStageFlagBits2::eAllCommands)
                     .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
                     .setDstAccessMask(vk::AccessFlagBits2::eShaderRead)
                     .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(release));
  }
  return this->end_single_time_commands(std::move(command_buffer));
}

hierro::Status Renderer::copy_buffer_to_image(
  vk::Buffer buffer,
  vk::Image image,
  uint32_t width,
  uint32_t height
) {
  ASSIGN_OR_RETURN(auto command_buffer, this->begin_single_time_commands());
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
  command_buffer.copyBufferToImage(buffer, image, vk::ImageLayout::eGeneral, region);
  RETURN_IF_ERROR(this->end_single_time_commands(std::move(command_buffer)));

  return hierro::Ok();
}

hierro::Status Renderer::generate_mipmaps(
  vk::Image image,
  vk::Format image_format,
  int32_t tex_width,
  int32_t tex_height,
  uint32_t mip_levels
) {
  vk::FormatProperties format_properties =
    this->device->physical_device.getFormatProperties(image_format);

  if (!(format_properties.optimalTilingFeatures
        & vk::FormatFeatureFlagBits::eSampledImageFilterLinear)) {
    return hierro::Unsupported("texture image format does not support linear blitting!");
  }

  ASSIGN_OR_RETURN(auto command_buffer, this->begin_single_time_commands());

  vk::ImageMemoryBarrier barrier(
    vk::AccessFlagBits::eTransferWrite,
    vk::AccessFlagBits::eTransferRead,
    vk::ImageLayout::eGeneral,
    vk::ImageLayout::eGeneral,
    vk::QueueFamilyIgnored,
    vk::QueueFamilyIgnored,
    image
  );
  barrier.subresourceRange.aspectMask = vk::ImageAspectFlagBits::eColor;
  barrier.subresourceRange.baseArrayLayer = 0;
  barrier.subresourceRange.layerCount = 1;
  barrier.subresourceRange.levelCount = 1;

  int32_t mip_width = tex_width;
  int32_t mip_height = tex_height;

  for (uint32_t i = 1; i < mip_levels; i++) {
    barrier.subresourceRange.baseMipLevel = i - 1;
    barrier.oldLayout = vk::ImageLayout::eGeneral;
    barrier.newLayout = vk::ImageLayout::eGeneral;
    barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
    barrier.dstAccessMask = vk::AccessFlagBits::eTransferRead;

    command_buffer.pipelineBarrier(
      vk::PipelineStageFlagBits::eTransfer,
      vk::PipelineStageFlagBits::eTransfer,
      {},
      {},
      {},
      barrier
    );

    vk::ArrayWrapper1D<vk::Offset3D, 2> offsets, dst_offsets;
    offsets[0] = vk::Offset3D(0, 0, 0);
    offsets[1] = vk::Offset3D(mip_width, mip_height, 1);
    dst_offsets[0] = vk::Offset3D(0, 0, 0);
    dst_offsets[1] =
      vk::Offset3D(mip_width > 1 ? mip_width / 2 : 1, mip_height > 1 ? mip_height / 2 : 1, 1);
    vk::ImageBlit blit = { {}, offsets, {}, dst_offsets };
    blit.srcSubresource = vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor, i - 1, 0, 1);
    blit.dstSubresource = vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor, i, 0, 1);

    command_buffer.blitImage(
      image,
      vk::ImageLayout::eGeneral,
      image,
      vk::ImageLayout::eGeneral,
      { blit },
      vk::Filter::eLinear
    );

    barrier.oldLayout = vk::ImageLayout::eGeneral;
    barrier.newLayout = vk::ImageLayout::eGeneral;
    barrier.srcAccessMask = vk::AccessFlagBits::eTransferRead;
    barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;

    command_buffer.pipelineBarrier(
      vk::PipelineStageFlagBits::eTransfer,
      vk::PipelineStageFlagBits::eFragmentShader,
      {},
      {},
      {},
      barrier
    );

    if (mip_width > 1)
      mip_width /= 2;
    if (mip_height > 1)
      mip_height /= 2;
  }

  barrier.subresourceRange.baseMipLevel = mip_levels - 1;
  barrier.oldLayout = vk::ImageLayout::eGeneral;
  barrier.newLayout = vk::ImageLayout::eGeneral;
  barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
  barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;

  command_buffer.pipelineBarrier(
    vk::PipelineStageFlagBits::eTransfer,
    vk::PipelineStageFlagBits::eFragmentShader,
    {},
    {},
    {},
    barrier
  );

  RETURN_IF_ERROR(this->end_single_time_commands(std::move(command_buffer)));

  return hierro::Ok();
}

} // namespace hierro

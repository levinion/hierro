#include "hierro/renderer/texture.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include <algorithm>
#include <cmath>
#include <memory>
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

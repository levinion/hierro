#include "hierro/renderer/texture.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include <stb_image.h>

namespace hierro {

absl::StatusOr<std::unique_ptr<Texture>>
Texture::load(Renderer* renderer_, std::string path) {
  auto texture = std::make_unique<Texture>(renderer_);

  int tex_width, tex_height, tex_channels;
  auto pixels = stbi_load(
    path.c_str(),
    &tex_width,
    &tex_height,
    &tex_channels,
    STBI_rgb_alpha
  );
  if (!pixels) {
    return absl::InternalError("failed to load texture image! (" + path + "): " + std::string(stbi_failure_reason() ? stbi_failure_reason() : "unknown"));
  }
  vk::DeviceSize image_size = tex_width * tex_height * 4;

  uint32_t mip_levels = static_cast<uint32_t>(
                          std::floor(std::log2(std::max(tex_width, tex_height)))
                        )
    + 1;

  ASSIGN_OR_RETURN(
    auto staging_buffer,
    Buffer::init(
      texture->renderer,
      vk::BufferCreateInfo()
        .setSize(image_size)
        .setUsage(vk::BufferUsageFlagBits::eTransferSrc)
    )
  );
  staging_buffer->write(pixels, image_size);
  stbi_image_free(pixels);

  ASSIGN_OR_RETURN(
    texture->image,
    Image::init(
      texture->renderer,
      vk::ImageCreateInfo()
        .setImageType(vk::ImageType::e2D)
        .setFormat(vk::Format::eR8G8B8A8Srgb)
        .setExtent(
          { static_cast<uint32_t>(tex_width),
            static_cast<uint32_t>(tex_height),
            1 }
        )
        .setArrayLayers(1)
        .setTiling(vk::ImageTiling::eOptimal)
        .setUsage(
          vk::ImageUsageFlagBits::eTransferDst
          | vk::ImageUsageFlagBits::eSampled
          | vk::ImageUsageFlagBits::eTransferSrc
        )
        .setSharingMode(vk::SharingMode::eExclusive)
        .setMipLevels(mip_levels)
        .setSamples(vk::SampleCountFlagBits::e1)
        .setInitialLayout(vk::ImageLayout::eUndefined)
    )
  );

  ASSIGN_OR_RETURN(
    auto command_buffer,
    texture->renderer->begin_single_time_commands()
  );
  auto barrier =
    vk::ImageMemoryBarrier2()
      .setImage(texture->image->image)
      .setOldLayout(vk::ImageLayout::eUndefined)
      .setNewLayout(vk::ImageLayout::eGeneral)
      .setSrcAccessMask({})
      .setDstAccessMask(vk::AccessFlagBits2::eTransferWrite)
      .setSrcStageMask(vk::PipelineStageFlagBits2::eTopOfPipe)
      .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setSubresourceRange(
        { vk::ImageAspectFlagBits::eColor, 0, mip_levels, 0, 1 }
      );
  auto dep_info = vk::DependencyInfo().setImageMemoryBarriers(barrier);
  command_buffer.pipelineBarrier2(dep_info);
  texture->renderer->end_single_time_commands(std::move(command_buffer));

  RETURN_IF_ERROR(texture->renderer->copy_buffer_to_image(
    staging_buffer->buffer,
    texture->image->image,
    tex_width,
    tex_height
  ));

  RETURN_IF_ERROR(texture->renderer->generate_mipmaps(
    texture->image->image,
    vk::Format::eR8G8B8A8Srgb,
    tex_width,
    tex_height,
    mip_levels
  ));

  auto properties = texture->renderer->device->physical_device.getProperties();
  texture->sampler_info =
    vk::SamplerCreateInfo()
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

absl::StatusOr<TextureHandles> Texture::handles() {
  if (
    this->cached_texture_handle != UINT32_MAX
    && this->cached_sampler_handle != UINT32_MAX
  ) {
    return TextureHandles { this->cached_texture_handle,
                            this->cached_sampler_handle };
  }
  auto handles = this->renderer->descriptor_heap->alloc_texture(*this);
  if (
    handles.texture == UINT32_MAX || handles.sampler == UINT32_MAX
  ) {
    return absl::InternalError("descriptor heap exhausted");
  }
  this->cached_texture_handle = handles.texture;
  this->cached_sampler_handle = handles.sampler;
  return handles;
}

} // namespace hierro

#include "hierro/renderer/texture.hpp"

#include "hierro/renderer/descriptor_backend.hpp"
#include "hierro/renderer/device.hpp"
#include "hierro/renderer/format.hpp"
#include "hierro/renderer/gpu_context.hpp"
#include "hierro/renderer/transfer_manager.hpp"
#include "hierro/status.hpp"
#include "renderer/texture_data.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <stb_image.h>

namespace hierro {

Texture::Texture(GpuContext& gpu, TransferManager& transfer, DescriptorBackend& descriptors) :
  gpu_(&gpu),
  transfer_(&transfer),
  descriptor_backend_(&descriptors) {}

hierro::StatusOr<std::unique_ptr<Texture>> Texture::load(
  GpuContext& gpu,
  TransferManager& transfer,
  DescriptorBackend& descriptors,
  const std::filesystem::path& path
) {
  auto texture = std::make_unique<Texture>(gpu, transfer, descriptors);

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

  auto properties = gpu.device->physical_device.getProperties();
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

hierro::Status Texture::initialize_image(const TextureDesc& desc, uint32_t mip_levels) {
  if (desc.data == nullptr || desc.width == 0 || desc.height == 0 || mip_levels == 0) {
    return hierro::InvalidArgument("Texture::initialize_image: invalid texels or dimensions");
  }
  const vk::Format format = to_vk(desc.format);
  const auto texel_bytes = texture_data::texel_size(format);
  if (!texel_bytes) {
    return hierro::InvalidArgument("Texture::initialize_image: unsupported format");
  }
  ASSIGN_OR_RETURN(auto image_size, texture_data::data_size(desc.width, desc.height, *texel_bytes));
  if (image_size > std::numeric_limits<size_t>::max()) {
    return hierro::ResourceExhausted(
      "Texture::initialize_image: image size exceeds host address space"
    );
  }
  ASSIGN_OR_RETURN(
    this->image,
    Image::init(
      *this->gpu_,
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
    this->transfer_->staging_buffer(image_size, TransferManager::StagingPurpose::eUpload)
  );
  RETURN_IF_ERROR(staging.buffer->write(desc.data, static_cast<size_t>(image_size)));
  RETURN_IF_ERROR(this->transfer_->upload_buffer_to_image(
    staging.buffer->buffer,
    this->image->image,
    desc.width,
    desc.height,
    mip_levels,
    format
  ));
  this->info_ = TextureInfo { desc.width, desc.height, desc.format, *texel_bytes };
  return hierro::Ok();
}

hierro::StatusOr<std::unique_ptr<Texture>> Texture::create(
  GpuContext& gpu,
  TransferManager& transfer,
  DescriptorBackend& descriptors,
  const TextureDesc& desc
) {
  auto texture = std::make_unique<Texture>(gpu, transfer, descriptors);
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
  auto handles = this->descriptor_backend_->alloc_texture(*this);
  if (handles.texture == UINT32_MAX || handles.sampler == UINT32_MAX) {
    return hierro::ResourceExhausted("descriptor slots exhausted");
  }
  this->cached_texture_handle_ = handles.texture;
  this->cached_sampler_handle_ = handles.sampler;
  return handles;
}

} // namespace hierro

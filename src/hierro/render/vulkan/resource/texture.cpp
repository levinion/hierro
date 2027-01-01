#include "hierro/render/rhi/texture.hpp"

#include "hierro/render/vulkan/resource/descriptor_backend.hpp"
#include "hierro/render/vulkan/device/device.hpp"
#include "hierro/render/vulkan/device/format.hpp"
#include "hierro/render/vulkan/device/gpu_context.hpp"
#include "hierro/render/vulkan/graph/renderer_internal.hpp"
#include "hierro/render/vulkan/resource/texture_data.hpp"
#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/vulkan/resource/transfer_manager.hpp"
#include "hierro/core/base/status.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <stb_image.h>
#include <string_view>

namespace hierro {
namespace {
  hierro::Status initialize_image(Texture& texture, const TextureDesc& desc, uint32_t mip_levels) {
    auto& impl = TextureInternal::get(texture);
    if (desc.data == nullptr || desc.width == 0 || desc.height == 0 || mip_levels == 0) {
      return hierro::InvalidArgument("Texture::initialize_image: invalid texels or dimensions");
    }
    const vk::Format format = to_vk(desc.format);
    const auto texel_bytes = texture_data::texel_size(format);
    if (!texel_bytes) {
      return hierro::InvalidArgument("Texture::initialize_image: unsupported format");
    }
    HIERRO_ASSIGN_OR_RETURN(
      auto image_size,
      texture_data::data_size(desc.width, desc.height, *texel_bytes)
    );
    if (image_size > std::numeric_limits<size_t>::max()) {
      return hierro::ResourceExhausted(
        "Texture::initialize_image: image size exceeds host address space"
      );
    }
    HIERRO_ASSIGN_OR_RETURN(
      impl.image,
      Image::init(
        *impl.gpu,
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
    HIERRO_ASSIGN_OR_RETURN(
      auto staging,
      impl.transfer->staging_buffer(image_size, TransferManager::StagingPurpose::eUpload)
    );
    HIERRO_RETURN_IF_ERROR(staging.buffer->write(desc.data, static_cast<size_t>(image_size)));
    HIERRO_RETURN_IF_ERROR(impl.transfer->upload_buffer_to_image(
      staging.buffer->buffer,
      impl.image->image,
      desc.width,
      desc.height,
      mip_levels,
      format
    ));
    impl.info = TextureInfo { desc.width, desc.height, desc.format, *texel_bytes, mip_levels, false };
    return hierro::Ok();
  }

  hierro::Status initialize_cubemap(Texture& texture, const CubemapDesc& desc) {
    auto& impl = TextureInternal::get(texture);
    if (desc.face_size == 0 || desc.mip_levels == 0) {
      return hierro::InvalidArgument("Texture::create_cubemap: invalid dimensions");
    }
    uint32_t max_mips = 1;
    for (uint32_t size = desc.face_size; size > 1; size >>= 1) {
      ++max_mips;
    }
    if (desc.mip_levels > max_mips) {
      return hierro::InvalidArgument("Texture::create_cubemap: too many mip levels");
    }
    const vk::Format format = to_vk(desc.format);
    const auto texel_bytes = texture_data::texel_size(format);
    if (!texel_bytes) {
      return hierro::InvalidArgument("Texture::create_cubemap: unsupported format");
    }
    HIERRO_ASSIGN_OR_RETURN(
      impl.image,
      Image::init(
        *impl.gpu,
        vk::ImageCreateInfo()
          .setFlags(vk::ImageCreateFlagBits::eCubeCompatible)
          .setImageType(vk::ImageType::e2D)
          .setFormat(format)
          .setExtent({ desc.face_size, desc.face_size, 1 })
          .setArrayLayers(6)
          .setTiling(vk::ImageTiling::eOptimal)
          .setUsage(
            vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled
            | vk::ImageUsageFlagBits::eTransferSrc
          )
          .setSharingMode(vk::SharingMode::eExclusive)
          .setMipLevels(desc.mip_levels)
          .setSamples(vk::SampleCountFlagBits::e1)
          .setInitialLayout(vk::ImageLayout::eUndefined)
      )
    );
    HIERRO_RETURN_IF_ERROR(impl.transfer->upload_cubemap_image(
      impl.image->image,
      desc.face_size,
      desc.mip_levels,
      format,
      desc.mip_face_data
    ));
    impl.info = TextureInfo {
      desc.face_size,
      desc.face_size,
      desc.format,
      *texel_bytes,
      desc.mip_levels,
      true,
    };
    const vk::Filter filter =
      desc.filter == TextureFilter::eNearest ? vk::Filter::eNearest : vk::Filter::eLinear;
    impl.sampler_info = vk::SamplerCreateInfo()
                          .setMagFilter(filter)
                          .setMinFilter(filter)
                          .setMipmapMode(vk::SamplerMipmapMode::eLinear)
                          .setAddressModeU(vk::SamplerAddressMode::eClampToEdge)
                          .setAddressModeV(vk::SamplerAddressMode::eClampToEdge)
                          .setAddressModeW(vk::SamplerAddressMode::eClampToEdge)
                          .setMipLodBias(0.0f)
                          .setAnisotropyEnable(vk::False)
                          .setMaxAnisotropy(1.0f)
                          .setCompareEnable(vk::False)
                          .setCompareOp(vk::CompareOp::eAlways)
                          .setMinLod(0.0f)
                          .setMaxLod(float(desc.mip_levels));
    return hierro::Ok();
  }

  hierro::StatusOr<std::unique_ptr<Texture>> upload_decoded_texture(
    GpuContext& gpu,
    TransferManager& transfer,
    DescriptorBackend& descriptors,
    const stbi_uc* pixels,
    int width,
    int height,
    bool srgb,
    std::string_view source
  ) {
    if (!pixels || width <= 0 || height <= 0) {
      return hierro::IoError("invalid texture dimensions: " + std::string(source));
    }
    auto texture = TextureInternal::create(gpu, transfer, descriptors);
    const uint32_t tex_width = static_cast<uint32_t>(width);
    const uint32_t tex_height = static_cast<uint32_t>(height);
    const uint32_t mip_levels =
      static_cast<uint32_t>(std::floor(std::log2(std::max(tex_width, tex_height)))) + 1;
    const auto format = srgb ? Format::eR8G8B8A8Srgb : Format::eR8G8B8A8Unorm;
    const TextureDesc desc { tex_width, tex_height, format, pixels };
    HIERRO_RETURN_IF_ERROR(initialize_image(*texture, desc, mip_levels));

    auto properties = gpu.device->physical_device.getProperties();
    auto& impl = TextureInternal::get(*texture);
    impl.sampler_info = vk::SamplerCreateInfo()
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
} // namespace

std::unique_ptr<Texture> TextureInternal::create(
  GpuContext& gpu,
  TransferManager& transfer,
  DescriptorBackend& descriptors
) {
  std::unique_ptr<Texture> texture(new Texture());
  texture->impl_ = std::make_unique<Texture::Impl>();
  texture->impl_->gpu = &gpu;
  texture->impl_->transfer = &transfer;
  texture->impl_->descriptors = &descriptors;
  return texture;
}

Texture::Impl& TextureInternal::get(Texture& texture) {
  return *texture.impl_;
}

const Texture::Impl& TextureInternal::get(const Texture& texture) {
  return *texture.impl_;
}

Texture::Texture() = default;

Texture::~Texture() {
  if (this->impl_ && this->impl_->image && this->impl_->transfer) {
    this->impl_->transfer->drop_pending_uploads_for(this->impl_->image->image);
  }
}

Texture::Texture(Texture&&) noexcept = default;

Texture& Texture::operator=(Texture&&) noexcept = default;

hierro::StatusOr<std::unique_ptr<Texture>> TextureInternal::load(
  GpuContext& gpu,
  TransferManager& transfer,
  DescriptorBackend& descriptors,
  const std::filesystem::path& path,
  bool srgb
) {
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
  return upload_decoded_texture(
    gpu,
    transfer,
    descriptors,
    pixels.get(),
    tex_width,
    tex_height,
    srgb,
    path_str
  );
}

hierro::StatusOr<std::unique_ptr<Texture>> TextureInternal::load_memory(
  GpuContext& gpu,
  TransferManager& transfer,
  DescriptorBackend& descriptors,
  std::span<const uint8_t> encoded_bytes,
  bool srgb
) {
  if (encoded_bytes.empty() || encoded_bytes.size() > size_t(std::numeric_limits<int>::max())) {
    return hierro::InvalidArgument("Texture::load_memory: invalid encoded byte range");
  }
  int tex_width, tex_height, tex_channels;
  auto* raw_pixels = stbi_load_from_memory(
    encoded_bytes.data(),
    static_cast<int>(encoded_bytes.size()),
    &tex_width,
    &tex_height,
    &tex_channels,
    STBI_rgb_alpha
  );
  if (!raw_pixels) {
    return hierro::IoError(
      "failed to load in-memory texture: "
      + std::string(stbi_failure_reason() ? stbi_failure_reason() : "unknown")
    );
  }
  std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(raw_pixels, &stbi_image_free);
  return upload_decoded_texture(
    gpu,
    transfer,
    descriptors,
    pixels.get(),
    tex_width,
    tex_height,
    srgb,
    "<memory>"
  );
}

hierro::StatusOr<std::unique_ptr<Texture>> TextureInternal::create(
  GpuContext& gpu,
  TransferManager& transfer,
  DescriptorBackend& descriptors,
  const TextureDesc& desc,
  bool mipmapped
) {
  auto texture = TextureInternal::create(gpu, transfer, descriptors);
  const uint32_t mip_levels = mipmapped
    ? static_cast<uint32_t>(
        std::floor(std::log2(float(std::max(1u, std::max(desc.width, desc.height)))))
      )
      + 1u
    : 1u;
  HIERRO_RETURN_IF_ERROR(initialize_image(*texture, desc, mip_levels));

  auto properties = gpu.device->physical_device.getProperties();
  const vk::Filter filter =
    desc.filter == TextureFilter::eNearest ? vk::Filter::eNearest : vk::Filter::eLinear;
  texture->impl_->sampler_info =
    vk::SamplerCreateInfo()
      .setMagFilter(filter)
      .setMinFilter(filter)
      .setMipmapMode(mipmapped ? vk::SamplerMipmapMode::eLinear : vk::SamplerMipmapMode::eNearest)
      .setAddressModeU(
        mipmapped ? vk::SamplerAddressMode::eRepeat : vk::SamplerAddressMode::eClampToEdge
      )
      .setAddressModeV(
        mipmapped ? vk::SamplerAddressMode::eRepeat : vk::SamplerAddressMode::eClampToEdge
      )
      .setAddressModeW(
        mipmapped ? vk::SamplerAddressMode::eRepeat : vk::SamplerAddressMode::eClampToEdge
      )
      .setMipLodBias(0.0f)
      .setAnisotropyEnable(mipmapped ? vk::True : vk::False)
      .setMaxAnisotropy(mipmapped ? properties.limits.maxSamplerAnisotropy : 1.f)
      .setCompareEnable(vk::False)
      .setCompareOp(vk::CompareOp::eAlways)
      .setMinLod(0.0f)
      .setMaxLod(mipmapped ? vk::LodClampNone : 0.0f);
  return texture;
}

hierro::StatusOr<std::unique_ptr<Texture>> TextureInternal::create_cubemap(
  GpuContext& gpu,
  TransferManager& transfer,
  DescriptorBackend& descriptors,
  const CubemapDesc& desc
) {
  auto texture = TextureInternal::create(gpu, transfer, descriptors);
  HIERRO_RETURN_IF_ERROR(initialize_cubemap(*texture, desc));
  return texture;
}

hierro::StatusOr<std::unique_ptr<Texture>>
Texture::load(Renderer& renderer, const std::filesystem::path& path, bool srgb) {
  return TextureInternal::load(
    RendererInternal::gpu(renderer),
    RendererInternal::transfer(renderer),
    RendererInternal::descriptors(renderer),
    path,
    srgb
  );
}

hierro::StatusOr<std::unique_ptr<Texture>>
Texture::load_memory(Renderer& renderer, std::span<const uint8_t> encoded_bytes, bool srgb) {
  return TextureInternal::load_memory(
    RendererInternal::gpu(renderer),
    RendererInternal::transfer(renderer),
    RendererInternal::descriptors(renderer),
    encoded_bytes,
    srgb
  );
}

hierro::StatusOr<std::unique_ptr<Texture>>
Texture::create(Renderer& renderer, const TextureDesc& desc, bool mipmapped) {
  return TextureInternal::create(
    RendererInternal::gpu(renderer),
    RendererInternal::transfer(renderer),
    RendererInternal::descriptors(renderer),
    desc,
    mipmapped
  );
}

hierro::StatusOr<std::unique_ptr<Texture>>
Texture::create_cubemap(Renderer& renderer, const CubemapDesc& desc) {
  return TextureInternal::create_cubemap(
    RendererInternal::gpu(renderer),
    RendererInternal::transfer(renderer),
    RendererInternal::descriptors(renderer),
    desc
  );
}

const TextureInfo& Texture::info() const {
  return this->impl_->info;
}

hierro::StatusOr<TextureHandles> Texture::handles() {
  auto& impl = *this->impl_;
  if (impl.cached_texture_handle != UINT32_MAX && impl.cached_sampler_handle != UINT32_MAX) {
    return TextureHandles { impl.cached_texture_handle, impl.cached_sampler_handle };
  }
  auto handles = impl.descriptors->alloc_texture(*this);
  if (handles.texture == UINT32_MAX || handles.sampler == UINT32_MAX) {
    return hierro::ResourceExhausted("descriptor slots exhausted");
  }
  impl.cached_texture_handle = handles.texture;
  impl.cached_sampler_handle = handles.sampler;
  return handles;
}

hierro::Status Texture::update_texture(std::span<const uint8_t> pixels) {
  auto& impl = *this->impl_;
  if (!impl.image || pixels.empty()) {
    return hierro::InvalidArgument("Texture::update_texture: empty image or pixel data");
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto expected_size,
    texture_data::data_size(impl.info.width, impl.info.height, impl.info.texel_bytes)
  );
  if (pixels.size() != expected_size) {
    return hierro::InvalidArgument("Texture::update_texture: pixel size does not match texture");
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto staging,
    impl.transfer->staging_buffer(expected_size, TransferManager::StagingPurpose::eUpload)
  );
  HIERRO_RETURN_IF_ERROR(staging.buffer->write(pixels.data(), pixels.size()));
  return impl.transfer->update_texture(*this, staging.buffer->buffer);
}

hierro::Status Texture::update_regions(std::span<const TextureRegionUpload> regions) {
  auto& impl = *this->impl_;
  if (regions.empty()) {
    return hierro::Ok();
  }
  if (!impl.image || !impl.transfer) {
    return hierro::InvalidArgument("Texture::update_regions: texture has no image");
  }
  bool has_area = false;
  for (const auto& region : regions) {
    has_area = has_area || (region.width != 0 && region.height != 0);
  }
  if (!has_area) {
    return hierro::Ok();
  }
  HIERRO_RETURN_IF_ERROR(texture_data::validate_region_uploads(
    impl.info.width,
    impl.info.height,
    impl.info.texel_bytes,
    regions
  ));
  return impl.transfer->update_texture_regions(*this, regions);
}

} // namespace hierro

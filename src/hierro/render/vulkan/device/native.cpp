#include "hierro/native/vulkan.hpp"
#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/vulkan/resource/image.hpp"
#include "hierro/render/vulkan/device/format.hpp"
#include "hierro/render/vulkan/graph/renderer_internal.hpp"
#include "hierro/render/vulkan/resource/texture_data.hpp"
#include "hierro/render/vulkan/device/gpu_context.hpp"
#include "hierro/render/vulkan/graph/frame_scheduler.hpp"
#include <algorithm>
#include <cstring>
#include <vector>

namespace hierro::native::vulkan {
namespace {
  vk::SamplerCreateInfo sampler_create_info(Sampler sampler) {
    (void)sampler;
    return vk::SamplerCreateInfo()
      .setMagFilter(vk::Filter::eLinear)
      .setMinFilter(vk::Filter::eLinear)
      .setMipmapMode(vk::SamplerMipmapMode::eNearest)
      .setAddressModeU(vk::SamplerAddressMode::eClampToEdge)
      .setAddressModeV(vk::SamplerAddressMode::eClampToEdge)
      .setAddressModeW(vk::SamplerAddressMode::eClampToEdge)
      .setCompareEnable(vk::False)
      .setCompareOp(vk::CompareOp::eAlways)
      .setMinLod(0.f)
      .setMaxLod(0.f);
  }

  hierro::StatusOr<std::unique_ptr<Texture>>
  make_external_texture(Renderer& renderer, const ExternalImageViewDesc& desc) {
    if (!desc.image || !desc.image_view || desc.extent.width == 0 || desc.extent.height == 0) {
      return hierro::InvalidArgument("external image requires image, view and non-zero extent");
    }
    auto& impl = RendererInternal::get(renderer);
    auto texture = TextureInternal::create(*impl.gpu, *impl.transfer, *impl.descriptors);
    vk::ImageViewCreateInfo view_info =
      vk::ImageViewCreateInfo()
        .setImage(desc.image)
        .setViewType(vk::ImageViewType::e2D)
        .setFormat(desc.format)
        .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
    HIERRO_ASSIGN_OR_RETURN(
      auto image,
      Image::borrow_external(*impl.gpu, desc.image, desc.image_view, view_info)
    );
    auto& texture_impl = TextureInternal::get(*texture);
    texture_impl.image = std::move(image);
    texture_impl.info = TextureInfo {
      desc.extent.width,
      desc.extent.height,
      from_vk(desc.format),
      texture_data::texel_size(desc.format).value_or(4),
    };
    texture_impl.sampler_info = sampler_create_info(desc.sampler);
    texture_impl.tracked_layout = desc.current_layout;
    return texture;
  }
} // namespace

vk::Device device(Renderer& renderer) {
  return *RendererInternal::gpu(renderer).device->device;
}
hierro::StatusOr<std::unique_ptr<Renderer>> init_headless(const NativeHeadlessDesc& desc) {
  GpuHeadlessDesc gpu_desc;
  gpu_desc.extent = desc.extent;
  gpu_desc.format = desc.format;
  gpu_desc.extra_instance_extensions = desc.extra_instance_extensions;
  gpu_desc.extra_device_extensions = desc.extra_device_extensions;
  gpu_desc.optional_device_extensions = desc.optional_device_extensions;
  gpu_desc.physical_device_selector = desc.physical_device_selector;
  return RendererInternal::init_headless(gpu_desc);
}

hierro::Status render_frame_to_external(
  Renderer& renderer,
  const ExternalRenderTargetDesc& target,
  const ExternalSyncDesc& sync
) {
  auto& resources = renderer.resources();
  std::vector<vk::ImageMemoryBarrier2> image_barriers;
  std::vector<vk::Image> seen_images;
  std::vector<Texture*> read_textures;
  for (const auto handle : sync.external_read_textures) {
    Texture* texture = resources.get(handle);
    if (!texture) {
      return hierro::NotFound("external_read_textures: texture handle is invalid");
    }
    auto& texture_impl = TextureInternal::get(*texture);
    if (!texture_impl.image || !texture_impl.image->image) {
      return hierro::InvalidArgument("external_read_textures: texture has no image");
    }
    if (std::find(read_textures.begin(), read_textures.end(), texture) == read_textures.end()) {
      read_textures.push_back(texture);
    }
    const vk::Image image = texture_impl.image->image;
    if (std::find(seen_images.begin(), seen_images.end(), image) != seen_images.end()) {
      continue;
    }
    seen_images.push_back(image);
    const uint32_t dst_queue_family = RendererInternal::gpu(renderer).device->queue_index;
    const bool transfer_queue =
      sync.external_read_src_queue_family != VK_QUEUE_FAMILY_IGNORED
      && sync.external_read_src_queue_family != dst_queue_family;
    if (texture_impl.tracked_layout == vk::ImageLayout::eShaderReadOnlyOptimal && !transfer_queue) {
      continue;
    }
    const bool from_undefined = texture_impl.tracked_layout == vk::ImageLayout::eUndefined;
    const vk::PipelineStageFlags2 src_stage = from_undefined
      ? vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eTopOfPipe)
      : vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eAllCommands);
    const vk::AccessFlags2 src_access = from_undefined
      ? vk::AccessFlags2 {}
      : vk::AccessFlags2(vk::AccessFlagBits2::eMemoryWrite);
    auto barrier =
      vk::ImageMemoryBarrier2()
        .setSrcStageMask(src_stage)
        .setSrcAccessMask(src_access)
        .setDstStageMask(
          vk::PipelineStageFlags2(
            vk::PipelineStageFlagBits2::eVertexShader
            | vk::PipelineStageFlagBits2::eFragmentShader
          )
        )
        .setDstAccessMask(vk::AccessFlagBits2::eShaderRead)
        .setOldLayout(texture_impl.tracked_layout)
        .setNewLayout(vk::ImageLayout::eShaderReadOnlyOptimal)
        .setImage(image)
        .setSubresourceRange(texture_impl.image->image_view_info.subresourceRange);
    if (transfer_queue) {
      barrier.setSrcQueueFamilyIndex(sync.external_read_src_queue_family)
        .setDstQueueFamilyIndex(dst_queue_family);
    }
    image_barriers.push_back(barrier);
  }

  const ExternalRenderTarget scheduler_target {
    target.image,
    target.image_view,
    target.format,
    target.extent,
    target.render_area,
    target.initial_layout,
    target.final_layout,
    target.foreign_queue_family,
    target.pre_render,
  };
  const ExternalRenderSync scheduler_sync {
    .wait_semaphores = sync.wait_semaphores,
    .signal_semaphores = sync.signal_semaphores,
    .wait_idle = sync.wait_idle,
    .pre_render = sync.pre_render,
    .image_barriers = image_barriers,
    .post_render = sync.post_render,
    .out_submit_serial = sync.out_submit_serial,
  };
  HIERRO_RETURN_IF_ERROR(
    RendererInternal::scheduler(renderer).render_frame_to_external(
      renderer.graph(),
      scheduler_target,
      scheduler_sync
    )
  );
  for (Texture* texture : read_textures) {
    TextureInternal::get(*texture).tracked_layout = vk::ImageLayout::eShaderReadOnlyOptimal;
  }
  return hierro::Ok();
}

hierro::Status immediate_submit(
  Renderer& renderer,
  const std::function<hierro::Status(vk::CommandBuffer)>& record
) {
  if (!record) {
    return hierro::InvalidArgument("immediate_submit: record callback is required");
  }
  auto& impl = RendererInternal::get(renderer);
  if (!impl.gpu || !impl.gpu->device || !*impl.gpu->device->device) {
    return hierro::NotInitialized("immediate_submit: renderer device is not initialized");
  }
  return impl.gpu->submit_immediate(
    [&record](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
      return record(*command_buffer);
    }
  );
}

std::optional<uint32_t>
find_memory_type(Renderer& renderer, uint32_t type_bits, vk::MemoryPropertyFlags required) {
  auto& impl = RendererInternal::get(renderer);
  if (!impl.gpu || !impl.gpu->device) {
    return std::nullopt;
  }
  const auto properties = impl.gpu->device->physical_device.getMemoryProperties();
  for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
    if (
      ((type_bits >> i) & 1u) != 0u
      && (properties.memoryTypes[i].propertyFlags & required) == required
    ) {
      return i;
    }
  }
  return std::nullopt;
}

hierro::Status readback_external_image(
  Renderer& renderer,
  const ExternalImageReadbackDesc& desc,
  std::span<uint8_t> dst,
  uint32_t dst_stride
) {
  if (desc.region.width == 0 || desc.region.height == 0) {
    return hierro::Ok();
  }
  if (!desc.image) {
    return hierro::InvalidArgument("readback_external_image: image is null");
  }
  if (desc.region.x < 0 || desc.region.y < 0) {
    return hierro::InvalidArgument("readback_external_image: region origin must be non-negative");
  }
  const auto texel_bytes = texture_data::texel_size(desc.format);
  if (!texel_bytes) {
    return hierro::InvalidArgument("readback_external_image: unsupported image format");
  }
  const uint64_t row_bytes = uint64_t(desc.region.width) * *texel_bytes;
  const uint64_t stride = dst_stride == 0 ? row_bytes : uint64_t(dst_stride);
  if (stride < row_bytes) {
    return hierro::InvalidArgument(
      "readback_external_image: dst_stride is smaller than one row of texels"
    );
  }
  const uint64_t required = uint64_t(desc.region.height - 1) * stride + row_bytes;
  if (uint64_t(dst.size()) < required) {
    return hierro::InvalidArgument("readback_external_image: destination buffer is too small");
  }
  auto& impl = RendererInternal::get(renderer);
  if (!impl.gpu || !impl.gpu->device) {
    return hierro::NotInitialized("readback_external_image: renderer device is not initialized");
  }
  const vk::DeviceSize staging_size =
    vk::DeviceSize(row_bytes) * vk::DeviceSize(desc.region.height);
  HIERRO_ASSIGN_OR_RETURN(
    auto staging,
    BufferInternal::init(
      *impl.gpu,
      vk::BufferCreateInfo()
        .setSize(staging_size)
        .setUsage(vk::BufferUsageFlagBits::eTransferDst),
      BufferInternal::HostAccess::eRandom
    )
  );

  const uint32_t queue_family = impl.gpu->device->queue_index;
  const bool foreign = desc.foreign_queue_family != VK_QUEUE_FAMILY_IGNORED
    && desc.foreign_queue_family != queue_family;
  const uint32_t src_queue = foreign ? desc.foreign_queue_family : VK_QUEUE_FAMILY_IGNORED;
  const uint32_t dst_queue = foreign ? queue_family : VK_QUEUE_FAMILY_IGNORED;
  const vk::ImageSubresourceRange range(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1);

  const bool transition_in = desc.current_layout != vk::ImageLayout::eTransferSrcOptimal || foreign;
  vk::ImageMemoryBarrier2 enter_barrier;
  if (transition_in) {
    const bool from_undefined = desc.current_layout == vk::ImageLayout::eUndefined;
    enter_barrier =
      vk::ImageMemoryBarrier2()
        .setSrcStageMask(
          from_undefined ? vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eTopOfPipe)
                         : vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eAllCommands)
        )
        .setSrcAccessMask(
          from_undefined ? vk::AccessFlags2 {} : vk::AccessFlags2(vk::AccessFlagBits2::eMemoryWrite)
        )
        .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
        .setDstAccessMask(vk::AccessFlagBits2::eTransferRead)
        .setOldLayout(desc.current_layout)
        .setNewLayout(vk::ImageLayout::eTransferSrcOptimal)
        .setSrcQueueFamilyIndex(src_queue)
        .setDstQueueFamilyIndex(dst_queue)
        .setImage(desc.image)
        .setSubresourceRange(range);
  }

  const bool transition_out = desc.final_layout != vk::ImageLayout::eTransferSrcOptimal || foreign;
  vk::ImageMemoryBarrier2 leave_barrier;
  if (transition_out) {
    leave_barrier =
      vk::ImageMemoryBarrier2()
        .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
        .setSrcAccessMask(vk::AccessFlagBits2::eTransferRead)
        .setDstStageMask(vk::PipelineStageFlagBits2::eAllCommands)
        .setDstAccessMask(vk::AccessFlagBits2::eMemoryRead)
        .setOldLayout(vk::ImageLayout::eTransferSrcOptimal)
        .setNewLayout(desc.final_layout)
        .setSrcQueueFamilyIndex(dst_queue)
        .setDstQueueFamilyIndex(src_queue)
        .setImage(desc.image)
        .setSubresourceRange(range);
  }

  const vk::BufferImageCopy copy_region =
    vk::BufferImageCopy()
      .setBufferOffset(0)
      .setBufferRowLength(0)
      .setBufferImageHeight(0)
      .setImageSubresource(vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor, 0, 0, 1))
      .setImageOffset(vk::Offset3D(desc.region.x, desc.region.y, 0))
      .setImageExtent(
        vk::Extent3D(desc.region.width, desc.region.height, 1)
      );
  const vk::MemoryBarrier2 host_barrier =
    vk::MemoryBarrier2()
      .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
      .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
      .setDstAccessMask(vk::AccessFlagBits2::eHostRead);

  HIERRO_RETURN_IF_ERROR(immediate_submit(
    renderer,
    [&](vk::CommandBuffer command_buffer) -> hierro::Status {
      if (transition_in) {
        const std::array<vk::ImageMemoryBarrier2, 1> barriers { enter_barrier };
        command_buffer.pipelineBarrier2(
          vk::DependencyInfo().setImageMemoryBarriers(barriers)
        );
      }
      command_buffer.copyImageToBuffer(
        desc.image,
        vk::ImageLayout::eTransferSrcOptimal,
        staging->buffer,
        copy_region
      );
      const std::array<vk::MemoryBarrier2, 1> host_barriers { host_barrier };
      command_buffer.pipelineBarrier2(
        vk::DependencyInfo().setMemoryBarriers(host_barriers)
      );
      if (transition_out) {
        const std::array<vk::ImageMemoryBarrier2, 1> barriers { leave_barrier };
        command_buffer.pipelineBarrier2(
          vk::DependencyInfo().setImageMemoryBarriers(barriers)
        );
      }
      return hierro::Ok();
    }
  ));
  HIERRO_RETURN_IF_ERROR(staging->invalidate());
  const auto mapped = staging->mapped();
  if (mapped.size() < static_cast<size_t>(staging_size)) {
    return hierro::Internal("readback_external_image: staging buffer is smaller than the copy");
  }
  for (uint32_t row = 0; row < desc.region.height; ++row) {
    std::memcpy(
      dst.data() + size_t(row) * size_t(stride),
      mapped.data() + size_t(row) * size_t(row_bytes),
      size_t(row_bytes)
    );
  }
  return hierro::Ok();
}

vk::Instance instance(Renderer& renderer) {
  return *RendererInternal::gpu(renderer).instance->instance;
}

vk::Queue queue(Renderer& renderer) {
  return *RendererInternal::gpu(renderer).device->queue;
}

bool has_device_extension(Renderer& renderer, std::string_view extension_name) {
  const auto* device = RendererInternal::gpu(renderer).device.get();
  return device && device->has_extension(extension_name);
}


vk::PhysicalDevice physical_device(Renderer& renderer) {
  return *RendererInternal::gpu(renderer).device->physical_device;
}

uint32_t queue_family_index(Renderer& renderer) {
  return RendererInternal::gpu(renderer).device->queue_index;
}

bool ray_query_enabled(Renderer& renderer) {
  return RendererInternal::gpu(renderer).device->ray_query_enabled;
}

hierro::StatusOr<TextureHandle> import_external_image(
  Renderer& renderer,
  ResourceManager& resources,
  std::string_view name,
  const ExternalImageViewDesc& desc
) {
  if (resources.find_texture(name)) {
    return hierro::InvalidArgument("external image name is already registered");
  }
  HIERRO_ASSIGN_OR_RETURN(auto texture, make_external_texture(renderer, desc));
  return resources.add_texture(name, std::move(texture));
}

hierro::Status update_external_image(
  Renderer& renderer,
  ResourceManager& resources,
  TextureHandle handle,
  const ExternalImageViewDesc& desc
) {
  auto* texture = resources.get(handle);
  if (!texture) {
    return hierro::NotFound("external image handle is invalid");
  }
  HIERRO_ASSIGN_OR_RETURN(auto replacement, make_external_texture(renderer, desc));
  auto& target = TextureInternal::get(*texture);
  auto& replacement_impl = TextureInternal::get(*replacement);
  if (target.cached_texture_handle != UINT32_MAX) {
    auto& descriptors = RendererInternal::descriptors(renderer);
    HIERRO_RETURN_IF_ERROR(
      descriptors.update_image(target.cached_texture_handle, *replacement_impl.image)
    );
  }
  auto old_image = std::move(target.image);
  target.image = std::move(replacement_impl.image);
  target.info = replacement_impl.info;
  target.sampler_info = replacement_impl.sampler_info;
  target.tracked_layout = replacement_impl.tracked_layout;
  if (old_image) {
    auto& scheduler = RendererInternal::scheduler(renderer);
    scheduler.defer_release_at(
      scheduler.next_submit_serial(),
      [image = std::move(old_image)]() mutable { image.reset(); }
    );
  }
  return hierro::Ok();
}

hierro::Status unregister_external_image(ResourceManager& resources, TextureHandle handle) {
  return resources.destroy(handle);
}

hierro::Status set_external_image_layout(
  ResourceManager& resources,
  TextureHandle handle,
  vk::ImageLayout layout
) {
  auto* texture = resources.get(handle);
  if (!texture) {
    return hierro::NotFound("external image handle is invalid");
  }
  TextureInternal::get(*texture).tracked_layout = layout;
  return hierro::Ok();
}

void defer_destroy_semaphores(
  Renderer& renderer,
  uint64_t serial,
  std::vector<vk::Semaphore> semaphores
) {
  if (semaphores.empty()) {
    return;
  }
  const vk::Device vk_device = *RendererInternal::gpu(renderer).device->device;
  RendererInternal::scheduler(renderer).defer_release_at(
    serial,
    [vk_device, list = std::move(semaphores)]() mutable {
      for (auto semaphore : list) {
        if (semaphore) {
          vk_device.destroySemaphore(semaphore);
        }
      }
    }
  );
}

vk::CommandBuffer command_buffer(RenderContext& context) {
  return **RenderContextInternal::get(context).cmd;
}

hierro::StatusOr<vk::ImageView> image_view(RenderContext& context, ImageId id) {
  HIERRO_ASSIGN_OR_RETURN(auto* image, RenderContextInternal::get_image(context, id));
  return image->view_handle();
}

vk::Buffer buffer(const Buffer& bufferHandle) {
  return BufferInternalAccess::get(bufferHandle).buffer->buffer;
}

hierro::StatusOr<vk::raii::ShaderModule>
create_shader_module(Renderer& renderer, const std::vector<char>& code) {
  return RendererInternal::create_shader_module(renderer, code);
}

  vk::AccelerationStructureKHR
  acceleration_structure_handle(const AccelerationStructure& acceleration_structure) {
    return hierro::acceleration_structure_handle(acceleration_structure);
  }
} // namespace hierro::native::vulkan

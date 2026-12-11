#include "hierro/native/vulkan.hpp"
#include "hierro/render/vulkan/vulkan_internal.hpp"
#include "hierro/render/vulkan/image.hpp"
#include "hierro/render/vulkan/format.hpp"
#include "hierro/render/vulkan/renderer_internal.hpp"
#include "hierro/render/vulkan/texture_data.hpp"
#include "hierro/render/vulkan/gpu_context.hpp"
#include "hierro/render/vulkan/frame_scheduler.hpp"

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
    sync.wait_semaphores,
    sync.signal_semaphores,
    sync.wait_idle,
    sync.pre_render,
  };
  return RendererInternal::scheduler(renderer).render_frame_to_external(
    renderer.graph(),
    scheduler_target,
    scheduler_sync
  );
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
  target.image = std::move(replacement_impl.image);
  target.info = replacement_impl.info;
  target.sampler_info = replacement_impl.sampler_info;
  return hierro::Ok();
}

hierro::Status unregister_external_image(ResourceManager& resources, TextureHandle handle) {
  return resources.destroy(handle);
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

} // namespace hierro::native::vulkan

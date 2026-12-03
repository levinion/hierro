#include "hierro/native/vulkan.hpp"
#include "backend/vulkan/buffer_internal.hpp"
#include "backend/vulkan/context_internal.hpp"
#include "backend/vulkan/image.hpp"
#include "backend/vulkan/renderer_internal.hpp"

namespace hierro::native::vulkan {

vk::Device device(Renderer& renderer) {
  return *RendererInternal::gpu(renderer).device->device;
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

vk::CommandBuffer command_buffer(RenderContext& context) {
  return **RenderContextInternal::get(context).cmd;
}

hierro::StatusOr<vk::ImageView> image_view(RenderContext& context, ImageId id) {
  ASSIGN_OR_RETURN(auto* image, RenderContextInternal::get_image(context, id));
  return *image->image_view;
}

vk::Buffer buffer(const Buffer& bufferHandle) {
  return BufferInternalAccess::get(bufferHandle).buffer->buffer;
}

hierro::StatusOr<vk::raii::ShaderModule>
create_shader_module(Renderer& renderer, const std::vector<char>& code) {
  return RendererInternal::create_shader_module(renderer, code);
}

} // namespace hierro::native::vulkan

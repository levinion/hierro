#include "hierro/renderer/context.hpp"
#include "hierro/renderer/renderer.hpp"
#include <string>
#include "hierro/renderer/pipeline.hpp"
#include "hierro/status.hpp"

namespace hierro {

void push_data(Renderer& renderer, vk::raii::CommandBuffer& cmd, const void* data, size_t size) {
  renderer.push_data(cmd, data, size);
}

RenderContext::RenderContext(
  vk::raii::CommandBuffer& cmd_,
  Renderer& renderer_,
  hierro::Extent2D extent_,
  std::unordered_map<ImageId, Image*>& images_
) :
  cmd(cmd_),
  renderer(renderer_),
  extent(extent_),
  images(images_) {}

hierro::Status RenderContext::bind_pipeline(Pipeline* p) {
  if (!p) {
    return hierro::InvalidArgument("bind_pipeline: null pipeline");
  }
  if (*p->pipeline == VK_NULL_HANDLE) {
    return hierro::NotInitialized("bind_pipeline: pipeline handle is null");
  }
  auto bind_point =
    p->is_compute ? vk::PipelineBindPoint::eCompute : vk::PipelineBindPoint::eGraphics;
  this->cmd.bindPipeline(bind_point, p->pipeline);
  if (this->renderer.device->binding_model == BindingModel::eBindlessSet) {
    this->renderer.descriptor_heap->bind(this->cmd, bind_point);
  }
  return hierro::Ok();
}

hierro::StatusOr<Image*> RenderContext::get_image(ImageId id) {
  auto it = this->images.find(id);
  if (it != this->images.end()) {
    return it->second;
  }
  return hierro::NotFound("cannot find " + this->renderer.graph().describe(id));
}

hierro::StatusOr<GpuAddress>
RenderContext::upload_transient(const void* data, size_t size, size_t align) {
  return this->renderer.alloc_transient(data, size, align);
}

hierro::StatusOr<SampledImage> RenderContext::sampled(ImageId id) {
  return this->renderer.sampled(id);
}

hierro::StatusOr<uint32_t> RenderContext::storage(ImageId id) {
  return this->renderer.storage(id);
}

hierro::StatusOr<uint32_t> RenderContext::sampler(Sampler preset) {
  return this->renderer.get_sampler(preset);
}

void RenderContext::draw(
  uint32_t vertex_count,
  uint32_t instance_count,
  uint32_t first_vertex,
  uint32_t first_instance
) {
  this->cmd.draw(vertex_count, instance_count, first_vertex, first_instance);
}

void RenderContext::dispatch(uint32_t x, uint32_t y, uint32_t z) {
  this->cmd.dispatch(x, y, z);
}

hierro::Status
RenderContext::dispatch_2d(uint32_t width, uint32_t height, uint32_t local_x, uint32_t local_y) {
  if (local_x == 0 || local_y == 0) {
    return hierro::InvalidArgument("dispatch_2d: local size must be non-zero");
  }
  this->dispatch((width + local_x - 1) / local_x, (height + local_y - 1) / local_y, 1);
  return hierro::Ok();
}

} // namespace hierro

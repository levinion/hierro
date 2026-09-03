#include "hierro/renderer/context.hpp"
#include "hierro/renderer/renderer.hpp"
#include <spdlog/spdlog.h>
#include "hierro/renderer/pipeline.hpp"
#include "hierro/status.hpp"

namespace hierro {

RenderContext::RenderContext(
  vk::raii::CommandBuffer& cmd_,
  Renderer* renderer_,
  Pass* pass_,
  vk::Extent2D extent_,
  std::unordered_map<ImageId, Image*>& images_
) :
  cmd(cmd_),
  renderer(renderer_),
  pass(pass_),
  extent(extent_),
  images(images_) {}

absl::Status RenderContext::bind_pipeline(Pipeline* p) {
  if (!p) {
    return absl::InvalidArgumentError("bind_pipeline: null pipeline");
  }
  if (*p->pipeline == VK_NULL_HANDLE) {
    return absl::InternalError("bind_pipeline: pipeline handle is null");
  }
  this->cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, p->pipeline);
  return absl::OkStatus();
}

absl::StatusOr<Image*> RenderContext::get_image(ImageId id) {
  auto it = this->images.find(id);
  if (it != this->images.end()) {
    return it->second;
  }
  return absl::InternalError(
    "cannot find image by id: " + std::to_string(id.id)
  );
}

GpuAddress
RenderContext::upload_transient(const void* data, size_t size, size_t align) {
  return this->renderer->alloc_transient(data, size, align);
}

uint32_t RenderContext::get_texture(ImageId id) {
  auto it = this->renderer->image_desc_cache.find(id);
  if (it != this->renderer->image_desc_cache.end()) {
    return it->second;
  }
  auto res = this->get_image(id);
  if (!res.ok()) {
    return UINT32_MAX;
  }
  auto* img = *res;
  uint32_t idx =
    this->renderer->descriptor_heap->alloc_image(img->image_view_info);
  if (idx == UINT32_MAX) {
    return UINT32_MAX;
  }
  this->renderer->image_desc_cache[id] = idx;
  return idx;
}

void RenderContext::draw(
  uint32_t vertex_count,
  uint32_t instance_count,
  uint32_t first_vertex,
  uint32_t first_instance
) {
  this->cmd.draw(vertex_count, instance_count, first_vertex, first_instance);
}

} // namespace hierro

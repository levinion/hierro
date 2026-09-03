#pragma once

#include <unordered_map>
#include <memory>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/renderer/image.hpp"
#include "hierro/renderer/resource_manager.hpp"
#include "hierro/types.hpp"

namespace hierro {

class Renderer;
class Pipeline;
class Pass;

// Per-pass context: frame image table + cmd setup, transient alloc, descriptors.
class RenderContext {
public:
  RenderContext(
    vk::raii::CommandBuffer& cmd_,
    Renderer* renderer_,
    Pass* pass_,
    vk::Extent2D extent_,
    std::unordered_map<ImageId, Image*>& images_
  );

  vk::raii::CommandBuffer& cmd;
  Renderer* renderer;
  Pass* pass;
  vk::Extent2D extent;
  std::unordered_map<ImageId, Image*>& images;

  absl::Status bind_pipeline(Pipeline* p);

  template<typename T>
  void push_data(const T& data) {
    this->cmd.pushDataEXT(vk::PushDataInfoEXT().setData({ &data, sizeof(T) }));
  }

  float aspect_ratio() const {
    return this->extent.height == 0 ? 1.f
                              : float(this->extent.width) / float(this->extent.height);
  }

  absl::StatusOr<Image*> get_image(ImageId id);

  GpuAddress upload_transient(const void* data, size_t size, size_t align = 16);

  template<typename T>
  GpuAddress upload_transient(const T& data) {
    return this->upload_transient(&data, sizeof(T), alignof(T));
  }

  uint32_t get_texture(ImageId id);

  void draw(
    uint32_t vertex_count,
    uint32_t instance_count = 1,
    uint32_t first_vertex = 0,
    uint32_t first_instance = 0
  );
};

} // namespace hierro

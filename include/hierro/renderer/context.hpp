#pragma once

#include <unordered_map>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/renderer/image.hpp"
#include "hierro/renderer/resource_id.hpp"
#include "hierro/types.hpp"

namespace hierro {

class Renderer;
class Pipeline;

// Out-of-line bridge so this header can keep Renderer incomplete while
// RenderContext::push_data() remains a cheap inline template.
void push_data(Renderer& renderer, vk::raii::CommandBuffer& cmd, const void* data, size_t size);

class RenderContext {
public:
  RenderContext(
    vk::raii::CommandBuffer& cmd_,
    Renderer& renderer_,
    hierro::Extent2D extent_,
    std::unordered_map<ImageId, Image*>& images_
  );

  vk::raii::CommandBuffer& cmd;
  Renderer& renderer;
  hierro::Extent2D extent;
  std::unordered_map<ImageId, Image*>& images;

  hierro::Status bind_pipeline(Pipeline* p);

  template<typename T>
  void push_data(const T& data) {
    static_assert(sizeof(T) <= 128, "push data exceeds 128-byte Vulkan minimum limit");
    hierro::push_data(this->renderer, this->cmd, &data, sizeof(T));
  }

  float aspect_ratio() const {
    return this->extent.height == 0 ? 1.f : float(this->extent.width) / float(this->extent.height);
  }

  hierro::StatusOr<Image*> get_image(ImageId id);

  hierro::StatusOr<GpuAddress> upload_transient(const void* data, size_t size, size_t align = 16);

  template<typename T>
  hierro::StatusOr<GpuAddress> upload_transient(const T& data) {
    return this->upload_transient(&data, sizeof(T), alignof(T));
  }

  hierro::StatusOr<SampledImage> sampled(ImageId id);
  hierro::StatusOr<uint32_t> storage(ImageId id);
  hierro::StatusOr<uint32_t> sampler(Sampler preset);

  void draw(
    uint32_t vertex_count,
    uint32_t instance_count = 1,
    uint32_t first_vertex = 0,
    uint32_t first_instance = 0
  );

  // Ceil-divides groups; rejects zero local size.
  void dispatch(uint32_t x, uint32_t y = 1, uint32_t z = 1);
  hierro::Status dispatch_2d(uint32_t width, uint32_t height, uint32_t local_x, uint32_t local_y);
};

} // namespace hierro

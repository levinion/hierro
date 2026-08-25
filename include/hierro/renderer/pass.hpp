#pragma once

#include <string>
#include <vector>
#include <optional>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/renderer/context.hpp"
#include "hierro/renderer/resource_manager.hpp"
#include <absl/status/statusor.h>

namespace hierro {

class Barriers {
public:
  std::vector<std::pair<ImageId, vk::ImageMemoryBarrier2>> image_barriers;
  std::vector<std::pair<BufferId, vk::BufferMemoryBarrier2>> buffer_barriers;

  inline void reset() {
    this->image_barriers.clear();
    this->buffer_barriers.clear();
  }
};

class Pass {
public:
  std::string name;

  Pass(std::string& name);

  static std::unique_ptr<Pass> init(std::string& name);

  template<typename... T>
    requires(... && std::is_same_v<T, ImageId>)
  Pass* read(T... id) {
    (image_reads.push_back(id), ...);
    return this;
  }

  template<typename... T>
    requires(... && std::is_same_v<T, ImageId>)
  Pass* write(T... id) {
    (image_writes.push_back(id), ...);
    return this;
  }

  template<typename... T>
    requires(... && std::is_same_v<T, BufferId>)
  Pass* read_buffer(T... id) {
    (buffer_reads.push_back(id), ...);
    return this;
  }

  template<typename... T>
    requires(... && std::is_same_v<T, BufferId>)
  Pass* write_buffer(T... id) {
    (buffer_writes.push_back(id), ...);
    return this;
  }

  Pass& execute(
    std::function<
      absl::Status(vk::raii::CommandBuffer& command_buffer, Context* ctx)>&&
      callback
  );

  Pass* clear_color(vk::ClearColorValue c);
  Pass* clear_depth(float depth, uint32_t stencil = 0);
  absl::StatusOr<vk::RenderingInfo>
  build_rendering_info(Context* ctx, vk::Extent2D extent) const;

private:
  friend class RenderGraph;

  Barriers barriers;
  std::vector<ImageId> image_reads;
  std::vector<ImageId> image_writes;
  std::vector<BufferId> buffer_reads;
  std::vector<BufferId> buffer_writes;
  std::optional<vk::ClearColorValue> clear_color_;
  std::optional<vk::ClearDepthStencilValue> clear_depth_;
  mutable std::vector<vk::RenderingAttachmentInfo> _color_infos;
  mutable std::optional<vk::RenderingAttachmentInfo> _depth_info;
  std::function<
    absl::Status(vk::raii::CommandBuffer& command_buffer, Context* ctx)>
    callback;
};

} // namespace hierro

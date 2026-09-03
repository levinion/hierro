#pragma once

#include <string>
#include <vector>
#include <optional>
#include <functional>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/renderer/context.hpp"
#include "hierro/renderer/resource_manager.hpp"
#include <absl/status/statusor.h>

namespace hierro {

class Pass {
public:
  std::string name;
  explicit Pass(std::string name_) : name(std::move(name_)) {}
  static std::unique_ptr<Pass> init(std::string name) {
    return std::make_unique<Pass>(std::move(name));
  }

  template<typename... T>
    requires(... && std::is_same_v<T, ImageId>)
  Pass& read(T... id) {
    (this->image_reads.push_back(id), ...);
    return *this;
  }

  template<typename... T>
    requires(... && std::is_same_v<T, ImageId>)
  Pass& write(T... id) {
    (this->image_writes.push_back(id), ...);
    return *this;
  }

  Pass& clear_color(float r, float g, float b, float a);
  Pass& clear_depth(float depth, uint32_t stencil = 0);

  Pass& on_execute(std::function<absl::Status(RenderContext&)> cb);

  absl::StatusOr<vk::RenderingInfo> build_rendering_info(RenderContext& ctx);

  // derives a pipeline from this pass's attachments (cached); execute
  // auto-binds it before on_execute. Must be called after write()/read().
  absl::Status attach_pipeline(const std::string& shader);

  Pipeline* pipeline = nullptr;

private:
  friend class RenderGraph;
  friend class RenderContext;
  friend class Renderer;
  Renderer* renderer = nullptr;
  std::vector<std::pair<ImageId, vk::ImageMemoryBarrier2>> image_barriers;
  std::vector<ImageId> image_reads;
  std::vector<ImageId> image_writes;
  std::optional<vk::ClearColorValue> clear_color_value;
  std::optional<vk::ClearDepthStencilValue> clear_depth_value;
  std::vector<vk::RenderingAttachmentInfo> color_infos;
  std::optional<vk::RenderingAttachmentInfo> depth_info;
  std::function<absl::Status(RenderContext&)> ctx_callback;
};

} // namespace hierro

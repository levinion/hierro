#pragma once

#include <string>
#include <vector>
#include <optional>
#include <functional>
#include <filesystem>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/renderer/context.hpp"
#include "hierro/renderer/resource_id.hpp"
#include "hierro/status.hpp"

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
    (this->image_reads_.push_back(id), ...);
    return *this;
  }

  template<typename... T>
    requires(... && std::is_same_v<T, ImageId>)
  Pass& write(T... id) {
    (this->image_writes_.push_back(id), ...);
    return *this;
  }

  // Presentation image; equivalent to write(SWAPCHAIN_ID) but keeps the
  // reserved id out of call sites.
  Pass& write_swapchain() {
    this->image_writes_.push_back(SWAPCHAIN_ID);
    return *this;
  }

  Pass& read_swapchain() {
    this->image_reads_.push_back(SWAPCHAIN_ID);
    return *this;
  }

  Pass& clear_color(float r, float g, float b, float a);
  Pass& clear_depth(float depth, uint32_t stencil = 0);

  // Load previous contents instead of clearing (temporal history).
  // First use still clears; the swapchain target always clears.
  Pass& preserve() {
    this->preserve_ = true;
    return *this;
  }

  Pass& on_execute(std::function<hierro::Status(RenderContext&)> cb);

  hierro::StatusOr<vk::RenderingInfo> build_rendering_info(RenderContext& ctx);

  // Cached; must be called after write()/read(). Auto-bound before on_execute.
  hierro::Status attach_pipeline(const std::filesystem::path& shader);
  // compMain entry; images touched must still be declared, never the swapchain target.
  hierro::Status attach_compute_pipeline(const std::filesystem::path& shader);

  Pipeline* pipeline = nullptr;

private:
  friend class RenderGraph;
  friend class RenderContext;
  friend class Renderer;
  Renderer* renderer_ = nullptr;
  bool is_compute_ = false;
  bool preserve_ = false;
  std::vector<std::pair<ImageId, vk::ImageMemoryBarrier2>> image_barriers_;
  std::vector<ImageId> image_reads_;
  std::vector<ImageId> image_writes_;
  std::optional<vk::ClearColorValue> clear_color_value_;
  std::optional<vk::ClearDepthStencilValue> clear_depth_value_;
  std::vector<vk::RenderingAttachmentInfo> color_infos_;
  std::optional<vk::RenderingAttachmentInfo> depth_info_;
  std::function<hierro::Status(RenderContext&)> ctx_callback_;
};

} // namespace hierro

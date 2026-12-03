#pragma once

#include <string>
#include <vector>
#include <optional>
#include <functional>
#include <unordered_set>
#include <filesystem>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/renderer/context.hpp"
#include "hierro/renderer/pipeline.hpp"
#include "hierro/renderer/resource_id.hpp"
#include "hierro/status.hpp"

namespace hierro {

class Pass {
public:
  std::string name;

  explicit Pass(std::string name_) : name(std::move(name_)) {}

  template<typename... T>
    requires(... && std::is_same_v<T, ImageId>)
  Pass& read(T... id) {
    (this->image_reads_.push_back(id), ...);
    this->invalidate_graph();
    return *this;
  }

  template<typename... T>
    requires(... && std::is_same_v<T, ImageId>)
  Pass& write(T... id) {
    (this->image_writes_.push_back(id), ...);
    this->invalidate_graph();
    return *this;
  }

  Pass& write_swapchain() {
    this->image_writes_.push_back(SWAPCHAIN_ID);
    this->invalidate_graph();
    return *this;
  }

  Pass& clear_color(float r, float g, float b, float a);
  Pass& clear_depth(float depth, uint32_t stencil = 0);

  // Load initialized targets; first use and swapchain still clear.
  Pass& preserve() {
    this->preserve_ = true;
    return *this;
  }

  Pass& on_execute(std::function<hierro::Status(RenderContext&)> cb);

  // Callback-only compute pass for callers that bind a custom/native pipeline.
  Pass& compute() {
    this->is_compute_ = true;
    return *this;
  }

  // Explicit order, including forward-declared producers. Rejects foreign
  // passes and cycles before recording.
  Pass& after(Pass& dependency) {
    this->dependencies_.push_back(&dependency);
    this->invalidate_graph();
    return *this;
  }

  // Cached; must be called after write()/read(). Auto-bound before on_execute.
  hierro::Status
  attach_pipeline(const std::filesystem::path& shader, GraphicsPipelineState state = {});
  // Default entry is compMain; declare accessed images with read()/write().
  hierro::Status
  attach_compute_pipeline(const std::filesystem::path& shader, std::string entry = "compMain");

  Pipeline* pipeline = nullptr;

private:
  friend class RenderGraph;
  friend class RenderContext;
  friend class Renderer;
  Renderer* renderer_ = nullptr;
  void invalidate_graph();
  bool is_compute_ = false;
  bool preserve_ = false;
  std::vector<ImageId> image_reads_;
  std::vector<ImageId> image_writes_;
  std::vector<Pass*> dependencies_;
  std::optional<vk::ClearColorValue> clear_color_value_;
  std::optional<vk::ClearDepthStencilValue> clear_depth_value_;
  std::vector<vk::RenderingAttachmentInfo> color_infos_;
  std::optional<vk::RenderingAttachmentInfo> depth_info_;
  std::function<hierro::Status(RenderContext&)> ctx_callback_;

  hierro::StatusOr<vk::RenderingInfo> build_rendering_info(
    RenderContext& ctx,
    hierro::Extent2D pass_extent,
    const std::unordered_set<ImageId>& initialized
  );
};

} // namespace hierro

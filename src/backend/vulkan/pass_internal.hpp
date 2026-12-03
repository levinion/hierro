#pragma once

#include "hierro/renderer/pass.hpp"
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <functional>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hierro {

class RenderContext;
class Renderer;

struct Pass::Impl {
  Renderer* renderer = nullptr;
  bool is_compute = false;
  bool preserve = false;
  bool enabled = true;
  std::vector<ImageId> image_reads;
  std::vector<ImageId> image_writes;
  std::vector<BufferId> buffer_reads;
  std::vector<BufferId> buffer_writes;
  std::unordered_map<ImageId, ColorAttachment> color_attachments;
  std::unordered_map<ImageId, DepthAttachment> depth_attachments;
  std::vector<Pass*> dependencies;
  std::optional<vk::ClearColorValue> clear_color_value;
  std::optional<vk::ClearDepthStencilValue> clear_depth_value;
  std::vector<vk::RenderingAttachmentInfo> color_infos;
  std::optional<vk::RenderingAttachmentInfo> depth_info;
  std::function<hierro::Status(RenderContext&)> ctx_callback;

  hierro::StatusOr<vk::RenderingInfo> build_rendering_info(
    RenderContext& ctx,
    hierro::Extent2D pass_extent,
    const std::unordered_set<ImageId>& initialized
  );
};

struct PassInternal {
  static Pass::Impl& get(Pass& pass);
  static const Pass::Impl& get(const Pass& pass);
};

} // namespace hierro

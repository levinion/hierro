#include "hierro/renderer/pass.hpp"
#include "hierro/renderer/format.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"

namespace hierro {



absl::Status Pass::attach_pipeline(const std::string& shader) {
  if (!this->renderer) {
    return absl::InternalError(
      "attach_pipeline: pass '" + this->name + "' has no renderer"
    );
  }
  return this->renderer->create_pipeline(*this, shader).status();
}

Pass& Pass::on_execute(std::function<absl::Status(RenderContext&)> cb) {
  this->ctx_callback = std::move(cb);
  return *this;
}

Pass& Pass::clear_color(float r, float g, float b, float a) {
  this->clear_color_value = vk::ClearColorValue(std::array<float, 4> { r, g, b, a });
  return *this;
}

Pass& Pass::clear_depth(float depth, uint32_t stencil) {
  this->clear_depth_value = vk::ClearDepthStencilValue(depth, stencil);
  return *this;
}

absl::StatusOr<vk::RenderingInfo>
Pass::build_rendering_info(RenderContext& ctx) {
  vk::Extent2D extent = ctx.extent;
  this->color_infos.clear();
  this->depth_info.reset();
  ImageId depth_id = INVALID_IMAGE_ID;
  bool has_depth = false;
  std::vector<ImageId> color_ids;
  bool has_swap = false;
  for (auto id : this->image_writes) {
    if (id == SWAPCHAIN_ID) {
      has_swap = true;
      continue;
    }
    auto r = ctx.get_image(id);
    if (!r.ok())
      continue;
    auto fmt = (*r)->image_view_info.format;
    if (is_depth_vk_format(fmt)) {
      has_depth = true;
      depth_id = id;
    } else {
      color_ids.push_back(id);
    }
  }
  bool is_msaa = false;
  if (!color_ids.empty() && has_swap) {
    auto r = ctx.get_image(color_ids[0]);
    if (r.ok()) {
      is_msaa = (*r)->samples != vk::SampleCountFlagBits::e1;
    }
    if (is_msaa && color_ids.size() > 1) {
      return absl::UnimplementedError(
        "MSAA resolve only supports a single color target + swapchain"
      );
    }
  }
  ImageId color_id = INVALID_IMAGE_ID;
  bool has_color = !color_ids.empty();
  if (has_color) {
    color_id = color_ids[0];
  }
  for (auto id : this->image_writes) {
    if (id == SWAPCHAIN_ID && is_msaa)
      continue;
    if (has_depth && id == depth_id)
      continue;
    bool is_depth_fmt = false;
    if (id != SWAPCHAIN_ID) {
      auto r = ctx.get_image(id);
      if (r.ok()) {
        is_depth_fmt = is_depth_vk_format((*r)->image_view_info.format);
      }
    }
    if (is_depth_fmt)
      continue;
    ASSIGN_OR_RETURN(auto img, ctx.get_image(id));
    vk::ClearValue cv;
    if (this->clear_color_value)
      cv.setColor(*this->clear_color_value);
    if (is_msaa && id == color_id) {
      ASSIGN_OR_RETURN(auto sw, ctx.get_image(SWAPCHAIN_ID));
      this->color_infos.push_back(
        vk::RenderingAttachmentInfo()
          .setImageView(*img->image_view)
          .setImageLayout(vk::ImageLayout::eGeneral)
          .setResolveMode(vk::ResolveModeFlagBits::eAverage)
          .setResolveImageView(*sw->image_view)
          .setResolveImageLayout(vk::ImageLayout::eGeneral)
          .setLoadOp(vk::AttachmentLoadOp::eClear)
          .setStoreOp(vk::AttachmentStoreOp::eStore)
          .setClearValue(cv)
      );
    } else {
      this->color_infos.push_back(
        vk::RenderingAttachmentInfo()
          .setImageView(*img->image_view)
          .setImageLayout(vk::ImageLayout::eGeneral)
          .setLoadOp(vk::AttachmentLoadOp::eClear)
          .setStoreOp(vk::AttachmentStoreOp::eStore)
          .setClearValue(cv)
      );
    }
  }
  if (has_depth) {
    ASSIGN_OR_RETURN(auto img, ctx.get_image(depth_id));
    vk::ClearValue cv;
    if (this->clear_depth_value)
      cv.setDepthStencil(*this->clear_depth_value);
    else
      cv.setDepthStencil(vk::ClearDepthStencilValue(1.f, 0));
    this->depth_info = vk::RenderingAttachmentInfo()
                    .setImageView(*img->image_view)
                    .setImageLayout(vk::ImageLayout::eGeneral)
                    .setLoadOp(vk::AttachmentLoadOp::eClear)
                    .setStoreOp(vk::AttachmentStoreOp::eDontCare)
                    .setClearValue(cv);
  }
  vk::RenderingInfo info;
  info.setRenderArea(vk::Rect2D({ 0, 0 }, extent))
    .setLayerCount(1)
    .setColorAttachments(this->color_infos);
  if (this->depth_info)
    info.setPDepthAttachment(&*this->depth_info);
  return info;
}
} // namespace hierro

#include "hierro/renderer/pass.hpp"
#include "hierro/renderer/format.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"

namespace hierro {

hierro::Status Pass::attach_pipeline(const std::filesystem::path& shader) {
  if (!this->renderer_) {
    return hierro::NotInitialized("attach_pipeline: pass '" + this->name + "' has no renderer");
  }
  ASSIGN_OR_RETURN(auto* pipe, this->renderer_->create_pipeline(*this, shader));
  this->pipeline = pipe;
  return hierro::Ok();
}

hierro::Status Pass::attach_compute_pipeline(const std::filesystem::path& shader) {
  if (!this->renderer_) {
    return hierro::NotInitialized(
      "attach_compute_pipeline: pass '" + this->name + "' has no renderer"
    );
  }
  PipelineDesc desc;
  desc.shader = shader;
  desc.compute = true;
  ASSIGN_OR_RETURN(auto* pipe, this->renderer_->create_pipeline(std::move(desc)));
  this->pipeline = pipe;
  this->is_compute_ = true;
  return hierro::Ok();
}

Pass& Pass::on_execute(std::function<hierro::Status(RenderContext&)> cb) {
  this->ctx_callback_ = std::move(cb);
  return *this;
}

Pass& Pass::clear_color(float r, float g, float b, float a) {
  this->clear_color_value_ = vk::ClearColorValue(std::array<float, 4> { r, g, b, a });
  return *this;
}

Pass& Pass::clear_depth(float depth, uint32_t stencil) {
  this->clear_depth_value_ = vk::ClearDepthStencilValue(depth, stencil);
  return *this;
}

hierro::StatusOr<vk::RenderingInfo> Pass::build_rendering_info(RenderContext& ctx) {
  vk::Extent2D extent { ctx.extent.width, ctx.extent.height };
  this->color_infos_.clear();
  this->depth_info_.reset();
  ImageId depth_id = INVALID_IMAGE_ID;
  for (auto id : this->image_writes_) {
    ASSIGN_OR_RETURN(auto img, ctx.get_image(id));
    // The first depth-format write becomes the depth attachment; the rest are
    // color. SWAPCHAIN_ID is always color.
    if (id != SWAPCHAIN_ID && is_depth_vk_format(img->image_view_info.format)) {
      depth_id = id;
      continue;
    }
    vk::ClearValue cv;
    if (this->clear_color_value_) {
      cv.setColor(*this->clear_color_value_);
    }
    // Only initialized images load; fresh memory and the swapchain clear.
    bool load = this->preserve_ && id != SWAPCHAIN_ID && ctx.renderer.graph().is_initialized(id);
    this->color_infos_.push_back(
      vk::RenderingAttachmentInfo()
        .setImageView(*img->image_view)
        .setImageLayout(vk::ImageLayout::eGeneral)
        .setLoadOp(load ? vk::AttachmentLoadOp::eLoad : vk::AttachmentLoadOp::eClear)
        .setStoreOp(vk::AttachmentStoreOp::eStore)
        .setClearValue(cv)
    );
  }
  if (depth_id != INVALID_IMAGE_ID) {
    ASSIGN_OR_RETURN(auto img, ctx.get_image(depth_id));
    vk::ClearValue cv;
    if (this->clear_depth_value_) {
      cv.setDepthStencil(*this->clear_depth_value_);
    } else {
      cv.setDepthStencil(vk::ClearDepthStencilValue(1.f, 0));
    }
    bool load = this->preserve_ && ctx.renderer.graph().is_initialized(depth_id);
    this->depth_info_ =
      vk::RenderingAttachmentInfo()
        .setImageView(*img->image_view)
        .setImageLayout(vk::ImageLayout::eGeneral)
        .setLoadOp(load ? vk::AttachmentLoadOp::eLoad : vk::AttachmentLoadOp::eClear)
        .setStoreOp(
          this->preserve_ ? vk::AttachmentStoreOp::eStore : vk::AttachmentStoreOp::eDontCare
        )
        .setClearValue(cv);
  }
  vk::RenderingInfo info;
  info.setRenderArea(vk::Rect2D({ 0, 0 }, extent))
    .setLayerCount(1)
    .setColorAttachments(this->color_infos_);
  if (this->depth_info_) {
    info.setPDepthAttachment(&*this->depth_info_);
  }
  return info;
}
} // namespace hierro

#include "hierro/renderer/pass.hpp"
#include "hierro/renderer/format.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"

namespace hierro {

void Pass::invalidate_graph() {
  if (this->renderer_) {
    this->renderer_->graph().invalidate_schedule();
  }
}

hierro::Status
Pass::attach_pipeline(const std::filesystem::path& shader, GraphicsPipelineState state) {
  if (!this->renderer_) {
    return hierro::NotInitialized("attach_pipeline: pass '" + this->name + "' has no renderer");
  }
  ASSIGN_OR_RETURN(
    this->pipeline,
    this->renderer_->create_pipeline(*this, shader, std::move(state))
  );
  return hierro::Ok();
}

hierro::Status
Pass::attach_compute_pipeline(const std::filesystem::path& shader, std::string entry) {
  if (!this->renderer_) {
    return hierro::NotInitialized(
      "attach_compute_pipeline: pass '" + this->name + "' has no renderer"
    );
  }
  PipelineDesc desc;
  desc.shader = shader;
  desc.compute = true;
  desc.compute_entry = std::move(entry);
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

hierro::StatusOr<vk::RenderingInfo> Pass::build_rendering_info(
  RenderContext& ctx,
  hierro::Extent2D pass_extent,
  const std::unordered_set<ImageId>& initialized
) {
  this->color_infos_.clear();
  this->depth_info_.reset();
  ImageId depth_id = INVALID_IMAGE_ID;
  bool depth_has_stencil = false;
  for (auto id : this->image_writes_) {
    ASSIGN_OR_RETURN(auto img, ctx.get_image(id));
    if (id != SWAPCHAIN_ID && is_depth_vk_format(img->image_view_info.format)) {
      if (depth_id != INVALID_IMAGE_ID) {
        return hierro::InvalidArgument("pass writes multiple depth targets");
      }
      depth_id = id;
      depth_has_stencil = has_stencil_vk_format(img->image_view_info.format);
      continue;
    }
    vk::ClearValue cv;
    if (this->clear_color_value_) {
      cv.setColor(*this->clear_color_value_);
    }
    bool load = this->preserve_ && id != SWAPCHAIN_ID && initialized.contains(id);
    this->color_infos_.push_back(
      vk::RenderingAttachmentInfo()
        .setImageView(*img->image_view)
        .setImageLayout(vk::ImageLayout::eColorAttachmentOptimal)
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
    bool load = this->preserve_ && initialized.contains(depth_id);
    this->depth_info_ =
      vk::RenderingAttachmentInfo()
        .setImageView(*img->image_view)
        .setImageLayout(vk::ImageLayout::eDepthStencilAttachmentOptimal)
        .setLoadOp(load ? vk::AttachmentLoadOp::eLoad : vk::AttachmentLoadOp::eClear)
        // The graph may sample or preserve this attachment in a later pass/frame.
        .setStoreOp(vk::AttachmentStoreOp::eStore)
        .setClearValue(cv);
  }
  vk::RenderingInfo info;
  info.setRenderArea(vk::Rect2D({ 0, 0 }, vk::Extent2D { pass_extent.width, pass_extent.height }))
    .setLayerCount(1)
    .setColorAttachments(this->color_infos_);
  if (this->depth_info_) {
    info.setPDepthAttachment(&*this->depth_info_);
    if (depth_has_stencil) {
      info.setPStencilAttachment(&*this->depth_info_);
    }
  }
  return info;
}
} // namespace hierro

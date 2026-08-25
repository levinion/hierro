#include "hierro/renderer/pass.hpp"
#include "hierro/status.hpp"

namespace hierro {

Pass::Pass(std::string& name) : name(name) {}

std::unique_ptr<Pass> Pass::init(std::string& name) {
  return std::make_unique<Pass>(name);
}

Pass& Pass::execute(
  std::function<
    absl::Status(vk::raii::CommandBuffer& command_buffer, Context* ctx)>&&
    callback
) {
  this->callback = std::move(callback);
  return *this;
}

Pass* Pass::clear_color(vk::ClearColorValue c) {
  clear_color_ = c;
  return this;
}

Pass* Pass::clear_depth(float depth, uint32_t stencil) {
  clear_depth_ = vk::ClearDepthStencilValue(depth, stencil);
  return this;
}

absl::StatusOr<vk::RenderingInfo>
Pass::build_rendering_info(Context* ctx, vk::Extent2D extent) const {
  _color_infos.clear();
  _depth_info.reset();
  ImageId depth_id { 0xFFFFFFFFu };
  bool has_depth = false;
  ImageId color_id { 0xFFFFFFFFu };
  bool has_color = false;
  bool has_swap = false;
  for (auto id : image_writes) {
    if (id == SWAPCHAIN_ID) {
      has_swap = true;
      continue;
    }
    auto img_res = ctx->get_image(id);
    if (!img_res.ok())
      continue;
    auto* img = *img_res;
    auto fmt = img->image_view_info.format;
    bool is_depth = fmt == vk::Format::eD32Sfloat
      || fmt == vk::Format::eD16Unorm || fmt == vk::Format::eD32SfloatS8Uint;
    if (is_depth) {
      has_depth = true;
      depth_id = id;
    } else {
      has_color = true;
      color_id = id;
    }
  }
  bool is_msaa = has_color && has_swap;

  for (auto id : image_writes) {
    if (id == SWAPCHAIN_ID && is_msaa)
      continue;
    if (has_depth && id == depth_id)
      continue;
    if (id == SWAPCHAIN_ID || (!has_depth || id != depth_id)) {
      if (id != SWAPCHAIN_ID && has_depth && id == depth_id)
        continue;
      bool is_depth_fmt = false;
      if (id != SWAPCHAIN_ID) {
        auto r = ctx->get_image(id);
        if (r.ok()) {
          auto fmt = (*r)->image_view_info.format;
          is_depth_fmt = fmt == vk::Format::eD32Sfloat
            || fmt == vk::Format::eD16Unorm
            || fmt == vk::Format::eD32SfloatS8Uint;
        }
      }
      if (is_depth_fmt)
        continue;
      ASSIGN_OR_RETURN(auto img, ctx->get_image(id));
      vk::ClearValue cv;
      if (clear_color_)
        cv.setColor(*clear_color_);
      if (is_msaa && id == color_id) {
        ASSIGN_OR_RETURN(auto sw, ctx->get_image(SWAPCHAIN_ID));
        auto info = vk::RenderingAttachmentInfo()
                      .setImageView(*img->image_view)
                      .setImageLayout(vk::ImageLayout::eGeneral)
                      .setResolveMode(vk::ResolveModeFlagBits::eAverage)
                      .setResolveImageView(*sw->image_view)
                      .setResolveImageLayout(vk::ImageLayout::eGeneral)
                      .setLoadOp(vk::AttachmentLoadOp::eClear)
                      .setStoreOp(vk::AttachmentStoreOp::eStore)
                      .setClearValue(cv);
        _color_infos.push_back(info);
      } else {
        auto info = vk::RenderingAttachmentInfo()
                      .setImageView(*img->image_view)
                      .setImageLayout(vk::ImageLayout::eGeneral)
                      .setLoadOp(vk::AttachmentLoadOp::eClear)
                      .setStoreOp(vk::AttachmentStoreOp::eStore)
                      .setClearValue(cv);
        _color_infos.push_back(info);
      }
    }
  }
  if (has_depth) {
    ASSIGN_OR_RETURN(auto img, ctx->get_image(depth_id));
    vk::ClearValue cv;
    if (clear_depth_)
      cv.setDepthStencil(*clear_depth_);
    else
      cv.setDepthStencil(vk::ClearDepthStencilValue(1.f, 0));
    _depth_info = vk::RenderingAttachmentInfo()
                    .setImageView(*img->image_view)
                    .setImageLayout(vk::ImageLayout::eGeneral)
                    .setLoadOp(vk::AttachmentLoadOp::eClear)
                    .setStoreOp(vk::AttachmentStoreOp::eDontCare)
                    .setClearValue(cv);
  }
  vk::RenderingInfo info;
  info.setRenderArea(vk::Rect2D({ 0, 0 }, extent))
    .setLayerCount(1)
    .setColorAttachments(_color_infos);
  if (_depth_info)
    info.setPDepthAttachment(&*_depth_info);
  return info;
}

} // namespace hierro

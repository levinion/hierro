#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/vulkan/device/format.hpp"
#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/vulkan/graph/renderer_internal.hpp"
#include "hierro/core/base/status.hpp"
#include <algorithm>
#include <array>
#include <unordered_set>

namespace hierro {
namespace {
  vk::AttachmentLoadOp to_vk_load_op(LoadOp op) {
    switch (op) {
      case LoadOp::eClear:
        return vk::AttachmentLoadOp::eClear;
      case LoadOp::eLoad:
        return vk::AttachmentLoadOp::eLoad;
      case LoadOp::eDontCare:
        return vk::AttachmentLoadOp::eDontCare;
    }
    return vk::AttachmentLoadOp::eClear;
  }
} // namespace

Pass::Pass(std::string name_) : name(std::move(name_)), impl_(std::make_unique<Impl>()) {}

Pass::~Pass() = default;

Pass::Pass(Pass&&) noexcept = default;

Pass& Pass::operator=(Pass&&) noexcept = default;

Pass::Impl& PassInternal::get(Pass& pass) {
  return *pass.impl_;
}

const Pass::Impl& PassInternal::get(const Pass& pass) {
  return *pass.impl_;
}

void Pass::invalidate_graph() {
  if (this->impl_->renderer) {
    RendererInternal::invalidate_graph(*this->impl_->renderer);
  }
}

void Pass::add_read(ImageId id) {
  this->impl_->image_reads.push_back(id);
  this->invalidate_graph();
}

Pass& Pass::set_dynamic_read(ImageId id) {
  if (this->impl_->dynamic_read == id) {
    return *this;
  }
  if (this->impl_->dynamic_read != ImageId{}) {
    auto& reads = this->impl_->image_reads;
    if (
      auto found = std::find(reads.begin(), reads.end(), this->impl_->dynamic_read);
      found != reads.end()
    ) {
      reads.erase(found);
    }
  }
  this->impl_->dynamic_read = id;
  if (id != ImageId{}) {
    this->impl_->image_reads.push_back(id);
  }
  this->invalidate_graph();
  return *this;
}

void Pass::add_write(ImageId id) {
  this->impl_->image_writes.push_back(id);
  this->invalidate_graph();
}

void Pass::add_read_buffer(BufferId id) {
  this->impl_->buffer_reads.push_back(id);
  this->invalidate_graph();
}

void Pass::add_write_buffer(BufferId id) {
  this->impl_->buffer_writes.push_back(id);
  this->invalidate_graph();
}

Pass& Pass::write_swapchain() {
  this->add_write(ImageId::swapchain());
  return *this;
}

Pass& Pass::write_color(ColorAttachment attachment) {
  this->impl_->color_attachments[attachment.target] = attachment;
  if (!std::ranges::contains(this->impl_->image_writes, attachment.target)) {
    this->add_write(attachment.target);
  } else {
    this->invalidate_graph();
  }
  if (
    attachment.resolve_target != ImageId{}
    && !std::ranges::contains(this->impl_->image_writes, attachment.resolve_target)
  ) {
    this->add_write(attachment.resolve_target);
  }
  return *this;
}

Pass& Pass::write_depth(DepthAttachment attachment) {
  this->impl_->depth_attachments[attachment.target] = attachment;
  if (!std::ranges::contains(this->impl_->image_writes, attachment.target)) {
    this->add_write(attachment.target);
  } else {
    this->invalidate_graph();
  }
  return *this;
}

hierro::Status
Pass::attach_pipeline(const std::filesystem::path& shader, GraphicsPipelineState state) {
  if (!this->impl_->renderer) {
    return hierro::NotInitialized("attach_pipeline: pass '" + this->name + "' has no renderer");
  }
  HIERRO_ASSIGN_OR_RETURN(
    this->pipeline,
    RendererInternal::create_pipeline_for_pass(
      *this->impl_->renderer,
      *this,
      shader,
      std::move(state)
    )
  );
  return hierro::Ok();
}

hierro::StatusOr<Pipeline*>
Pass::create_pipeline(const std::filesystem::path& shader, GraphicsPipelineState state) {
  if (!this->impl_->renderer) {
    return hierro::NotInitialized("create_pipeline: pass '" + this->name + "' has no renderer");
  }
  return RendererInternal::create_pipeline_for_pass(
    *this->impl_->renderer,
    *this,
    shader,
    std::move(state)
  );
}

hierro::Status
Pass::attach_compute_pipeline(const std::filesystem::path& shader, std::string entry) {
  if (!this->impl_->renderer) {
    return hierro::NotInitialized(
      "attach_compute_pipeline: pass '" + this->name + "' has no renderer"
    );
  }
  PipelineDesc desc;
  desc.shader = shader;
  desc.compute = true;
  desc.compute_entry = std::move(entry);
  HIERRO_ASSIGN_OR_RETURN(
    auto* pipe,
    RendererInternal::create_pipeline(*this->impl_->renderer, std::move(desc))
  );
  this->pipeline = pipe;
  if (!this->impl_->is_compute) {
    this->impl_->is_compute = true;
    this->invalidate_graph();
  }
  return hierro::Ok();
}

hierro::StatusOr<Pipeline*>
Pass::create_compute_pipeline(const std::filesystem::path& shader, std::string entry) {
  if (!this->impl_->renderer) {
    return hierro::NotInitialized(
      "create_compute_pipeline: pass '" + this->name + "' has no renderer"
    );
  }
  PipelineDesc desc;
  desc.shader = shader;
  desc.compute = true;
  desc.compute_entry = std::move(entry);
  return RendererInternal::create_pipeline(*this->impl_->renderer, std::move(desc));
}

Pass& Pass::on_execute(std::function<hierro::Status(RenderContext&)> cb) {
  this->impl_->ctx_callback = std::move(cb);
  return *this;
}

Pass& Pass::clear_color(float r, float g, float b, float a) {
  this->impl_->clear_color_value = vk::ClearColorValue(std::array<float, 4> { r, g, b, a });
  return *this;
}

Pass& Pass::clear_depth(float depth, uint32_t stencil) {
  this->impl_->clear_depth_value = vk::ClearDepthStencilValue(depth, stencil);
  return *this;
}

Pass& Pass::preserve() {
  return this->set_preserve(true);
}

Pass& Pass::set_preserve(bool enabled) {
  if (this->impl_->preserve != enabled) {
    this->impl_->preserve = enabled;
    this->invalidate_graph();
  }
  return *this;
}

Pass& Pass::compute() {
  if (!this->impl_->is_compute) {
    this->impl_->is_compute = true;
    this->invalidate_graph();
  }
  return *this;
}

Pass& Pass::after(Pass& dependency) {
  this->impl_->dependencies.push_back(&dependency);
  this->invalidate_graph();
  return *this;
}

Pass& Pass::set_enabled(bool enabled) {
  if (this->impl_->enabled != enabled) {
    this->impl_->enabled = enabled;
    this->invalidate_graph();
  }
  return *this;
}

bool Pass::enabled() const {
  return this->impl_->enabled;
}

Pass& Pass::set_phase(int32_t phase) {
  if (this->impl_->phase == phase) {
    return *this;
  }
  this->impl_->phase = phase;
  this->invalidate_graph();
  return *this;
}

std::optional<int32_t> Pass::phase() const {
  return this->impl_->phase;
}

hierro::StatusOr<vk::RenderingInfo> Pass::Impl::build_rendering_info(
  RenderContext& ctx,
  hierro::Extent2D pass_extent,
  std::span<const uint8_t> initialized
) {
  this->color_infos.clear();
  this->depth_info.reset();
  ImageId depth_id = ImageId{};
  bool depth_has_stencil = false;
  std::unordered_set<ImageId> resolve_targets;
  for (const auto& [target, attachment] : this->color_attachments) {
    (void)target;
    if (attachment.resolve_target != ImageId{}) {
      resolve_targets.insert(attachment.resolve_target);
    }
  }
  for (auto id : this->image_writes) {
    if (resolve_targets.contains(id)) {
      continue;
    }
    HIERRO_ASSIGN_OR_RETURN(auto img, RenderContextInternal::get_image(ctx, id));
    if (id != ImageId::swapchain() && is_depth_vk_format(img->image_view_info.format)) {
      if (depth_id != ImageId{}) {
        return hierro::InvalidArgument("pass writes multiple depth targets");
      }
      depth_id = id;
      depth_has_stencil = has_stencil_vk_format(img->image_view_info.format);
      continue;
    }

    auto color_it = this->color_attachments.find(id);
    vk::ClearValue cv;
    vk::AttachmentLoadOp load_op = vk::AttachmentLoadOp::eClear;
    if (color_it != this->color_attachments.end()) {
      const auto& attachment = color_it->second;
      cv.setColor(vk::ClearColorValue(attachment.clear_color));
      load_op = to_vk_load_op(attachment.load_op);
      if (
        load_op == vk::AttachmentLoadOp::eLoad && id != ImageId::swapchain()
        && (id.id >= initialized.size() || initialized[id.id] == 0)
      ) {
        load_op = vk::AttachmentLoadOp::eClear;
      }
    } else {
      if (this->clear_color_value) {
        cv.setColor(*this->clear_color_value);
      }
      const bool load = this->preserve && id != ImageId::swapchain() && id.id < initialized.size()
        && initialized[id.id] != 0;
      load_op = load ? vk::AttachmentLoadOp::eLoad : vk::AttachmentLoadOp::eClear;
    }
    vk::RenderingAttachmentInfo color_info =
      vk::RenderingAttachmentInfo()
        .setImageView(img->view_handle())
        .setImageLayout(vk::ImageLayout::eColorAttachmentOptimal)
        .setLoadOp(load_op)
        .setStoreOp(vk::AttachmentStoreOp::eStore)
        .setClearValue(cv);
    if (
      color_it != this->color_attachments.end()
      && color_it->second.resolve_target != ImageId{}
    ) {
      HIERRO_ASSIGN_OR_RETURN(
        auto resolve_img,
        RenderContextInternal::get_image(ctx, color_it->second.resolve_target)
      );
      color_info.setResolveMode(vk::ResolveModeFlagBits::eAverage)
        .setResolveImageView(resolve_img->view_handle())
        .setResolveImageLayout(vk::ImageLayout::eColorAttachmentOptimal);
    }
    this->color_infos.push_back(color_info);
  }
  if (depth_id != ImageId{}) {
    HIERRO_ASSIGN_OR_RETURN(auto img, RenderContextInternal::get_image(ctx, depth_id));
    vk::ClearValue cv;
    vk::AttachmentLoadOp load_op = vk::AttachmentLoadOp::eClear;
    auto depth_it = this->depth_attachments.find(depth_id);
    if (depth_it != this->depth_attachments.end()) {
      const auto& attachment = depth_it->second;
      cv.setDepthStencil(
        vk::ClearDepthStencilValue(attachment.clear_depth, attachment.clear_stencil)
      );
      load_op = to_vk_load_op(attachment.load_op);
      if (load_op == vk::AttachmentLoadOp::eLoad
          && (depth_id.id >= initialized.size() || initialized[depth_id.id] == 0)) {
        load_op = vk::AttachmentLoadOp::eClear;
      }
    } else {
      if (this->clear_depth_value) {
        cv.setDepthStencil(*this->clear_depth_value);
      } else {
        cv.setDepthStencil(vk::ClearDepthStencilValue(1.f, 0));
      }
      const bool load = this->preserve && depth_id.id < initialized.size()
        && initialized[depth_id.id] != 0;
      load_op = load ? vk::AttachmentLoadOp::eLoad : vk::AttachmentLoadOp::eClear;
    }
    this->depth_info = vk::RenderingAttachmentInfo()
                         .setImageView(img->view_handle())
                         .setImageLayout(vk::ImageLayout::eDepthStencilAttachmentOptimal)
                         .setLoadOp(load_op)
                         .setStoreOp(vk::AttachmentStoreOp::eStore)
                         .setClearValue(cv);
  }
  vk::RenderingInfo info;
  info.setRenderArea(vk::Rect2D({ 0, 0 }, vk::Extent2D { pass_extent.width, pass_extent.height }))
    .setLayerCount(1)
    .setColorAttachments(this->color_infos);
  if (this->depth_info) {
    info.setPDepthAttachment(&*this->depth_info);
    if (depth_has_stencil) {
      info.setPStencilAttachment(&*this->depth_info);
    }
  }
  return info;
}
} // namespace hierro

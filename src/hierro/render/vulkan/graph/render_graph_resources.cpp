#include "hierro/render/rhi/render_graph.hpp"
#include "hierro/render/vulkan/graph/render_graph_internal.hpp"
#include "hierro/render/vulkan/graph/renderer_internal.hpp"
#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/vulkan/device/format.hpp"
#include "hierro/render/vulkan/resource/image.hpp"
#include "hierro/render/vulkan/device/device.hpp"
#include "hierro/render/vulkan/device/vk_result.hpp"
#include "hierro/render/rhi/renderer.hpp"
#include "hierro/render/rhi/texture.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/core/base/types.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <string>

namespace hierro {

bool RenderGraph::Impl::is_initialized(ImageId id) const {
  if (id == ImageId::swapchain()) {
    return this->renderer_->is_headless() && this->headless_swapchain_initialized_;
  }
  return id != ImageId{} && id.id < this->initialized_images_.size()
    && this->initialized_images_[id.id] != 0;
}

Pass* RenderGraph::Impl::pass(PassId id) {
  if (id == PassId{} || id.id == 0 || id.id > this->passes_.size()) {
    return nullptr;
  }
  return this->passes_[id.id - 1].get();
}

const Pass* RenderGraph::Impl::pass(PassId id) const {
  if (id == PassId{} || id.id == 0 || id.id > this->passes_.size()) {
    return nullptr;
  }
  return this->passes_[id.id - 1].get();
}

Pass& RenderGraph::Impl::add_pass(std::string name) {
  auto pass = std::make_unique<Pass>(std::move(name));
  PassInternal::get(*pass).renderer = this->renderer_;
  this->passes_.emplace_back(std::move(pass));
  this->invalidate_schedule();
  return *this->passes_.back();
}

RenderGraph::Impl::RegisteredImage* RenderGraph::Impl::find(ImageId id) {
  if (id == ImageId{} || id.id >= this->registered_.size() || !this->registered_[id.id]) {
    return nullptr;
  }
  return &*this->registered_[id.id];
}

const RenderGraph::Impl::RegisteredImage* RenderGraph::Impl::find(ImageId id) const {
  if (id == ImageId{} || id.id >= this->registered_.size() || !this->registered_[id.id]) {
    return nullptr;
  }
  return &*this->registered_[id.id];
}

RenderGraph::Impl::RegisteredBuffer* RenderGraph::Impl::buffer_entry(BufferId id) {
  if (id == BufferId{} || id.id >= this->registered_buffers_.size()
      || !this->registered_buffers_[id.id]) {
    return nullptr;
  }
  return &*this->registered_buffers_[id.id];
}

const RenderGraph::Impl::RegisteredBuffer*
RenderGraph::Impl::buffer_entry(BufferId id) const {
  if (id == BufferId{} || id.id >= this->registered_buffers_.size()
      || !this->registered_buffers_[id.id]) {
    return nullptr;
  }
  return &*this->registered_buffers_[id.id];
}

Image* RenderGraph::Impl::image_of(ImageId id) {
  if (id == ImageId::swapchain()) {
    if (!this->renderer_->is_headless()) {
      return nullptr;
    }
    return RendererInternal::scheduler(*this->renderer_).headless_output();
  }
  auto* entry = this->find(id);
  if (!entry) {
    return nullptr;
  }
  return entry->borrowed ? entry->borrowed : entry->owned.get();
}

std::string RenderGraph::Impl::describe(ImageId id) const {
  if (id == ImageId::swapchain()) {
    return "swapchain";
  }
  const auto* entry = this->find(id);
  if (!entry) {
    return "image" + std::to_string(id.id);
  }
  if (entry->name.empty()) {
    return "image" + std::to_string(id.id);
  }
  return entry->name + "(id=" + std::to_string(id.id) + ")";
}

std::string RenderGraph::Impl::describe(BufferId id) const {
  const auto* entry = this->buffer_entry(id);
  if (!entry) {
    return "buffer" + std::to_string(id.id);
  }
  if (entry->name.empty()) {
    return "buffer" + std::to_string(id.id);
  }
  return entry->name + "(buffer id=" + std::to_string(id.id) + ")";
}

ImageId RenderGraph::Impl::register_owned(vk::ImageCreateInfo info) {
  ImageId id { this->next_image_id_++ };
  RegisteredImage entry;
  entry.name = "target" + std::to_string(id.id);
  entry.info = info;
  this->registered_.resize(id.id + 1);
  this->current_image_states_.resize(id.id + 1);
  this->initialized_images_.resize(id.id + 1, 0);
  this->exported_images_.resize(id.id + 1, 0);
  this->registered_[id.id] = std::move(entry);
  this->alias_plan_dirty_ = true;
  this->clear_frame_plan_cache();
  return id;
}

void RenderGraph::add_diagnostic(std::string message) {
  this->impl_->diagnostics_.push_back(std::move(message));
}

const std::vector<std::string>& RenderGraph::diagnostics() const {
  return this->impl_->diagnostics_;
}

std::vector<RenderGraph::PassInfo> RenderGraph::pass_infos() const {
  if (!this->impl_->schedule_dirty_) {
    return this->impl_->pass_infos_;
  }
  std::vector<PassInfo> infos;
  infos.reserve(this->impl_->passes_.size());
  for (const auto& pass : this->impl_->passes_) {
    const auto& impl = PassInternal::get(*pass);
    infos.push_back(PassInfo {
      pass->name,
      impl.enabled,
      false,
      impl.image_writes,
      impl.image_reads,
      pass->id(),
    });
  }
  return infos;
}

void RenderGraph::Impl::set_debug_name(ImageId id, std::string_view name) {
  if (auto* entry = this->find(id); entry) {
    entry->name = std::string(name);
  }
}

void RenderGraph::Impl::set_debug_name(BufferId id, std::string_view name) {
  if (auto* entry = this->buffer_entry(id); entry) {
    entry->name = std::string(name);
  }
}

std::vector<RenderGraph::DebugImageEntry> RenderGraph::Impl::debug_images() const {
  std::vector<RenderGraph::DebugImageEntry> result;
  result.reserve(this->registered_.size());
  for (size_t i = 1; i < this->registered_.size(); ++i) {
    if (!this->registered_[i] || this->registered_[i]->name.empty()) {
      continue;
    }
    result.push_back(
      RenderGraph::DebugImageEntry { this->registered_[i]->name, ImageId { static_cast<uint32_t>(i) } }
    );
  }
  std::sort(
    result.begin(),
    result.end(),
    [](const RenderGraph::DebugImageEntry& a, const RenderGraph::DebugImageEntry& b) {
      return a.name < b.name;
    }
  );
  return result;
}

ImageId RenderGraph::Impl::add_texture(std::string_view name, Texture& texture) {
  ImageId id { this->next_image_id_++ };
  RegisteredImage entry;
  entry.name = std::string(name);
  entry.info = vk::ImageCreateInfo()
                 .setFormat(TextureInternal::get(texture).image->image_view_info.format)
                 .setUsage(vk::ImageUsageFlagBits::eSampled);
  entry.borrowed = TextureInternal::get(texture).image.get();
  entry.texture = &texture;
  // Imported texels are already defined; never transition them from UNDEFINED.
  entry.initial_state = ImageTracingState {
    vk::PipelineStageFlagBits2::eAllCommands,
    vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
    vk::ImageLayout::eShaderReadOnlyOptimal,
  };
  this->registered_.resize(id.id + 1);
  this->current_image_states_.resize(id.id + 1);
  this->current_image_states_[id.id] = entry.initial_state.value_or(ImageTracingState {});
  this->initialized_images_.resize(id.id + 1, 0);
  this->exported_images_.resize(id.id + 1, 0);
  this->registered_[id.id] = std::move(entry);
  this->alias_plan_dirty_ = true;
  this->clear_frame_plan_cache();
  return id;
}

hierro::Extent2D RenderGraph::Impl::resolve_render_extent(hierro::Extent2D display_ext) const {
  if (this->render_extent_) {
    return *this->render_extent_;
  }
  if (this->render_scale_ != 1.0f) {
    return {
      std::max(
        1u,
        static_cast<uint32_t>(std::lround(float(display_ext.width) * this->render_scale_))
      ),
      std::max(
        1u,
        static_cast<uint32_t>(std::lround(float(display_ext.height) * this->render_scale_))
      ),
    };
  }
  return display_ext;
}

hierro::Extent2D RenderGraph::Impl::render_extent() const {
  return this->resolve_render_extent(this->renderer_->get_extent());
}

ImageId RenderGraph::Impl::add_target(vk::Format vk_fmt, vk::ImageUsageFlags usage) {
  hierro::Extent2D ext = this->render_extent();
  return this->register_owned(
    vk::ImageCreateInfo()
      .setImageType(vk::ImageType::e2D)
      .setExtent({ ext.width, ext.height, 1 })
      .setMipLevels(1)
      .setFormat(vk_fmt)
      .setTiling(vk::ImageTiling::eOptimal)
      .setUsage(usage)
      .setArrayLayers(1)
      .setSamples(vk::SampleCountFlagBits::e1)
      .setSharingMode(vk::SharingMode::eExclusive)
      .setInitialLayout(vk::ImageLayout::eUndefined)
  );
}

ImageId RenderGraph::Impl::add_color_target(Format format) {
  vk::Format vk_fmt = to_vk(format);
  if (vk_fmt == vk::Format::eUndefined) {
    vk_fmt = RendererInternal::color_format(*this->renderer_);
  }
  return this->add_target(
    vk_fmt,
    vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled
      | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst
  );
}

ImageId RenderGraph::Impl::add_color_target(Format format, hierro::Extent2D extent) {
  ImageId id = this->add_color_target(format);
  if (extent.width != 0 && extent.height != 0) {
    auto& target = (*this->registered_.at(id.id));
    target.info.setExtent({ extent.width, extent.height, 1 });
    target.fixed_extent = true;
  }
  return id;
}

ImageId RenderGraph::Impl::add_color_target(Format format, SampleCount samples) {
  ImageId id = this->add_color_target(format);
  auto& target = (*this->registered_.at(id.id));
  target.samples = RendererInternal::gpu(*this->renderer_).clamp_sample_count(samples);
  target.info.setSamples(to_vk(target.samples));
  return id;
}

ImageId RenderGraph::Impl::add_depth_target(Format format, SampleCount samples) {
  ImageId id = this->add_depth_target(format);
  auto& target = (*this->registered_.at(id.id));
  target.samples = RendererInternal::gpu(*this->renderer_).clamp_sample_count(samples);
  target.info.setSamples(to_vk(target.samples));
  return id;
}

ImageId RenderGraph::Impl::add_color_target_scaled(Format format, uint32_t divisor) {
  ImageId id = this->add_color_target(format);
  auto& target = (*this->registered_.at(id.id));
  target.extent_divisor = divisor == 0 ? 1u : divisor;
  const auto base = this->render_extent();
  target.info.setExtent(
    {
      std::max(1u, base.width / target.extent_divisor),
      std::max(1u, base.height / target.extent_divisor),
      1,
    }
  );
  return id;
}

ImageId RenderGraph::Impl::add_storage_target(Format format) {
  vk::Format vk_fmt = to_vk(format);
  if (vk_fmt == vk::Format::eUndefined) {
    vk_fmt = vk::Format::eR16G16B16A16Sfloat;
  }
  return this->add_target(
    vk_fmt,
    vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled
      | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst
  );
}

ImageId RenderGraph::Impl::add_storage_target_scaled(Format format, uint32_t divisor) {
  ImageId id = this->add_storage_target(format);
  auto& target = (*this->registered_.at(id.id));
  target.extent_divisor = divisor == 0 ? 1u : divisor;
  const auto base = this->render_extent();
  target.info.setExtent(
    {
      std::max(1u, base.width / target.extent_divisor),
      std::max(1u, base.height / target.extent_divisor),
      1,
    }
  );
  return id;
}

ImageId RenderGraph::Impl::add_storage_target(Format format, hierro::Extent2D extent) {
  ImageId id = this->add_storage_target(format);
  if (extent.width != 0 && extent.height != 0) {
    auto& target = (*this->registered_.at(id.id));
    target.info.setExtent({ extent.width, extent.height, 1 });
    target.fixed_extent = true;
  }
  return id;
}

ImageId RenderGraph::Impl::add_depth_target(Format format) {
  return this->add_target(
    to_vk(format),
    vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled
  );
}

ImageId RenderGraph::Impl::add_depth_target(Format format, hierro::Extent2D extent) {
  ImageId id = this->add_depth_target(format);
  if (extent.width != 0 && extent.height != 0) {
    auto& target = (*this->registered_.at(id.id));
    target.info.setExtent({ extent.width, extent.height, 1 });
    target.fixed_extent = true;
  }
  return id;
}

BufferId RenderGraph::Impl::add_buffer(std::string_view name, Buffer& buffer) {
  BufferId id { this->next_buffer_id_++ };
  RegisteredBuffer entry;
  entry.name = std::string(name);
  entry.borrowed = &buffer;
  if (auto& internal = BufferInternalAccess::get(buffer).buffer) {
    entry.buffer = internal->buffer;
    entry.size = internal->size();
  }
  this->registered_buffers_.resize(id.id + 1);
  this->current_buffer_states_.resize(id.id + 1);
  this->current_buffer_states_[id.id] = entry.initial_state;
  this->exported_buffers_.resize(id.id + 1, 0);
  this->registered_buffers_[id.id] = std::move(entry);
  this->invalidate_schedule();
  this->clear_frame_plan_cache();
  return id;
}

Format RenderGraph::Impl::image_format(ImageId id) const {
  if (id == ImageId::swapchain()) {
    return from_vk(RendererInternal::color_format(*this->renderer_));
  }
  const auto* entry = this->find(id);
  return entry ? from_vk(entry->info.format) : Format::eUndefined;
}

SampleCount RenderGraph::Impl::image_samples(ImageId id) const {
  if (id == ImageId{} || id == ImageId::swapchain()) {
    return SampleCount::e1;
  }
  const auto* entry = this->find(id);
  return entry ? entry->samples : SampleCount::e1;
}

std::optional<hierro::Extent2D> RenderGraph::Impl::image_extent(ImageId id) const {
  if (id == ImageId{} || id == ImageId::swapchain()) {
    return std::nullopt;
  }
  const auto* entry = this->find(id);
  if (!entry || !entry->fixed_extent) {
    return std::nullopt;
  }
  return hierro::Extent2D { entry->info.extent.width, entry->info.extent.height };
}

void RenderGraph::Impl::export_image(ImageId id) {
  if (id != ImageId{} && id.id < this->exported_images_.size()) {
    this->exported_images_[id.id] = 1;
  }
  this->invalidate_schedule();
}

void RenderGraph::Impl::export_buffer(BufferId id) {
  if (id != BufferId{} && id.id < this->exported_buffers_.size()) {
    this->exported_buffers_[id.id] = 1;
  }
  this->invalidate_schedule();
}

} // namespace hierro

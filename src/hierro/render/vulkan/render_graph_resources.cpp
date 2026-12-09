#include "hierro/render/render_graph.hpp"
#include "hierro/render/vulkan/render_graph_internal.hpp"
#include "hierro/render/vulkan/renderer_internal.hpp"
#include "hierro/render/vulkan/vulkan_internal.hpp"
#include "hierro/render/vulkan/format.hpp"
#include "hierro/render/vulkan/image.hpp"
#include "hierro/render/vulkan/device.hpp"
#include "hierro/render/vulkan/vk_result.hpp"
#include "hierro/render/renderer.hpp"
#include "hierro/render/texture.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/types.hpp"
#include <algorithm>
#include <format>
#include <string>

namespace hierro {

bool RenderGraph::Impl::is_initialized(ImageId id) const {
  return this->initialized_images_.contains(id);
}

Pass* RenderGraph::Impl::find_pass(std::string_view name) {
  for (auto& pass : this->passes_) {
    if (pass->name == name) {
      return pass.get();
    }
  }
  return nullptr;
}

Pass& RenderGraph::Impl::add_pass(std::string name) {
  auto pass = std::make_unique<Pass>(std::move(name));
  PassInternal::get(*pass).renderer = this->renderer_;
  this->passes_.emplace_back(std::move(pass));
  this->invalidate_schedule();
  return *this->passes_.back();
}

RenderGraph::Impl::RegisteredImage* RenderGraph::Impl::find(ImageId id) {
  auto it = this->registered_.find(id);
  return it == this->registered_.end() ? nullptr : &it->second;
}

const RenderGraph::Impl::RegisteredImage* RenderGraph::Impl::find(ImageId id) const {
  auto it = this->registered_.find(id);
  return it == this->registered_.end() ? nullptr : &it->second;
}

RenderGraph::Impl::RegisteredBuffer* RenderGraph::Impl::find_buffer(BufferId id) {
  auto it = this->registered_buffers_.find(id);
  return it == this->registered_buffers_.end() ? nullptr : &it->second;
}

const RenderGraph::Impl::RegisteredBuffer* RenderGraph::Impl::find_buffer(BufferId id) const {
  auto it = this->registered_buffers_.find(id);
  return it == this->registered_buffers_.end() ? nullptr : &it->second;
}

Image* RenderGraph::Impl::image_of(ImageId id) {
  auto* entry = this->find(id);
  if (!entry) {
    return nullptr;
  }
  return entry->borrowed ? entry->borrowed : entry->owned.get();
}

std::string RenderGraph::Impl::describe(ImageId id) const {
  if (id == SWAPCHAIN_ID) {
    return "swapchain";
  }
  std::string bound_name;
  for (const auto& [name, value] : this->named_images_) {
    if (value == id && (bound_name.empty() || name < bound_name)) {
      bound_name = name;
    }
  }
  if (!bound_name.empty()) {
    return bound_name;
  }
  auto* entry = this->find(id);
  if (!entry) {
    return "image" + std::to_string(id.id);
  }
  return entry->name + "(id=" + std::to_string(id.id) + ")";
}

std::string RenderGraph::Impl::describe(BufferId id) const {
  std::string bound_name;
  for (const auto& [name, value] : this->named_buffers_) {
    if (value == id && (bound_name.empty() || name < bound_name)) {
      bound_name = name;
    }
  }
  if (!bound_name.empty()) {
    return bound_name;
  }
  auto* entry = this->find_buffer(id);
  if (!entry) {
    return "buffer" + std::to_string(id.id);
  }
  return entry->name + "(buffer id=" + std::to_string(id.id) + ")";
}

ImageId RenderGraph::Impl::register_owned(vk::ImageCreateInfo info) {
  ImageId id { this->next_image_id_++ };
  RegisteredImage entry;
  entry.name = "target" + std::to_string(id.id);
  entry.info = info;
  this->registered_.emplace(id, std::move(entry));
  return id;
}

void RenderGraph::add_diagnostic(std::string message) {
  this->impl_->diagnostics_.push_back(std::move(message));
}

const std::vector<std::string>& RenderGraph::diagnostics() const {
  return this->impl_->diagnostics_;
}

std::vector<RenderGraph::PassInfo> RenderGraph::pass_infos() const {
  return this->impl_->pass_infos_;
}

std::vector<RenderGraph::NamedImageEntry> RenderGraph::Impl::named_images() const {
  std::vector<RenderGraph::NamedImageEntry> result;
  result.reserve(this->named_images_.size());
  for (const auto& [name, id] : this->named_images_) {
    result.push_back(RenderGraph::NamedImageEntry { name, id });
  }
  std::sort(
    result.begin(),
    result.end(),
    [](const RenderGraph::NamedImageEntry& a, const RenderGraph::NamedImageEntry& b) {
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
  this->registered_.emplace(id, std::move(entry));
  return id;
}

ImageId RenderGraph::Impl::add_target(vk::Format vk_fmt, vk::ImageUsageFlags usage) {
  hierro::Extent2D ext = this->renderer_->get_extent();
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
    auto& target = this->registered_.at(id);
    target.info.setExtent({ extent.width, extent.height, 1 });
    target.fixed_extent = true;
  }
  return id;
}

ImageId RenderGraph::Impl::add_color_target(Format format, SampleCount samples) {
  ImageId id = this->add_color_target(format);
  auto& target = this->registered_.at(id);
  target.samples = RendererInternal::gpu(*this->renderer_).clamp_sample_count(samples);
  target.info.setSamples(to_vk(target.samples));
  return id;
}

ImageId RenderGraph::Impl::add_depth_target(Format format, SampleCount samples) {
  ImageId id = this->add_depth_target(format);
  auto& target = this->registered_.at(id);
  target.samples = RendererInternal::gpu(*this->renderer_).clamp_sample_count(samples);
  target.info.setSamples(to_vk(target.samples));
  return id;
}

ImageId RenderGraph::Impl::add_color_target_scaled(Format format, uint32_t divisor) {
  ImageId id = this->add_color_target(format);
  auto& target = this->registered_.at(id);
  target.extent_divisor = divisor == 0 ? 1u : divisor;
  const auto base = this->renderer_->get_extent();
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
  auto& target = this->registered_.at(id);
  target.extent_divisor = divisor == 0 ? 1u : divisor;
  const auto base = this->renderer_->get_extent();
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
    auto& target = this->registered_.at(id);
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
    auto& target = this->registered_.at(id);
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
  this->registered_buffers_.emplace(id, std::move(entry));
  this->invalidate_schedule();
  return id;
}

void RenderGraph::Impl::bind_image(std::string_view name, ImageId id) {
  if (id == INVALID_IMAGE_ID) {
    this->named_images_.erase(std::string(name));
    return;
  }
  this->named_images_.insert_or_assign(std::string(name), id);
}

std::optional<ImageId> RenderGraph::Impl::find_image(std::string_view name) const {
  const auto found = this->named_images_.find(std::string(name));
  if (found == this->named_images_.end()) {
    return std::nullopt;
  }
  return found->second;
}

void RenderGraph::Impl::bind_buffer(std::string_view name, BufferId id) {
  if (id == INVALID_BUFFER_ID) {
    this->named_buffers_.erase(std::string(name));
    return;
  }
  this->named_buffers_.insert_or_assign(std::string(name), id);
}

std::optional<BufferId> RenderGraph::Impl::find_buffer(std::string_view name) const {
  const auto found = this->named_buffers_.find(std::string(name));
  if (found == this->named_buffers_.end()) {
    return std::nullopt;
  }
  return found->second;
}

Format RenderGraph::Impl::image_format(ImageId id) const {
  if (id == SWAPCHAIN_ID) {
    return from_vk(RendererInternal::color_format(*this->renderer_));
  }
  const auto* entry = this->find(id);
  return entry ? from_vk(entry->info.format) : Format::eUndefined;
}

SampleCount RenderGraph::Impl::image_samples(ImageId id) const {
  if (id == INVALID_IMAGE_ID || id == SWAPCHAIN_ID) {
    return SampleCount::e1;
  }
  const auto* entry = this->find(id);
  return entry ? entry->samples : SampleCount::e1;
}

std::optional<hierro::Extent2D> RenderGraph::Impl::image_extent(ImageId id) const {
  if (id == INVALID_IMAGE_ID || id == SWAPCHAIN_ID) {
    return std::nullopt;
  }
  const auto* entry = this->find(id);
  if (!entry || !entry->fixed_extent) {
    return std::nullopt;
  }
  return hierro::Extent2D { entry->info.extent.width, entry->info.extent.height };
}

void RenderGraph::Impl::export_image(ImageId id) {
  this->exported_images_.insert(id);
  this->invalidate_schedule();
}

void RenderGraph::Impl::export_buffer(BufferId id) {
  this->exported_buffers_.insert(id);
  this->invalidate_schedule();
}

} // namespace hierro

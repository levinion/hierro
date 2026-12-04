#include "hierro/render/render_graph.hpp"
#include "hierro/render/vulkan/vulkan_internal.hpp"
#include "hierro/render/vulkan/format.hpp"
#include "hierro/render/vulkan/image.hpp"
#include "hierro/render/vulkan/render_graph_internal.hpp"
#include "hierro/render/vulkan/renderer_internal.hpp"
#include "hierro/core/types.hpp"
#include <algorithm>
#include <format>
#include <set>
#include <spdlog/spdlog.h>
#include "hierro/render/renderer.hpp"
#include "hierro/render/vulkan/device.hpp"
#include "hierro/core/status.hpp"
#include "hierro/render/vulkan/vk_result.hpp"

namespace hierro {

bool RenderGraph::Impl::is_initialized(ImageId id) const {
  return this->initialized_images_.contains(id);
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
  auto* entry = this->find(id);
  if (!entry) {
    return "image" + std::to_string(id.id);
  }
  return entry->name + "(id=" + std::to_string(id.id) + ")";
}

std::string RenderGraph::Impl::describe(BufferId id) const {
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

namespace {
  bool is_write_access(vk::AccessFlags2 a) {
    return (
             a
             & (vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eDepthStencilAttachmentWrite | vk::AccessFlagBits2::eShaderWrite | vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eMemoryWrite | vk::AccessFlagBits2::eHostWrite)
           )
      != vk::AccessFlagBits2::eNone;
  }

  bool is_read_access(vk::AccessFlags2 a) {
    return (
             a
             & (vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eTransferRead | vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eHostRead)
           )
      != vk::AccessFlagBits2::eNone;
  }

  bool attachment_loads(const Pass::Impl& impl, ImageId id) {
    if (auto it = impl.depth_attachments.find(id); it != impl.depth_attachments.end()) {
      return it->second.load_op == LoadOp::eLoad;
    }
    if (auto it = impl.color_attachments.find(id); it != impl.color_attachments.end()) {
      return it->second.load_op == LoadOp::eLoad;
    }
    return id != SWAPCHAIN_ID && impl.preserve;
  }
} // namespace

std::optional<vk::ImageMemoryBarrier2> RenderGraph::Impl::transition_barrier(
  const ImageTracingState& cur,
  const ImageTracingState& exp,
  vk::Image image,
  vk::ImageSubresourceRange range,
  vk::PipelineStageFlags2 fallback_src_stage
) {
  bool RAW = is_write_access(cur.access) && is_read_access(exp.access);
  bool WAR = is_read_access(cur.access) && is_write_access(exp.access);
  bool WAW = is_write_access(cur.access) && is_write_access(exp.access);
  // A write published to one reader may not be visible to a later read scope.
  bool new_read_scope = is_read_access(cur.access) && !is_write_access(cur.access)
    && is_read_access(exp.access) && !is_write_access(exp.access)
    && ((cur.stage & exp.stage) != exp.stage || (cur.access & exp.access) != exp.access);
  if (cur.layout == exp.layout && !RAW && !WAR && !WAW && !new_read_scope) {
    return std::nullopt;
  }
  return vk::ImageMemoryBarrier2()
    .setImage(image)
    .setSrcStageMask(
      new_read_scope
        ? vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eAllCommands)
        : (cur.stage == vk::PipelineStageFlagBits2::eNone ? fallback_src_stage : cur.stage)
    )
    .setDstStageMask(exp.stage)
    .setSrcAccessMask(
      new_read_scope ? vk::AccessFlags2(vk::AccessFlagBits2::eMemoryWrite) : cur.access
    )
    .setDstAccessMask(exp.access)
    .setOldLayout(cur.layout)
    .setNewLayout(exp.layout)
    .setSubresourceRange(range);
}

std::optional<vk::BufferMemoryBarrier2> transition_buffer_barrier(
  const RenderGraph::Impl::BufferTracingState& cur,
  const RenderGraph::Impl::BufferTracingState& exp,
  vk::Buffer buffer
) {
  bool RAW = is_write_access(cur.access) && is_read_access(exp.access);
  bool WAR = is_read_access(cur.access) && is_write_access(exp.access);
  bool WAW = is_write_access(cur.access) && is_write_access(exp.access);
  bool new_read_scope = is_read_access(cur.access) && !is_write_access(cur.access)
    && is_read_access(exp.access) && !is_write_access(exp.access)
    && ((cur.stage & exp.stage) != exp.stage || (cur.access & exp.access) != exp.access);
  if (!RAW && !WAR && !WAW && !new_read_scope) {
    return std::nullopt;
  }
  return vk::BufferMemoryBarrier2()
    .setSrcStageMask(
      new_read_scope ? vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eAllCommands) : cur.stage
    )
    .setDstStageMask(exp.stage)
    .setSrcAccessMask(
      new_read_scope ? vk::AccessFlags2(vk::AccessFlagBits2::eMemoryWrite) : cur.access
    )
    .setDstAccessMask(exp.access)
    .setSrcQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
    .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
    .setBuffer(buffer)
    .setOffset(0)
    .setSize(VK_WHOLE_SIZE);
}

hierro::Status RenderGraph::Impl::ensure_schedule() {
  if (!this->schedule_dirty_) {
    return hierro::Ok();
  }
  const size_t count = this->passes_.size();
  std::vector<bool> active(count, false);
  size_t active_count = 0;
  std::unordered_map<Pass*, size_t> indices;
  for (size_t i = 0; i < count; ++i) {
    auto& impl = PassInternal::get(*this->passes_[i]);
    indices.emplace(this->passes_[i].get(), i);
    if (impl.enabled) {
      active[i] = true;
      ++active_count;
    }
  }

  std::vector<std::unordered_set<size_t>> outgoing(count);
  std::vector<size_t> indegree(count, 0);
  auto add_edge = [&](size_t from, size_t to) {
    if (outgoing[from].insert(to).second) {
      ++indegree[to];
    }
  };
  auto topological_order = [&] {
    auto remaining = indegree;
    std::set<size_t> ready;
    for (size_t i = 0; i < count; ++i) {
      if (active[i] && remaining[i] == 0) {
        ready.insert(i);
      }
    }
    std::vector<size_t> order;
    order.reserve(active_count);
    while (!ready.empty()) {
      size_t i = *ready.begin(); // Stable insertion order for independent passes.
      ready.erase(ready.begin());
      order.push_back(i);
      for (auto next : outgoing[i]) {
        if (--remaining[next] == 0) {
          ready.insert(next);
        }
      }
    }
    return order;
  };

  for (size_t i = 0; i < count; ++i) {
    if (!active[i]) {
      continue;
    }
    for (auto* dependency : PassInternal::get(*this->passes_[i]).dependencies) {
      auto it = indices.find(dependency);
      if (it == indices.end()) {
        return hierro::InvalidArgument(
          "pass '" + this->passes_[i]->name + "' depends on a foreign pass"
        );
      }
      if (!active[it->second]) {
        continue; // Disabling an optional pass also disables edges pointing at it.
      }
      add_edge(it->second, i);
    }
  }
  if (topological_order().size() != active_count) {
    return hierro::InvalidArgument("render graph contains a pass dependency cycle");
  }

  // Only explicit paths may reverse resource hazards' declaration order.
  std::vector<std::unordered_set<size_t>> explicit_successors(count);
  for (size_t i = 0; i < count; ++i) {
    if (!active[i]) {
      continue;
    }
    std::vector<size_t> pending(outgoing[i].begin(), outgoing[i].end());
    while (!pending.empty()) {
      size_t next = pending.back();
      pending.pop_back();
      if (explicit_successors[i].insert(next).second) {
        pending.insert(pending.end(), outgoing[next].begin(), outgoing[next].end());
      }
    }
  }

  using Access = std::pair<size_t, bool>; // pass index, writes?
  std::unordered_map<ImageId, std::vector<Access>> accesses;
  for (size_t i = 0; i < count; ++i) {
    if (!active[i]) {
      continue;
    }
    auto& pass = *this->passes_[i];
    auto& impl = PassInternal::get(pass);
    std::unordered_set<ImageId> seen;
    for (auto id : impl.image_reads) {
      if (seen.insert(id).second) {
        accesses[id].emplace_back(i, false);
      }
    }
    for (auto id : impl.image_writes) {
      if (std::ranges::contains(impl.image_reads, id)) {
        return hierro::InvalidArgument(
          "pass '" + pass.name + "' reads and writes " + this->describe(id)
          + " (attachment/storage feedback is unsupported)"
        );
      }
      if (seen.insert(id).second) {
        accesses[id].emplace_back(i, true);
      }
    }
  }

  struct BufferUse {
    size_t pass = 0;
    bool read = false;
    bool write = false;
  };

  std::unordered_map<BufferId, std::vector<BufferUse>> buffer_uses;
  for (size_t i = 0; i < count; ++i) {
    if (!active[i]) {
      continue;
    }
    auto& pass = *this->passes_[i];
    auto& impl = PassInternal::get(pass);
    std::unordered_set<BufferId> ids;
    for (auto id : impl.buffer_reads) {
      if (!this->find_buffer(id)) {
        return hierro::InvalidArgument(
          "pass '" + pass.name + "' reads " + this->describe(id) + " which was not registered"
        );
      }
      ids.insert(id);
    }
    for (auto id : impl.buffer_writes) {
      if (!this->find_buffer(id)) {
        return hierro::InvalidArgument(
          "pass '" + pass.name + "' writes " + this->describe(id) + " which was not registered"
        );
      }
      ids.insert(id);
    }
    for (auto id : ids) {
      buffer_uses[id].push_back(
        BufferUse {
          i,
          std::ranges::contains(impl.buffer_reads, id),
          std::ranges::contains(impl.buffer_writes, id),
        }
      );
    }
  }

  for (const auto& [id, uses] : accesses) {
    for (size_t a = 0; a < uses.size(); ++a) {
      for (size_t b = a + 1; b < uses.size(); ++b) {
        if (!uses[a].second && !uses[b].second) {
          continue;
        }
        auto earlier = uses[a].first;
        auto later = uses[b].first;
        if (explicit_successors[later].contains(earlier)) {
          add_edge(later, earlier);
        } else {
          add_edge(earlier, later);
        }
      }
    }
  }
  for (const auto& [id, uses] : buffer_uses) {
    for (size_t a = 0; a < uses.size(); ++a) {
      for (size_t b = a + 1; b < uses.size(); ++b) {
        if (!uses[a].write && !uses[b].write) {
          continue;
        }
        auto earlier = uses[a].pass;
        auto later = uses[b].pass;
        if (explicit_successors[later].contains(earlier)) {
          add_edge(later, earlier);
        } else {
          add_edge(earlier, later);
        }
      }
    }
  }

  auto order = topological_order();
  if (order.size() != active_count) {
    return hierro::InvalidArgument("render graph contains a resource dependency cycle");
  }

  std::vector<size_t> topo_position(count, 0);
  for (size_t position = 0; position < order.size(); ++position) {
    topo_position[order[position]] = position;
  }

  std::unordered_set<size_t> roots;
  for (size_t i = 0; i < count; ++i) {
    if (!active[i]) {
      continue;
    }
    auto& impl = PassInternal::get(*this->passes_[i]);
    for (auto id : impl.image_writes) {
      if (id == SWAPCHAIN_ID || this->exported_images_.contains(id)) {
        roots.insert(i);
      }
    }
    for (auto id : impl.buffer_writes) {
      if (this->exported_buffers_.contains(id)) {
        roots.insert(i);
      }
    }
  }

  std::vector<bool> keep(count, false);
  if (roots.empty()) {
    // Headless/offscreen graphs without explicit roots keep all enabled passes.
    for (size_t i = 0; i < count; ++i) {
      keep[i] = active[i];
    }
  } else {
    std::vector<std::unordered_set<size_t>> predecessors(count);
    for (size_t i = 0; i < count; ++i) {
      if (!active[i]) {
        continue;
      }
      for (auto* dependency : PassInternal::get(*this->passes_[i]).dependencies) {
        auto it = indices.find(dependency);
        if (it != indices.end() && active[it->second]) {
          predecessors[i].insert(it->second);
        }
      }
    }

    std::unordered_map<ImageId, std::vector<size_t>> image_readers;
    std::unordered_map<ImageId, std::vector<size_t>> image_writers;
    std::unordered_map<BufferId, std::vector<size_t>> buffer_readers;
    std::unordered_map<BufferId, std::vector<size_t>> buffer_writers;
    for (size_t i = 0; i < count; ++i) {
      if (!active[i]) {
        continue;
      }
      auto& impl = PassInternal::get(*this->passes_[i]);
      for (auto id : impl.image_reads) {
        image_readers[id].push_back(i);
      }
      for (auto id : impl.image_writes) {
        image_writers[id].push_back(i);
        if (attachment_loads(impl, id)) {
          image_readers[id].push_back(i);
        }
      }
      for (auto id : impl.buffer_reads) {
        buffer_readers[id].push_back(i);
      }
      for (auto id : impl.buffer_writes) {
        buffer_writers[id].push_back(i);
      }
    }

    auto link_producers = [&](const auto& readers, const auto& writers) {
      for (const auto& [id, read_passes] : readers) {
        auto writer_it = writers.find(id);
        if (writer_it == writers.end()) {
          continue;
        }
        for (auto reader : read_passes) {
          std::optional<size_t> producer;
          for (auto writer : writer_it->second) {
            if (topo_position[writer] >= topo_position[reader]) {
              continue;
            }
            if (!producer || topo_position[writer] > topo_position[*producer]) {
              producer = writer;
            }
          }
          if (producer) {
            predecessors[reader].insert(*producer);
          }
        }
      }
    };
    link_producers(image_readers, image_writers);
    link_producers(buffer_readers, buffer_writers);

    std::vector<size_t> stack(roots.begin(), roots.end());
    while (!stack.empty()) {
      size_t pass = stack.back();
      stack.pop_back();
      if (keep[pass]) {
        continue;
      }
      keep[pass] = true;
      for (auto predecessor : predecessors[pass]) {
        stack.push_back(predecessor);
      }
    }
  }

  std::vector<Pass*> ordered;
  ordered.reserve(active_count);
  for (auto i : order) {
    if (keep[i]) {
      ordered.push_back(this->passes_[i].get());
    }
  }
  this->scheduled_passes_ = std::move(ordered);
  this->schedule_dirty_ = false;
  return hierro::Ok();
}

hierro::StatusOr<RenderGraph::Impl::FramePlan>
RenderGraph::Impl::build_frame_plan(Image* swapchain_image) {
  RETURN_IF_ERROR(this->ensure_schedule());

  FramePlan plan;
  plan.next_image_states = this->current_image_states_;
  plan.next_buffer_states = this->current_buffer_states_;
  plan.next_swapchain_states = this->swapchain_states_;
  plan.next_initialized_images = this->initialized_images_;
  plan.passes.reserve(this->scheduled_passes_.size());

  std::unordered_map<ImageId, Image*> table;
  if (swapchain_image) {
    table[SWAPCHAIN_ID] = swapchain_image;
  }
  for (auto& [id, entry] : this->registered_) {
    if (auto* image = entry.borrowed ? entry.borrowed : entry.owned.get()) {
      table[id] = image;
    }
  }

  for (auto* pass : this->scheduled_passes_) {
    FramePlan::PassPlan pass_plan;
    pass_plan.pass = pass;
    auto& pass_impl = PassInternal::get(*pass);
    if (!pass_impl.is_compute) {
      ASSIGN_OR_RETURN(
        pass_plan.extent,
        this->resolve_pass_extent(*pass, table, this->renderer_->get_extent())
      );
    }

    if (std::ranges::contains(PassInternal::get(*pass).image_reads, SWAPCHAIN_ID)) {
      return hierro::Unsupported("pass '" + pass->name + "' reads SWAPCHAIN_ID (unsupported)");
    }
    if (
      PassInternal::get(*pass).is_compute
      && std::ranges::contains(PassInternal::get(*pass).image_writes, SWAPCHAIN_ID)
    ) {
      return hierro::InvalidArgument("compute pass '" + pass->name + "' writes SWAPCHAIN_ID");
    }
    vk::PipelineStageFlags2 read_stage = PassInternal::get(*pass).is_compute
      ? vk::PipelineStageFlagBits2::eComputeShader
      : vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eFragmentShader;

    // Deterministic expected-state order: read order, then write order, with
    // duplicate accesses merged in place.
    std::vector<std::pair<ImageId, ImageTracingState>> expected;
    std::unordered_map<ImageId, size_t> expected_indices;
    auto merge_expected = [&](ImageId id, const ImageTracingState& state) {
      auto [it, inserted] = expected_indices.try_emplace(id, expected.size());
      if (inserted) {
        expected.emplace_back(id, state);
        return;
      }
      auto& merged = expected[it->second].second;
      merged.stage |= state.stage;
      merged.access |= state.access;
    };

    for (auto id : PassInternal::get(*pass).image_reads) {
      auto* entry = this->find(id);
      if (!entry) {
        return hierro::InvalidArgument(
          "pass '" + pass->name + "' reads " + this->describe(id) + " which was not registered"
        );
      }
      if (!(entry->info.usage & vk::ImageUsageFlagBits::eSampled)) {
        return hierro::InvalidArgument(
          "pass '" + pass->name + "' samples " + this->describe(id) + " but it lacks eSampled usage"
        );
      }
      merge_expected(
        id,
        ImageTracingState { read_stage,
                            vk::AccessFlagBits2::eShaderRead,
                            vk::ImageLayout::eShaderReadOnlyOptimal }
      );
    }

    uint32_t depth_targets = 0;
    for (auto id : PassInternal::get(*pass).image_writes) {
      if (id == SWAPCHAIN_ID) {
        vk::AccessFlags2 swapchain_access = vk::AccessFlagBits2::eColorAttachmentWrite;
        auto color_it = pass_impl.color_attachments.find(SWAPCHAIN_ID);
        if (
          color_it != pass_impl.color_attachments.end() && color_it->second.load_op == LoadOp::eLoad
        ) {
          swapchain_access |= vk::AccessFlagBits2::eColorAttachmentRead;
        }
        merge_expected(
          id,
          ImageTracingState { vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                              swapchain_access,
                              vk::ImageLayout::eColorAttachmentOptimal }
        );
        continue;
      }
      auto* entry = this->find(id);
      if (!entry) {
        return hierro::InvalidArgument(
          "pass '" + pass->name + "' writes " + this->describe(id) + " which was not registered"
        );
      }
      if (entry->borrowed) {
        return hierro::InvalidArgument(
          "pass '" + pass->name + "' writes '" + entry->name + "' (imported, read-only)"
        );
      }
      bool is_depth = is_depth_vk_format(entry->info.format);
      bool loads_attachment = attachment_loads(pass_impl, id);
      if (!pass_impl.is_compute && is_depth) {
        if (++depth_targets > 1) {
          return hierro::InvalidArgument("pass writes multiple depth targets");
        }
      }
      vk::PipelineStageFlags2 write_stage;
      vk::AccessFlags2 write_access;
      vk::ImageLayout write_layout;
      if (PassInternal::get(*pass).is_compute) {
        if (is_depth || !(entry->info.usage & vk::ImageUsageFlagBits::eStorage)) {
          return hierro::InvalidArgument(
            "compute pass '" + pass->name + "' writes " + this->describe(id)
            + " without a compatible storage image"
          );
        }
        write_stage = vk::PipelineStageFlagBits2::eComputeShader;
        write_access = vk::AccessFlagBits2::eShaderWrite;
        write_layout = vk::ImageLayout::eGeneral;
      } else if (is_depth) {
        if (!(entry->info.usage & vk::ImageUsageFlagBits::eDepthStencilAttachment)) {
          return hierro::InvalidArgument(
            "graphics pass '" + pass->name + "' writes depth target " + this->describe(id)
            + " without depth-attachment usage"
          );
        }
        write_stage = vk::PipelineStageFlagBits2::eEarlyFragmentTests
          | vk::PipelineStageFlagBits2::eLateFragmentTests;
        write_access = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
        if (loads_attachment) {
          write_access |= vk::AccessFlagBits2::eDepthStencilAttachmentRead;
        }
        write_layout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
      } else {
        if (!(entry->info.usage & vk::ImageUsageFlagBits::eColorAttachment)) {
          return hierro::InvalidArgument(
            "graphics pass '" + pass->name + "' writes " + this->describe(id)
            + " without color-attachment usage"
          );
        }
        write_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
        write_access = vk::AccessFlagBits2::eColorAttachmentWrite;
        if (loads_attachment) {
          write_access |= vk::AccessFlagBits2::eColorAttachmentRead;
        }
        write_layout = vk::ImageLayout::eColorAttachmentOptimal;
      }
      merge_expected(id, ImageTracingState { write_stage, write_access, write_layout });
    }

    for (auto& [id, exp] : expected) {
      if (id == SWAPCHAIN_ID) {
        if (!swapchain_image) {
          return hierro::FailedPrecondition(
            "pass '" + pass->name
            + "' writes SWAPCHAIN_ID but renderer is headless "
              "(no swapchain image). Render to a normal ImageId instead."
          );
        }
        auto& cur = plan.next_swapchain_states[swapchain_image->image];
        if (
          auto barrier = transition_barrier(
            cur,
            exp,
            swapchain_image->image,
            swapchain_image->image_view_info.subresourceRange,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput
          )
        ) {
          pass_plan.image_barriers.push_back(*barrier);
        }
        cur = exp;
        continue;
      }

      auto* entry = this->find(id);
      if (!entry) {
        return hierro::Internal("missing image entry for barrier: " + this->describe(id));
      }
      Image* image = entry->borrowed ? entry->borrowed : entry->owned.get();
      if (!image) {
        return hierro::Internal("missing image handle for barrier: " + this->describe(id));
      }
      vk::ImageSubresourceRange range = image->image_view_info.subresourceRange;
      if (has_stencil_vk_format(image->image_view_info.format)) {
        range.aspectMask |= vk::ImageAspectFlagBits::eStencil;
      }
      auto& cur =
        plan.next_image_states.try_emplace(id, entry->initial_state.value_or(ImageTracingState {}))
          .first->second;
      bool read_only_pair = cur.layout == exp.layout && is_read_access(cur.access)
        && !is_write_access(cur.access) && is_read_access(exp.access)
        && !is_write_access(exp.access);
      if (
        auto barrier =
          transition_barrier(cur, exp, image->image, range, vk::PipelineStageFlagBits2::eTopOfPipe)
      ) {
        pass_plan.image_barriers.push_back(*barrier);
      }
      if (read_only_pair) {
        cur.stage |= exp.stage;
        cur.access |= exp.access;
      } else {
        cur = exp;
      }
    }

    vk::PipelineStageFlags2 buffer_stage = pass_impl.is_compute
      ? vk::PipelineStageFlagBits2::eComputeShader
      : vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eFragmentShader;
    std::vector<std::pair<BufferId, BufferTracingState>> expected_buffers;
    std::unordered_map<BufferId, size_t> expected_buffer_indices;
    auto merge_expected_buffer = [&](BufferId id, const BufferTracingState& state) {
      auto [it, inserted] = expected_buffer_indices.try_emplace(id, expected_buffers.size());
      if (inserted) {
        expected_buffers.emplace_back(id, state);
        return;
      }
      auto& merged = expected_buffers[it->second].second;
      merged.stage |= state.stage;
      merged.access |= state.access;
    };
    for (auto id : pass_impl.buffer_reads) {
      if (!this->find_buffer(id)) {
        return hierro::InvalidArgument(
          "pass '" + pass->name + "' reads " + this->describe(id) + " which was not registered"
        );
      }
      merge_expected_buffer(
        id,
        BufferTracingState { buffer_stage, vk::AccessFlagBits2::eShaderRead }
      );
    }
    for (auto id : pass_impl.buffer_writes) {
      if (!this->find_buffer(id)) {
        return hierro::InvalidArgument(
          "pass '" + pass->name + "' writes " + this->describe(id) + " which was not registered"
        );
      }
      merge_expected_buffer(
        id,
        BufferTracingState { buffer_stage, vk::AccessFlagBits2::eShaderWrite }
      );
    }
    for (auto& [id, exp] : expected_buffers) {
      auto* entry = this->find_buffer(id);
      if (!entry) {
        return hierro::Internal("missing buffer entry for barrier: " + this->describe(id));
      }
      if (!entry->buffer) {
        return hierro::NotInitialized("buffer " + this->describe(id) + " has no native handle");
      }
      auto& cur = plan.next_buffer_states.try_emplace(id, entry->initial_state).first->second;
      bool read_only_pair = is_read_access(cur.access) && !is_write_access(cur.access)
        && is_read_access(exp.access) && !is_write_access(exp.access);
      if (auto barrier = transition_buffer_barrier(cur, exp, entry->buffer)) {
        pass_plan.buffer_barriers.push_back(*barrier);
      }
      if (read_only_pair) {
        cur.stage |= exp.stage;
        cur.access |= exp.access;
      } else {
        cur = exp;
      }
    }

    for (auto id : pass_impl.image_writes) {
      if (id != SWAPCHAIN_ID) {
        plan.next_initialized_images.insert(id);
      }
    }
    plan.passes.push_back(std::move(pass_plan));
  }

  if (swapchain_image) {
    auto& cur = plan.next_swapchain_states[swapchain_image->image];
    const ImageTracingState present {
      vk::PipelineStageFlagBits2::eBottomOfPipe,
      vk::AccessFlagBits2::eNone,
      vk::ImageLayout::ePresentSrcKHR,
    };
    if (
      auto barrier = transition_barrier(
        cur,
        present,
        swapchain_image->image,
        swapchain_image->image_view_info.subresourceRange,
        vk::PipelineStageFlagBits2::eTopOfPipe
      )
    ) {
      plan.present_barrier = *barrier;
    }
    cur = present;
  }

  return plan;
}

hierro::StatusOr<hierro::Extent2D> RenderGraph::Impl::resolve_pass_extent(
  const Pass& pass,
  const std::unordered_map<ImageId, Image*>& table,
  hierro::Extent2D fallback
) const {
  std::optional<hierro::Extent2D> extent;
  for (auto id : PassInternal::get(pass).image_writes) {
    hierro::Extent2D current = fallback;
    if (id != SWAPCHAIN_ID) {
      if (!table.contains(id)) {
        return hierro::Internal("missing image for pass extent: " + this->describe(id));
      }
      const auto* entry = this->find(id);
      if (!entry) {
        return hierro::Internal("missing image info for pass extent: " + this->describe(id));
      }
      if (entry->fixed_extent) {
        current = { entry->info.extent.width, entry->info.extent.height };
      } else {
        const uint32_t divisor = std::max(1u, entry->extent_divisor);
        current = {
          std::max(1u, fallback.width / divisor),
          std::max(1u, fallback.height / divisor),
        };
      }
    }
    if (current.width == 0 || current.height == 0) {
      return hierro::Internal("pass '" + pass.name + "' writes a zero-sized target");
    }
    if (!extent) {
      extent = current;
      continue;
    }
    if (extent->width != current.width || extent->height != current.height) {
      return hierro::InvalidArgument(
        std::format(
          "pass '{}' writes targets with different extents: {}x{} vs {}x{}",
          pass.name,
          extent->width,
          extent->height,
          current.width,
          current.height
        )
      );
    }
  }
  return extent.value_or(fallback);
}

hierro::Status RenderGraph::Impl::execute(vk::raii::CommandBuffer& cb, Image* swapchain_image) {
  hierro::Extent2D ext = this->renderer_->get_extent();
  for (auto& [id, entry] : this->registered_) {
    if (entry.borrowed) {
      continue;
    }
    auto& info = entry.info;
    const uint32_t divisor = std::max(1u, entry.extent_divisor);
    const vk::Extent3D cur_ext {
      std::max(1u, ext.width / divisor),
      std::max(1u, ext.height / divisor),
      1,
    };
    if (entry.owned && !entry.fixed_extent) {
      bool need_realloc = false;
      std::string reason;
      if (info.extent.width != cur_ext.width || info.extent.height != cur_ext.height) {
        reason += std::format(
          "extent {}x{} vs {}x{} ",
          info.extent.width,
          info.extent.height,
          cur_ext.width,
          cur_ext.height
        );
        info.setExtent(cur_ext);
        need_realloc = true;
      }
      if (entry.owned->image_view_info.format != info.format) {
        reason += std::format(
          "format {} vs {} ",
          (int)entry.owned->image_view_info.format,
          (int)info.format
        );
        need_realloc = true;
      }
      if (need_realloc) {
        spdlog::debug("realloc {} reason: {}", this->describe(id), reason);
        auto retired = std::move(entry.owned);
        RendererInternal::scheduler(*this->renderer_)
          .defer_release([image = std::move(retired)]() mutable { image.reset(); });
        this->current_image_states_[id] = {};
        this->initialized_images_.erase(id);
      }
    }
    if (!entry.owned) {
      if (!entry.fixed_extent) {
        // The headless extent may have changed after target registration but before its
        // first frame, while there was no allocated image to trigger reallocation.
        info.setExtent(cur_ext);
      }
      spdlog::debug("allocating {} format {}", this->describe(id), (int)info.format);
      ASSIGN_OR_RETURN(entry.owned, Image::init(RendererInternal::gpu(*this->renderer_), info));
      RendererInternal::gpu(*this->renderer_)
        .device->set_name(entry.owned->image, "rt:" + entry.name);
      RendererInternal::gpu(*this->renderer_)
        .device->set_name(*entry.owned->image_view, "rt:" + entry.name + ".view");
      RETURN_IF_ERROR(RendererInternal::refresh_desc(*this->renderer_, id, *entry.owned));
    }
  }

  std::unordered_map<ImageId, Image*> table;
  if (swapchain_image) {
    table[SWAPCHAIN_ID] = swapchain_image;
  }
  for (auto& [id, entry] : this->registered_) {
    if (auto* img = entry.borrowed ? entry.borrowed : entry.owned.get()) {
      table[id] = img;
    }
  }

  ASSIGN_OR_RETURN(auto plan, this->build_frame_plan(swapchain_image));

  VK_RETURN_IF_ERROR(cb.reset());
  VK_RETURN_IF_ERROR(cb.begin({}));
  // Query-pool resets must happen outside dynamic rendering.
  RendererInternal::scheduler(*this->renderer_).reset_occlusion_queries(cb);
  RendererInternal::scheduler(*this->renderer_).reset_gpu_timings(cb);
  RendererInternal::descriptors(*this->renderer_).on_begin_command_buffer(cb);

  // Execution-local initialization view: pass load ops must observe earlier
  // passes in this frame, but persistent initialized_images_ is only committed
  // once cb.end() succeeds.
  std::unordered_set<ImageId> active_initialized = this->initialized_images_;
  for (auto& pass_plan : plan.passes) {
    auto* pass = pass_plan.pass;
    if (!pass_plan.image_barriers.empty() || !pass_plan.buffer_barriers.empty()) {
      cb.pipelineBarrier2(
        vk::DependencyInfo()
          .setImageMemoryBarriers(pass_plan.image_barriers)
          .setBufferMemoryBarriers(pass_plan.buffer_barriers)
      );
    }
    auto& pass_impl = PassInternal::get(*pass);
    const uint32_t timing_index =
      RendererInternal::scheduler(*this->renderer_).begin_gpu_pass(cb, pass->name);
    const hierro::Extent2D pass_extent = pass_impl.is_compute ? ext : pass_plan.extent;
    auto rctx_ptr = RenderContextInternal::create(cb, *this->renderer_, pass_extent, table);
    auto& rctx = *rctx_ptr;
    if (pass_impl.is_compute) {
      if (pass->pipeline) {
        RETURN_IF_ERROR(rctx.bind_pipeline(pass->pipeline));
      }
      if (pass_impl.ctx_callback) {
        RETURN_IF_ERROR(pass_impl.ctx_callback(rctx));
      }
    } else {
      auto info_res = pass_impl.build_rendering_info(rctx, pass_extent, active_initialized);
      if (!info_res.has_value()) {
        return std::unexpected(info_res.error());
      }
      auto info = std::move(*info_res);
      cb.beginRendering(info);
      cb.setViewport(
        0,
        vk::Viewport(0, 0, float(pass_extent.width), float(pass_extent.height), 0, 1)
      );
      cb.setScissor(
        0,
        vk::Rect2D({ 0, 0 }, vk::Extent2D { pass_extent.width, pass_extent.height })
      );
      if (pass->pipeline) {
        RETURN_IF_ERROR(rctx.bind_pipeline(pass->pipeline));
      }
      if (pass_impl.ctx_callback) {
        RETURN_IF_ERROR(pass_impl.ctx_callback(rctx));
      }
      cb.endRendering();
    }
    RendererInternal::scheduler(*this->renderer_).end_gpu_pass(cb, timing_index);
    for (auto id : PassInternal::get(*pass).image_writes) {
      // Swapchain content is initialized for later passes in this frame, but
      // must not leak into the cross-frame initialized_images_ set.
      active_initialized.insert(id);
    }
  }

  RendererInternal::scheduler(*this->renderer_).finish_gpu_timings();
  if (plan.present_barrier) {
    cb.pipelineBarrier2(vk::DependencyInfo {}.setImageMemoryBarriers(*plan.present_barrier));
  }
  VK_RETURN_IF_ERROR(cb.end());

  this->current_image_states_ = std::move(plan.next_image_states);
  this->current_buffer_states_ = std::move(plan.next_buffer_states);
  this->swapchain_states_ = std::move(plan.next_swapchain_states);
  this->initialized_images_ = std::move(plan.next_initialized_images);
  return hierro::Ok();
}

RenderGraph::RenderGraph(Renderer& renderer) : impl_(std::make_unique<Impl>(renderer)) {}

RenderGraph::~RenderGraph() = default;

RenderGraph::Impl& RenderGraphInternal::get(RenderGraph& graph) {
  return *graph.impl_;
}

const RenderGraph::Impl& RenderGraphInternal::get(const RenderGraph& graph) {
  return *graph.impl_;
}

Pass& RenderGraph::add_pass(std::string name) {
  return this->impl_->add_pass(std::move(name));
}

ImageId RenderGraph::add_color_target(Format format) {
  return this->impl_->add_color_target(format);
}

ImageId RenderGraph::add_color_target(Format format, hierro::Extent2D extent) {
  return this->impl_->add_color_target(format, extent);
}

ImageId RenderGraph::add_color_target(Format format, SampleCount samples) {
  return this->impl_->add_color_target(format, samples);
}

ImageId RenderGraph::add_depth_target(Format format, SampleCount samples) {
  return this->impl_->add_depth_target(format, samples);
}

ImageId RenderGraph::add_color_target_scaled(Format format, uint32_t divisor) {
  return this->impl_->add_color_target_scaled(format, divisor);
}

ImageId RenderGraph::add_storage_target(Format format) {
  return this->impl_->add_storage_target(format);
}

ImageId RenderGraph::add_storage_target(Format format, hierro::Extent2D extent) {
  return this->impl_->add_storage_target(format, extent);
}

ImageId RenderGraph::add_depth_target(Format format) {
  return this->impl_->add_depth_target(format);
}

ImageId RenderGraph::add_depth_target(Format format, hierro::Extent2D extent) {
  return this->impl_->add_depth_target(format, extent);
}

ImageId RenderGraph::add_texture(std::string_view name, Texture& texture) {
  return this->impl_->add_texture(name, texture);
}

hierro::StatusOr<ImageId> RenderGraph::add_texture(std::string_view name, TextureHandle handle) {
  auto* texture = this->impl_->renderer_->resources().get(handle);
  if (!texture) {
    return hierro::NotFound("texture handle is invalid");
  }
  return this->impl_->add_texture(name, *texture);
}

BufferId RenderGraph::add_buffer(std::string_view name, Buffer& buffer) {
  return this->impl_->add_buffer(name, buffer);
}

void RenderGraph::bind_image(std::string_view name, ImageId id) {
  this->impl_->bind_image(name, id);
}

std::optional<ImageId> RenderGraph::find_image(std::string_view name) const {
  return this->impl_->find_image(name);
}

void RenderGraph::bind_buffer(std::string_view name, BufferId id) {
  this->impl_->bind_buffer(name, id);
}

std::optional<BufferId> RenderGraph::find_buffer(std::string_view name) const {
  return this->impl_->find_buffer(name);
}

std::optional<hierro::Extent2D> RenderGraph::image_extent(ImageId id) const {
  return this->impl_->image_extent(id);
}

SampleCount RenderGraph::image_samples(ImageId id) const {
  return this->impl_->image_samples(id);
}

void RenderGraph::export_image(ImageId id) {
  this->impl_->export_image(id);
}

void RenderGraph::export_buffer(BufferId id) {
  this->impl_->export_buffer(id);
}

bool RenderGraph::is_initialized(ImageId id) const {
  return this->impl_->is_initialized(id);
}

std::string RenderGraph::describe(ImageId id) const {
  return this->impl_->describe(id);
}

} // namespace hierro

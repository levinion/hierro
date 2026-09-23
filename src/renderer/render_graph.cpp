#include "hierro/renderer/render_graph.hpp"
#include "hierro/renderer/format.hpp"
#include "hierro/renderer/texture.hpp"
#include "hierro/types.hpp"
#include <algorithm>
#include <format>
#include <set>
#include <spdlog/spdlog.h>
#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/device.hpp"
#include "hierro/status.hpp"
#include "renderer/vk_result.hpp"

namespace hierro {
namespace {
  template<typename F>
  class ScopeExit {
  public:
    explicit ScopeExit(F callback) : callback_(std::move(callback)) {}
    ~ScopeExit() {
      if (active_) {
        callback_();
      }
    }
    void release() {
      active_ = false;
    }

  private:
    F callback_;
    bool active_ = true;
  };

  template<typename F>
  ScopeExit(F) -> ScopeExit<F>;
} // namespace

bool RenderGraph::is_initialized(ImageId id) const {
  return this->initialized_images_.contains(id);
}

Pass& RenderGraph::add_pass(std::string name) {
  auto pass = std::make_unique<Pass>(std::move(name));
  pass->renderer_ = this->renderer_;
  this->passes_.emplace_back(std::move(pass));
  return *this->passes_.back();
}

RenderGraph::RegisteredImage* RenderGraph::find(ImageId id) {
  auto it = this->registered_.find(id);
  return it == this->registered_.end() ? nullptr : &it->second;
}

const RenderGraph::RegisteredImage* RenderGraph::find(ImageId id) const {
  auto it = this->registered_.find(id);
  return it == this->registered_.end() ? nullptr : &it->second;
}

Image* RenderGraph::image_of(ImageId id) {
  auto* entry = this->find(id);
  if (!entry) {
    return nullptr;
  }
  return entry->borrowed ? entry->borrowed : entry->owned.get();
}

std::string RenderGraph::describe(ImageId id) const {
  if (id == SWAPCHAIN_ID) {
    return "swapchain";
  }
  auto* entry = this->find(id);
  if (!entry) {
    return "image" + std::to_string(id.id);
  }
  return entry->name + "(id=" + std::to_string(id.id) + ")";
}

ImageId RenderGraph::register_owned(vk::ImageCreateInfo info) {
  ImageId id { this->next_image_id_++ };
  RegisteredImage entry;
  entry.name = "target" + std::to_string(id.id);
  entry.info = info;
  this->registered_.emplace(id, std::move(entry));
  return id;
}

ImageId RenderGraph::add_texture(std::string_view name, Texture& texture) {
  ImageId id { this->next_image_id_++ };
  RegisteredImage entry;
  entry.name = std::string(name);
  entry.info = vk::ImageCreateInfo()
                 .setFormat(texture.image->image_view_info.format)
                 .setUsage(vk::ImageUsageFlagBits::eSampled);
  entry.borrowed = texture.image.get();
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

ImageId RenderGraph::add_target(vk::Format vk_fmt, vk::ImageUsageFlags usage) {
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

ImageId RenderGraph::add_color_target(Format format) {
  vk::Format vk_fmt = to_vk(format);
  if (vk_fmt == vk::Format::eUndefined) {
    vk_fmt = this->renderer_->get_color_format();
  }
  return this->add_target(
    vk_fmt,
    vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled
      | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst
  );
}

ImageId RenderGraph::add_storage_target(Format format) {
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

ImageId RenderGraph::add_storage_target(Format format, hierro::Extent2D extent) {
  ImageId id = this->add_storage_target(format);
  if (extent.width != 0 && extent.height != 0) {
    auto& target = this->registered_.at(id);
    target.info.setExtent({ extent.width, extent.height, 1 });
    target.fixed_extent = true;
  }
  return id;
}

ImageId RenderGraph::add_depth_target(Format format) {
  return this->add_target(
    to_vk(format),
    vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eSampled
  );
}

namespace {
  bool is_write_access(vk::AccessFlags2 a) {
    return (
             a
             & (vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eDepthStencilAttachmentWrite | vk::AccessFlagBits2::eShaderWrite | vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eMemoryWrite)
           )
      != vk::AccessFlagBits2::eNone;
  }

  bool is_read_access(vk::AccessFlags2 a) {
    return (
             a
             & (vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eTransferRead | vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eMemoryRead)
           )
      != vk::AccessFlagBits2::eNone;
  }
} // namespace

std::optional<vk::ImageMemoryBarrier2> RenderGraph::transition_barrier(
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
      new_read_scope ? vk::PipelineStageFlags2(vk::PipelineStageFlagBits2::eAllCommands)
                     : (cur.stage == vk::PipelineStageFlagBits2::eNone ? fallback_src_stage
                                                                        : cur.stage)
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

hierro::StatusOr<std::vector<Pass*>> RenderGraph::schedule() const {
  const size_t count = this->passes_.size();
  std::unordered_map<Pass*, size_t> indices;
  for (size_t i = 0; i < count; ++i) {
    indices.emplace(this->passes_[i].get(), i);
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
      if (remaining[i] == 0) {
        ready.insert(i);
      }
    }
    std::vector<size_t> order;
    order.reserve(count);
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
    for (auto* dependency : this->passes_[i]->dependencies_) {
      auto it = indices.find(dependency);
      if (it == indices.end()) {
        return hierro::InvalidArgument(
          "pass '" + this->passes_[i]->name + "' depends on a foreign pass"
        );
      }
      add_edge(it->second, i);
    }
  }
  if (topological_order().size() != count) {
    return hierro::InvalidArgument("render graph contains a pass dependency cycle");
  }
  // Only explicit paths may reverse resource hazards' declaration order.
  std::vector<std::unordered_set<size_t>> explicit_successors(count);
  for (size_t i = 0; i < count; ++i) {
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
    auto& pass = *this->passes_[i];
    std::unordered_set<ImageId> seen;
    for (auto id : pass.image_reads_) {
      if (seen.insert(id).second) {
        accesses[id].emplace_back(i, false);
      }
    }
    for (auto id : pass.image_writes_) {
      if (std::ranges::contains(pass.image_reads_, id)) {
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
  auto order = topological_order();
  if (order.size() != count) {
    return hierro::InvalidArgument("render graph contains a resource dependency cycle");
  }
  std::vector<Pass*> ordered;
  ordered.reserve(count);
  for (auto i : order) {
    ordered.push_back(this->passes_[i].get());
  }
  return ordered;
}

hierro::Status RenderGraph::compile() {
  ASSIGN_OR_RETURN(auto ordered, this->schedule());
  this->compiled_passes_.clear();
  this->compiled_passes_.reserve(ordered.size());
  for (auto* pass : ordered) {
    pass->image_barriers_.clear();
    std::unordered_map<ImageId, ImageTracingState> exp_img;

    if (std::ranges::contains(pass->image_reads_, SWAPCHAIN_ID)) {
      return hierro::Unsupported("pass '" + pass->name + "' reads SWAPCHAIN_ID (unsupported)");
    }
    if (pass->is_compute_ && std::ranges::contains(pass->image_writes_, SWAPCHAIN_ID)) {
      return hierro::InvalidArgument("compute pass '" + pass->name + "' writes SWAPCHAIN_ID");
    }
    vk::PipelineStageFlags2 read_stage = pass->is_compute_
      ? vk::PipelineStageFlagBits2::eComputeShader
      : vk::PipelineStageFlagBits2::eFragmentShader;

    for (auto id : pass->image_reads_) {
      auto* entry = this->find(id);
      if (!entry) {
        return hierro::InvalidArgument(
          "pass '" + pass->name + "' reads " + this->describe(id) + " which was not registered"
        );
      }
      if (!(entry->info.usage & vk::ImageUsageFlagBits::eSampled)) {
        return hierro::InvalidArgument(
          "pass '" + pass->name + "' samples " + this->describe(id)
          + " but it lacks eSampled usage"
        );
      }
      auto [it, inserted] = exp_img.try_emplace(
        id,
        ImageTracingState {
          read_stage, vk::AccessFlagBits2::eShaderRead, vk::ImageLayout::eShaderReadOnlyOptimal
        }
      );
      if (!inserted) {
        it->second.stage |= read_stage;
        it->second.access |= vk::AccessFlagBits2::eShaderRead;
      }
    }
    for (auto id : pass->image_writes_) {
      if (id == SWAPCHAIN_ID) {
        exp_img[id] = { vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::AccessFlagBits2::eColorAttachmentWrite,
                        vk::ImageLayout::eColorAttachmentOptimal };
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
      vk::PipelineStageFlags2 write_stage;
      vk::AccessFlags2 write_access;
      vk::ImageLayout write_layout;
      if (pass->is_compute_) {
        if (is_depth || !(entry->info.usage & vk::ImageUsageFlagBits::eStorage)) {
          return hierro::InvalidArgument(
            "compute pass '" + pass->name + "' writes " + this->describe(id)
            + " without a compatible storage image"
          );
        }
        write_stage = vk::PipelineStageFlagBits2::eComputeShader;
        write_access = vk::AccessFlagBits2::eShaderWrite;
        write_layout = vk::ImageLayout::eGeneral; // Vulkan storage-image layout.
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
        if (pass->preserve_) {
          write_access |= vk::AccessFlagBits2::eDepthStencilAttachmentRead;
        }
        write_layout = vk::ImageLayout::eDepthAttachmentOptimal;
      } else {
        if (!(entry->info.usage & vk::ImageUsageFlagBits::eColorAttachment)) {
          return hierro::InvalidArgument(
            "graphics pass '" + pass->name + "' writes " + this->describe(id)
            + " without color-attachment usage"
          );
        }
        write_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
        write_access = vk::AccessFlagBits2::eColorAttachmentWrite;
        if (pass->preserve_) {
          write_access |= vk::AccessFlagBits2::eColorAttachmentRead;
        }
        write_layout = vk::ImageLayout::eColorAttachmentOptimal;
      }
      auto [it, inserted] = exp_img.try_emplace(
        id,
        ImageTracingState { write_stage, write_access, write_layout }
      );
      if (!inserted) {
        it->second.stage |= write_stage;
        it->second.access |= write_access;
      }
    }
    for (auto& [id, exp] : exp_img) {
      if (id == SWAPCHAIN_ID) {
        continue; // Swapchain barriers are tracked per acquired image in execute().
      }
      auto& entry = this->registered_.at(id);
      auto& cur = this->current_image_states_
                    .try_emplace(id, entry.initial_state.value_or(ImageTracingState {}))
                    .first->second;
      vk::Format format = entry.borrowed ? entry.borrowed->image_view_info.format : entry.info.format;
      bool is_depth = is_depth_vk_format(format);
      vk::ImageSubresourceRange range = entry.borrowed
        ? entry.borrowed->image_view_info.subresourceRange
        : entry.owned ? entry.owned->image_view_info.subresourceRange
                      : vk::ImageSubresourceRange {
                          is_depth ? vk::ImageAspectFlagBits::eDepth : vk::ImageAspectFlagBits::eColor,
                          0, entry.info.mipLevels, 0, entry.info.arrayLayers,
                        };
      bool read_only_pair = cur.layout == exp.layout && is_read_access(cur.access)
        && !is_write_access(cur.access) && is_read_access(exp.access)
        && !is_write_access(exp.access);
      if (auto b = transition_barrier(
            cur, exp, vk::Image {}, range, vk::PipelineStageFlagBits2::eTopOfPipe
          )) {
        pass->image_barriers_.emplace_back(id, *b);
      }
      // Preserve all prior readers in the scope of the next write.
      if (read_only_pair) {
        cur.stage |= exp.stage;
        cur.access |= exp.access;
      } else {
        cur = exp;
      }
    }
    this->compiled_passes_.push_back(pass);
  }
  return hierro::Ok();
}

hierro::Status RenderGraph::execute(vk::raii::CommandBuffer& cb, Image* swapchain_image) {
  hierro::Extent2D ext = this->renderer_->get_extent();
  vk::Extent3D cur_ext { ext.width, ext.height, 1 };
  for (auto& [id, entry] : this->registered_) {
    if (entry.borrowed) {
      continue;
    }
    auto& info = entry.info;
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
          "format {} vs {} ", (int)entry.owned->image_view_info.format, (int)info.format
        );
        need_realloc = true;
      }
      if (need_realloc) {
        spdlog::debug("realloc {} reason: {}", this->describe(id), reason);
        entry.owned.reset();
        this->current_image_states_[id] = {};
        this->initialized_images_.erase(id);
      }
    }
    if (!entry.owned) {
      if (!entry.fixed_extent && (info.extent.width == 0 || info.extent.height == 0)) {
        info.setExtent(cur_ext);
      }
      spdlog::debug("allocating {} format {}", this->describe(id), (int)info.format);
      ASSIGN_OR_RETURN(entry.owned, Image::init(*this->renderer_, info));
      this->renderer_->device->set_name(entry.owned->image, "rt:" + entry.name);
      this->renderer_->device->set_name(*entry.owned->image_view, "rt:" + entry.name + ".view");
      RETURN_IF_ERROR(this->renderer_->refresh_desc(id, entry.owned->image_view_info));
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
  // Journal touched states for rollback without copying the entire graph.
  std::unordered_map<ImageId, std::optional<ImageTracingState>> previous_image_states;
  std::unordered_map<ImageId, bool> previous_initialized_images;
  auto remember_image = [&](ImageId id) {
    if (id == SWAPCHAIN_ID || previous_image_states.contains(id)) {
      return;
    }
    auto it = this->current_image_states_.find(id);
    previous_image_states.emplace(
      id, it == this->current_image_states_.end() ? std::nullopt
                                                  : std::optional<ImageTracingState>(it->second)
    );
  };
  for (const auto& pass : this->passes_) {
    for (auto id : pass->image_reads_) {
      remember_image(id);
    }
    for (auto id : pass->image_writes_) {
      remember_image(id);
      if (id != SWAPCHAIN_ID) {
        previous_initialized_images.try_emplace(id, this->initialized_images_.contains(id));
      }
    }
  }
  std::optional<ImageTracingState> previous_swapchain_state;
  if (swapchain_image) {
    if (auto it = this->swapchain_states_.find(swapchain_image->image);
        it != this->swapchain_states_.end()) {
      previous_swapchain_state = it->second;
    }
  }
  ScopeExit rollback([&] {
    for (auto& [id, state] : previous_image_states) {
      if (state) {
        this->current_image_states_[id] = *state;
      } else {
        this->current_image_states_.erase(id);
      }
    }
    for (auto& [id, initialized] : previous_initialized_images) {
      if (initialized) {
        this->initialized_images_.insert(id);
      } else {
        this->initialized_images_.erase(id);
      }
    }
    if (swapchain_image) {
      if (previous_swapchain_state) {
        this->swapchain_states_[swapchain_image->image] = *previous_swapchain_state;
      } else {
        this->swapchain_states_.erase(swapchain_image->image);
      }
    }
  });
  // Compile after resize has reset affected image states.
  RETURN_IF_ERROR(this->compile());
  VK_RETURN_IF_ERROR(cb.reset());
  VK_RETURN_IF_ERROR(cb.begin({}));
  this->renderer_->descriptor_heap->bind(cb);
  for (auto pass : this->compiled_passes_) {
    bool uses_swapchain = std::ranges::contains(pass->image_writes_, SWAPCHAIN_ID)
      || std::ranges::contains(pass->image_reads_, SWAPCHAIN_ID);
    if (uses_swapchain && !swapchain_image) {
      return hierro::FailedPrecondition(
        "pass '" + pass->name
        + "' writes/reads SWAPCHAIN_ID but renderer is headless "
          "(no swapchain image). Render to a normal ImageId instead."
      );
    }
    ImageTracingState swap_exp {};
    bool need_swap_exp = false;
    if (uses_swapchain) {
      bool is_write = std::ranges::contains(pass->image_writes_, SWAPCHAIN_ID);
      bool is_read = std::ranges::contains(pass->image_reads_, SWAPCHAIN_ID);
      if (is_write) {
        swap_exp = { vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                     vk::AccessFlagBits2::eColorAttachmentWrite,
                     vk::ImageLayout::eColorAttachmentOptimal };
      } else if (is_read) {
        swap_exp = { vk::PipelineStageFlagBits2::eFragmentShader,
                     vk::AccessFlagBits2::eShaderRead,
                     vk::ImageLayout::eShaderReadOnlyOptimal };
      }
      need_swap_exp = true;
    }
    if (!pass->image_barriers_.empty() || need_swap_exp) {
      std::vector<vk::ImageMemoryBarrier2> ib;
      for (auto& [id, b] : pass->image_barriers_) {
        auto it = table.find(id);
        if (it == table.end()) {
          return hierro::Internal("missing image for barrier: " + this->describe(id));
        }
        b.setImage(it->second->image);
        ib.push_back(b);
      }
      if (need_swap_exp) {
        auto* sw_img = table[SWAPCHAIN_ID];
        auto& cur = this->swapchain_states_[sw_img->image];
        if (
          auto b = transition_barrier(
            cur,
            swap_exp,
            sw_img->image,
            sw_img->image_view_info.subresourceRange,
            vk::PipelineStageFlagBits2::eColorAttachmentOutput
          )
        ) {
          ib.push_back(*b);
          cur = swap_exp;
        }
      }
      vk::DependencyInfo di {};
      di.setImageMemoryBarriers(ib);
      cb.pipelineBarrier2(di);
    }
    {
      RenderContext rctx(cb, *this->renderer_, ext, table);
      if (pass->is_compute_) {
        if (pass->pipeline) {
          RETURN_IF_ERROR(rctx.bind_pipeline(pass->pipeline));
        }
        if (pass->ctx_callback_) {
          RETURN_IF_ERROR(pass->ctx_callback_(rctx));
        }
        this->mark_initialized(pass);
        continue;
      }
      auto info_res = pass->build_rendering_info(rctx);
      if (!info_res.has_value()) {
        return std::unexpected(info_res.error());
      }
      auto info = std::move(*info_res);
      cb.beginRendering(info);
      cb.setViewport(0, vk::Viewport(0, 0, float(ext.width), float(ext.height), 0, 1));
      cb.setScissor(0, vk::Rect2D({ 0, 0 }, vk::Extent2D { ext.width, ext.height }));
      if (pass->pipeline) {
        RETURN_IF_ERROR(rctx.bind_pipeline(pass->pipeline));
      }
      if (pass->ctx_callback_) {
        RETURN_IF_ERROR(pass->ctx_callback_(rctx));
      }
      cb.endRendering();
      this->mark_initialized(pass);
    }
  }
  if (!swapchain_image) {
    VK_RETURN_IF_ERROR(cb.end());
    rollback.release();
    return hierro::Ok();
  }
  auto* sw = table[SWAPCHAIN_ID];
  {
    auto& cur = this->swapchain_states_[sw->image];
    ImageTracingState exp_present { vk::PipelineStageFlagBits2::eBottomOfPipe,
                                    vk::AccessFlagBits2::eNone,
                                    vk::ImageLayout::ePresentSrcKHR };
    if (
      auto b = transition_barrier(
        cur,
        exp_present,
        sw->image,
        sw->image_view_info.subresourceRange,
        vk::PipelineStageFlagBits2::eTopOfPipe
      )
    ) {
      cb.pipelineBarrier2(vk::DependencyInfo {}.setImageMemoryBarriers(*b));
    }
    cur = exp_present;
  }
  VK_RETURN_IF_ERROR(cb.end());
  rollback.release();
  return hierro::Ok();
}

} // namespace hierro

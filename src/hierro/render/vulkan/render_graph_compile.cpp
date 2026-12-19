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
#include <unordered_map>
#include <unordered_set>
#include <format>
#include <functional>
#include <map>
#include <set>

namespace hierro {

namespace {
  bool is_write_access(vk::AccessFlags2 a) {
    return (
             a
             & (vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eDepthStencilAttachmentWrite | vk::AccessFlagBits2::eShaderWrite | vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eMemoryWrite | vk::AccessFlagBits2::eHostWrite)
           )
      != vk::AccessFlagBits2::eNone;
  }

  vk::AccessFlags2 write_bits_only(vk::AccessFlags2 a) {
    return a
      & (vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eDepthStencilAttachmentWrite | vk::AccessFlagBits2::eShaderWrite | vk::AccessFlagBits2::eTransferWrite | vk::AccessFlagBits2::eMemoryWrite | vk::AccessFlagBits2::eHostWrite);
  }

  bool is_read_access(vk::AccessFlags2 a) {
    return (
             a
             & (vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eTransferRead | vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eIndirectCommandRead | vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eHostRead)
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
    return id != ImageId::swapchain() && impl.preserve;
  }

  // A transient target is only aliasable when its first frame access fully
  // overwrites it (no prior-frame dependency).
  bool first_access_clean_overwrite(const Pass::Impl& impl, ImageId id) {
    if (impl.is_copy) {
      return impl.copy_dst == id && !std::ranges::contains(impl.image_reads, id);
    }
    if (impl.preserve) {
      return false;
    }
    if (impl.is_compute) {
      return std::ranges::contains(impl.image_writes, id);
    }
    if (auto it = impl.color_attachments.find(id); it != impl.color_attachments.end()) {
      return it->second.load_op == LoadOp::eClear || it->second.load_op == LoadOp::eDontCare;
    }
    if (auto it = impl.depth_attachments.find(id); it != impl.depth_attachments.end()) {
      return it->second.load_op == LoadOp::eClear || it->second.load_op == LoadOp::eDontCare;
    }
    return std::ranges::contains(impl.image_writes, id);
  }
} // namespace

std::optional<vk::ImageMemoryBarrier2> RenderGraph::Impl::transition_barrier(
  const ImageTracingState& cur,
  const ImageTracingState& exp,
  vk::Image image,
  vk::ImageSubresourceRange range,
  vk::PipelineStageFlags2 fallback_src_stage
) {
  const bool RAW = is_write_access(cur.access) && is_read_access(exp.access);
  const bool WAR = !is_write_access(cur.access) && is_read_access(cur.access)
    && is_write_access(exp.access);
  const bool WAW = is_write_access(cur.access) && is_write_access(exp.access);
  // A write published to one reader may not be visible to a later read scope.
  const bool new_read_scope = is_read_access(cur.access) && !is_write_access(cur.access)
    && is_read_access(exp.access) && !is_write_access(exp.access)
    && ((cur.stage & exp.stage) != exp.stage || (cur.access & exp.access) != exp.access);
  if (cur.layout == exp.layout && !RAW && !WAR && !WAW && !new_read_scope) {
    return std::nullopt;
  }
  if (
    new_read_scope
    && (cur.last_write_stage == vk::PipelineStageFlagBits2::eNone
        || cur.last_write_access == vk::AccessFlagBits2::eNone)
    && cur.layout == exp.layout
  ) {
    return std::nullopt;
  }

  vk::PipelineStageFlags2 src_stage = cur.stage;
  vk::AccessFlags2 src_access = cur.access;
  if (new_read_scope) {
    if (cur.last_write_stage != vk::PipelineStageFlagBits2::eNone) {
      src_stage = cur.last_write_stage;
    } else if (src_stage == vk::PipelineStageFlagBits2::eNone) {
      src_stage = fallback_src_stage;
    }
    src_access = cur.last_write_access;
  } else {
    if (src_stage == vk::PipelineStageFlagBits2::eNone) {
      src_stage = fallback_src_stage;
    }
    if (WAR) {
      src_access = vk::AccessFlagBits2::eNone;
    }
  }

  return vk::ImageMemoryBarrier2()
    .setImage(image)
    .setSrcStageMask(src_stage)
    .setDstStageMask(exp.stage)
    .setSrcAccessMask(src_access)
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
  const bool RAW = is_write_access(cur.access) && is_read_access(exp.access);
  const bool WAR = !is_write_access(cur.access) && is_read_access(cur.access)
    && is_write_access(exp.access);
  const bool WAW = is_write_access(cur.access) && is_write_access(exp.access);
  const bool new_read_scope = is_read_access(cur.access) && !is_write_access(cur.access)
    && is_read_access(exp.access) && !is_write_access(exp.access)
    && ((cur.stage & exp.stage) != exp.stage || (cur.access & exp.access) != exp.access);
  if (!RAW && !WAR && !WAW && !new_read_scope) {
    return std::nullopt;
  }
  if (
    new_read_scope
    && (cur.last_write_stage == vk::PipelineStageFlagBits2::eNone
        || cur.last_write_access == vk::AccessFlagBits2::eNone)
  ) {
    return std::nullopt;
  }

  vk::PipelineStageFlags2 src_stage = cur.stage;
  vk::AccessFlags2 src_access = cur.access;
  if (new_read_scope) {
    src_stage = cur.last_write_stage;
    src_access = cur.last_write_access;
  } else if (WAR) {
    src_access = vk::AccessFlagBits2::eNone;
  }
  return vk::BufferMemoryBarrier2()
    .setSrcStageMask(src_stage)
    .setDstStageMask(exp.stage)
    .setSrcAccessMask(src_access)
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
  using Edge = std::pair<size_t, size_t>;
  std::map<Edge, std::vector<std::string>> edge_reasons;
  const auto add_reason = [&](const Edge& edge, std::string reason) {
    auto& reasons = edge_reasons[edge];
    if (std::find(reasons.begin(), reasons.end(), reason) == reasons.end()) {
      reasons.push_back(std::move(reason));
    }
  };
  const auto add_edge = [&](size_t from, size_t to, std::string reason) {
    add_reason(Edge { from, to }, std::move(reason));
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
  const auto find_cycle = [&]() -> std::vector<size_t> {
    auto remaining = indegree;
    std::set<size_t> ready;
    for (size_t i = 0; i < count; ++i) {
      if (active[i] && remaining[i] == 0) {
        ready.insert(i);
      }
    }
    while (!ready.empty()) {
      const size_t i = *ready.begin();
      ready.erase(ready.begin());
      for (const auto next : outgoing[i]) {
        if (--remaining[next] == 0) {
          ready.insert(next);
        }
      }
    }

    std::vector<std::vector<size_t>> neighbors(count);
    for (size_t i = 0; i < count; ++i) {
      if (!active[i] || remaining[i] == 0) {
        continue;
      }
      for (const auto next : outgoing[i]) {
        if (active[next] && remaining[next] > 0) {
          neighbors[i].push_back(next);
        }
      }
      std::ranges::sort(neighbors[i]);
    }

    std::vector<uint8_t> state(count, 0); // 0 unvisited, 1 on stack, 2 complete.
    std::vector<size_t> stack;
    std::vector<size_t> cycle;
    std::function<bool(size_t)> visit = [&](size_t node) -> bool {
      state[node] = 1;
      stack.push_back(node);
      for (const auto next : neighbors[node]) {
        if (state[next] == 0) {
          if (visit(next)) {
            return true;
          }
        } else if (state[next] == 1) {
          const auto start = std::find(stack.begin(), stack.end(), next);
          cycle.assign(start, stack.end());
          return true;
        }
      }
      stack.pop_back();
      state[node] = 2;
      return false;
    };
    for (size_t i = 0; i < count; ++i) {
      if (active[i] && remaining[i] > 0 && state[i] == 0 && visit(i)) {
        break;
      }
    }
    return cycle;
  };
  const auto format_cycle = [&](std::string_view kind, const std::vector<size_t>& cycle) {
    const size_t cycle_size = cycle.empty() ? active_count : cycle.size();
    std::string message = std::format(
      "render graph contains a {} cycle ({} passes):\n  --> cycle:\n",
      kind,
      cycle_size
    );
    if (cycle.empty()) {
      return message
        + "      <unable to extract an elementary cycle>\n"
          "  help: inspect pass phases, registration order, and .after(...) constraints to break the "
          "cycle.\n";
    }
    for (size_t i = 0; i < cycle.size(); ++i) {
      const size_t from = cycle[i];
      const size_t to = cycle[(i + 1) % cycle.size()];
      message += std::format("      [#{}] pass '{}'\n", from, this->passes_[from]->name);
      const auto found = edge_reasons.find(Edge { from, to });
      if (found != edge_reasons.end() && !found->second.empty()) {
        for (size_t reason_index = 0; reason_index < found->second.size(); ++reason_index) {
          const bool last = reason_index + 1 == found->second.size();
          message +=
            std::format("        -- {}{}\n", found->second[reason_index], last ? " -->" : "");
        }
      } else {
        message += "        -- dependency -->\n";
      }
    }
    const size_t closing = cycle.front();
    message +=
      std::format("      [#{}] pass '{}' (closes cycle)\n", closing, this->passes_[closing]->name);
    message +=
      "  note: implicit resource edges follow ascending pass phases when both passes declare one, "
      "otherwise declaration order; explicit .after(...) paths win.\n"
      "  help: inspect the reversed/explicit edge(s) or adjust pass phases, registration order, "
      "or .after(...) constraints to break the cycle.\n";
    return message;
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
      add_edge(
        it->second,
        i,
        std::format("explicit: '{}'.after('{}')", this->passes_[i]->name, dependency->name)
      );
    }
  }
  if (topological_order().size() != active_count) {
    return hierro::InvalidArgument(format_cycle("pass dependency", find_cycle()));
  }

  // Explicit paths and ascending phases may reverse resource hazards' declaration order.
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

  const auto implicit_hazard_order = [&](size_t earlier, size_t later, std::string& ordering) {
    if (explicit_successors[later].contains(earlier)) {
      ordering = ", reversed by explicit path";
      return true;
    }
    if (explicit_successors[earlier].contains(later)) {
      return false;
    }
    const auto earlier_phase = PassInternal::get(*this->passes_[earlier]).phase;
    const auto later_phase = PassInternal::get(*this->passes_[later]).phase;
    if (earlier_phase && later_phase && *earlier_phase != *later_phase) {
      if (*earlier_phase < *later_phase) {
        ordering = std::format(", phase {} -> {}", *earlier_phase, *later_phase);
        return false;
      }
      ordering = std::format(", phase {} -> {}", *earlier_phase, *later_phase);
      return true;
    }
    return false;
  };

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
      if (!this->buffer_entry(id)) {
        return hierro::InvalidArgument(
          "pass '" + pass.name + "' reads " + this->describe(id) + " which was not registered"
        );
      }
      ids.insert(id);
    }
    for (auto id : impl.buffer_writes) {
      if (!this->buffer_entry(id)) {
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

  const auto access_name = [](bool write) { return write ? "write" : "read"; };
  for (const auto& [id, uses] : accesses) {
    for (size_t a = 0; a < uses.size(); ++a) {
      for (size_t b = a + 1; b < uses.size(); ++b) {
        if (!uses[a].second && !uses[b].second) {
          continue;
        }
        const auto earlier = uses[a].first;
        const auto later = uses[b].first;
        std::string reason = std::format(
          "image '{}' ({} -> {}, declaration order #{} -> #{}",
          this->describe(id),
          access_name(uses[a].second),
          access_name(uses[b].second),
          earlier,
          later
        );
        std::string ordering;
        const bool reversed = implicit_hazard_order(earlier, later, ordering);
        reason += ordering + ")";
        if (reversed) {
          add_edge(later, earlier, std::move(reason));
        } else {
          add_edge(earlier, later, std::move(reason));
        }
      }
    }
  }
  const auto buffer_access_name = [](const BufferUse& use) {
    if (use.read && use.write) {
      return "read+write";
    }
    return use.write ? "write" : "read";
  };
  for (const auto& [id, uses] : buffer_uses) {
    for (size_t a = 0; a < uses.size(); ++a) {
      for (size_t b = a + 1; b < uses.size(); ++b) {
        if (!uses[a].write && !uses[b].write) {
          continue;
        }
        const auto earlier = uses[a].pass;
        const auto later = uses[b].pass;
        std::string reason = std::format(
          "buffer '{}' ({} -> {}, declaration order #{} -> #{}",
          this->describe(id),
          buffer_access_name(uses[a]),
          buffer_access_name(uses[b]),
          earlier,
          later
        );
        std::string ordering;
        const bool reversed = implicit_hazard_order(earlier, later, ordering);
        reason += ordering + ")";
        if (reversed) {
          add_edge(later, earlier, std::move(reason));
        } else {
          add_edge(earlier, later, std::move(reason));
        }
      }
    }
  }

  auto order = topological_order();
  if (order.size() != active_count) {
    return hierro::InvalidArgument(format_cycle("resource dependency", find_cycle()));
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
      if (
        id == ImageId::swapchain()
        || (id.id < this->exported_images_.size() && this->exported_images_[id.id] != 0)
      ) {
        roots.insert(i);
      }
    }
    for (auto id : impl.buffer_writes) {
      if (id.id < this->exported_buffers_.size() && this->exported_buffers_[id.id] != 0) {
        roots.insert(i);
      }
    }
  }

  this->has_external_roots_ = !roots.empty();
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
  this->pass_infos_.clear();
  this->pass_infos_.reserve(count);
  std::vector<bool> emitted(count, false);
  const auto emit_pass = [&](size_t index) {
    const auto& impl = PassInternal::get(*this->passes_[index]);
    emitted[index] = true;
    this->pass_infos_.push_back(
      RenderGraph::PassInfo {
        this->passes_[index]->name,
        impl.enabled,
        impl.enabled && !keep[index],
        impl.image_writes,
        impl.image_reads,
        this->passes_[index]->id(),
      }
    );
  };
  for (auto* pass : this->scheduled_passes_) {
    const auto found = indices.find(pass);
    if (found != indices.end()) {
      emit_pass(found->second);
    }
  }
  for (size_t i = 0; i < count; ++i) {
    if (!emitted[i]) {
      emit_pass(i);
    }
  }
  this->schedule_dirty_ = false;
  return hierro::Ok();
}

void RenderGraph::Impl::retire_alias_plan() {
  std::vector<std::unique_ptr<Image>> old_images;
  for (size_t index = 1; index < this->registered_.size(); ++index) {
    auto& slot = this->registered_[index];
    if (!slot || !slot->aliased) {
      continue;
    }
    if (slot->owned) {
      old_images.push_back(std::move(slot->owned));
    }
    slot->aliased = false;
    slot->alias_first_pass = -1;
    slot->alias_last_pass = -1;
    slot->alias_slot = UINT32_MAX;
    slot->alias_predecessor = ImageId{};
    if (index < this->current_image_states_.size()) {
      this->current_image_states_[index] = {};
    }
    if (index < this->initialized_images_.size()) {
      this->initialized_images_[index] = 0;
    }
  }
  std::vector<std::unique_ptr<AliasedAllocationBlock>> old_blocks;
  old_blocks.swap(this->aliased_blocks_);
  this->alias_slot_last_.clear();
  this->aliased_image_count_ = 0;
  this->transient_memory_bytes_ = 0;
  if (old_images.empty() && old_blocks.empty()) {
    return;
  }
  RendererInternal::scheduler(*this->renderer_)
    .defer_release(
      [images = std::move(old_images), blocks = std::move(old_blocks)]() mutable {
        images.clear();
        blocks.clear();
      }
    );
}

hierro::Status RenderGraph::Impl::rebuild_alias_plan() {
  this->clear_frame_plan_cache();
  auto& gpu = RendererInternal::gpu(*this->renderer_);
  if (gpu.device->portability_subset_enabled) {
    // Portability subsets cannot guarantee aliased image memory behavior.
    // Keep every target independently allocated.
    this->alias_slot_last_.clear();
    this->aliased_image_count_ = 0;
    this->transient_memory_bytes_ = 0;
    this->alias_plan_dirty_ = false;
    return hierro::Ok();
  }
  if (!this->has_external_roots_) {
    // Offscreen graphs without exported roots have no way to tell which
    // intermediate targets the caller will inspect via readback, so keep
    // every target independently addressable.
    this->alias_slot_last_.clear();
    this->aliased_image_count_ = 0;
    this->transient_memory_bytes_ = 0;
    this->alias_plan_dirty_ = false;
    return hierro::Ok();
  }
  struct ImageLifetime {
    bool seen = false;
    bool aliasable = true;
    int32_t first_pass = -1;
    int32_t last_pass = -1;
  };
  std::vector<ImageLifetime> lifetimes(this->registered_.size());
  for (size_t pass_index = 0; pass_index < this->scheduled_passes_.size(); ++pass_index) {
    const auto& impl = PassInternal::get(*this->scheduled_passes_[pass_index]);
    std::vector<ImageId> touched;
    touched.reserve(impl.image_reads.size() + impl.image_writes.size());
    const auto add_touched = [&](ImageId id) {
      if (id != ImageId::swapchain() && id != ImageId{}) {
        touched.push_back(id);
      }
    };
    for (auto id : impl.image_reads) {
      add_touched(id);
    }
    for (auto id : impl.image_writes) {
      add_touched(id);
    }
    std::unordered_set<uint32_t> seen_this_pass;
    for (auto id : touched) {
      if (!seen_this_pass.insert(id.id).second || id.id >= lifetimes.size()) {
        continue;
      }
      auto& lt = lifetimes[id.id];
      if (!lt.seen) {
        lt.seen = true;
        lt.first_pass = static_cast<int32_t>(pass_index);
        const bool reads = std::ranges::contains(impl.image_reads, id);
        const bool writes = std::ranges::contains(impl.image_writes, id);
        if (!writes || reads || !first_access_clean_overwrite(impl, id)) {
          lt.aliasable = false;
        }
      }
      lt.last_pass = static_cast<int32_t>(pass_index);
    }
  }

  struct Candidate {
    ImageId id;
    int32_t first_pass = 0;
    int32_t last_pass = 0;
    VkMemoryRequirements memory_requirements {};
    uint32_t slot = UINT32_MAX;
    ImageId predecessor = ImageId{};
  };
  std::vector<Candidate> candidates;
  const vk::Device device = *gpu.device->device;
  for (size_t index = 1; index < this->registered_.size(); ++index) {
    auto& slot = this->registered_[index];
    if (!slot || slot->borrowed || slot->texture) {
      continue;
    }
    if (index < this->exported_images_.size() && this->exported_images_[index] != 0) {
      continue;
    }
    if (index >= lifetimes.size()) {
      continue;
    }
    const auto& lt = lifetimes[index];
    if (!lt.seen || !lt.aliasable) {
      continue;
    }
    Candidate candidate;
    candidate.id = ImageId { static_cast<uint32_t>(index) };
    candidate.first_pass = lt.first_pass;
    candidate.last_pass = lt.last_pass;

    vk::ImageCreateInfo query_info = slot->info;
    query_info.flags |= vk::ImageCreateFlagBits::eAlias;
    const VkImageCreateInfo raw_info = static_cast<VkImageCreateInfo>(query_info);
    VkImage temporary = VK_NULL_HANDLE;
    const VkResult create_result = vkCreateImage(
      static_cast<VkDevice>(device),
      &raw_info,
      nullptr,
      &temporary
    );
    if (create_result != VK_SUCCESS) {
      return hierro::DeviceError(
        std::format(
          "render graph alias query failed to create image: result {}",
          (int)create_result
        )
      );
    }
    vkGetImageMemoryRequirements(
      static_cast<VkDevice>(device),
      temporary,
      &candidate.memory_requirements
    );
    vkDestroyImage(static_cast<VkDevice>(device), temporary, nullptr);
    if (candidate.memory_requirements.memoryTypeBits == 0) {
      return hierro::Unsupported("render graph alias image has no compatible memory types");
    }
    candidates.push_back(candidate);
  }
  if (candidates.empty()) {
    this->alias_slot_last_.clear();
    this->aliased_image_count_ = 0;
    this->transient_memory_bytes_ = 0;
    this->alias_plan_dirty_ = false;
    return hierro::Ok();
  }

  std::sort(
    candidates.begin(),
    candidates.end(),
    [](const Candidate& a, const Candidate& b) {
      if (a.first_pass != b.first_pass) {
        return a.first_pass < b.first_pass;
      }
      return a.id.id < b.id.id;
    }
  );
  struct Slot {
    int32_t last_pass = -1;
    VkDeviceSize size = 0;
    VkDeviceSize alignment = 1;
    uint32_t memory_type_bits = 0;
    ImageId last_image = ImageId{};
  };
  std::vector<Slot> slots;
  for (auto& candidate : candidates) {
    size_t chosen = slots.size();
    for (size_t index = 0; index < slots.size(); ++index) {
      if (
        slots[index].last_pass < candidate.first_pass
        && (slots[index].memory_type_bits & candidate.memory_requirements.memoryTypeBits) != 0
      ) {
        chosen = index;
        break;
      }
    }
    if (chosen == slots.size()) {
      Slot slot;
      slot.last_pass = candidate.last_pass;
      slot.size = candidate.memory_requirements.size;
      slot.alignment = candidate.memory_requirements.alignment;
      slot.memory_type_bits = candidate.memory_requirements.memoryTypeBits;
      slot.last_image = candidate.id;
      slots.push_back(slot);
      candidate.slot = static_cast<uint32_t>(slots.size() - 1);
      candidate.predecessor = ImageId{};
    } else {
      auto& slot = slots[chosen];
      candidate.predecessor = slot.last_image;
      candidate.slot = static_cast<uint32_t>(chosen);
      slot.last_pass = candidate.last_pass;
      slot.size = std::max(slot.size, candidate.memory_requirements.size);
      slot.alignment = std::max(slot.alignment, candidate.memory_requirements.alignment);
      slot.memory_type_bits &= candidate.memory_requirements.memoryTypeBits;
      slot.last_image = candidate.id;
    }
  }

  std::vector<uint32_t> slot_uses(slots.size(), 0);
  for (const auto& candidate : candidates) {
    ++slot_uses[candidate.slot];
  }
  std::vector<Slot> shared_slots;
  std::vector<uint32_t> slot_remap(slots.size(), UINT32_MAX);
  for (size_t i = 0; i < slots.size(); ++i) {
    if (slot_uses[i] >= 2) {
      slot_remap[i] = static_cast<uint32_t>(shared_slots.size());
      shared_slots.push_back(slots[i]);
    }
  }
  std::vector<Candidate> shared_candidates;
  shared_candidates.reserve(candidates.size());
  for (auto candidate : candidates) {
    if (slot_uses[candidate.slot] < 2) {
      continue;
    }
    candidate.slot = slot_remap[candidate.slot];
    shared_candidates.push_back(candidate);
  }
  if (shared_candidates.empty()) {
    this->alias_slot_last_.clear();
    this->aliased_image_count_ = 0;
    this->transient_memory_bytes_ = 0;
    this->alias_plan_dirty_ = false;
    return hierro::Ok();
  }
  candidates = std::move(shared_candidates);
  slots = std::move(shared_slots);

  std::vector<std::unique_ptr<AliasedAllocationBlock>> new_blocks;
  new_blocks.reserve(slots.size());
  for (const auto& slot : slots) {
    VkMemoryRequirements requirements {};
    requirements.size = slot.size;
    requirements.alignment = slot.alignment;
    requirements.memoryTypeBits = slot.memory_type_bits;
    // Raw vmaAllocateMemory cannot use AUTO* usage values (they require a
    // known resource create-info); preferring DEVICE_LOCAL matches
    // VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE for these shared image blocks.
    VmaAllocationCreateInfo alloc_info {};
    alloc_info.usage = VMA_MEMORY_USAGE_UNKNOWN;
    alloc_info.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    alloc_info.memoryTypeBits = slot.memory_type_bits;
    VmaAllocation allocation = nullptr;
    const VkResult result = vmaAllocateMemory(
      gpu.allocator->allocator,
      &requirements,
      &alloc_info,
      &allocation,
      nullptr
    );
    if (result != VK_SUCCESS) {
      return hierro::ResourceExhausted(
        std::format("render graph failed to allocate aliased memory: result {}", (int)result)
      );
    }
    auto block = std::make_unique<AliasedAllocationBlock>();
    block->allocator = gpu.allocator;
    block->allocation = allocation;
    block->bytes = slot.size;
    new_blocks.push_back(std::move(block));
  }

  std::vector<std::unique_ptr<Image>> replaced_images;
  for (const auto& candidate : candidates) {
    auto& entry = *this->registered_[candidate.id.id];
    if (entry.owned) {
      replaced_images.push_back(std::move(entry.owned));
    }
  }
  if (!replaced_images.empty()) {
    RendererInternal::scheduler(*this->renderer_)
      .defer_release(
        [images = std::move(replaced_images)]() mutable { images.clear(); }
      );
  }

  std::vector<size_t> created_indices;
  const auto rollback = [&]() {
    for (const size_t index : created_indices) {
      auto& slot = this->registered_[index];
      if (!slot) {
        continue;
      }
      slot->owned.reset();
      slot->aliased = false;
      slot->alias_first_pass = -1;
      slot->alias_last_pass = -1;
      slot->alias_slot = UINT32_MAX;
      slot->alias_predecessor = ImageId{};
      if (index < this->current_image_states_.size()) {
        this->current_image_states_[index] = {};
      }
      if (index < this->initialized_images_.size()) {
        this->initialized_images_[index] = 0;
      }
    }
    new_blocks.clear();
    this->alias_slot_last_.clear();
    this->aliased_image_count_ = 0;
    this->transient_memory_bytes_ = 0;
    this->alias_plan_dirty_ = true;
  };
  for (const auto& candidate : candidates) {
    auto& entry = *this->registered_[candidate.id.id];
    auto created = Image::init_aliased(
      gpu,
      entry.info,
      new_blocks[candidate.slot]->allocation,
      0
    );
    if (!created) {
      rollback();
      return std::unexpected(created.error());
    }
    entry.owned = std::move(*created);
    entry.aliased = true;
    entry.alias_first_pass = candidate.first_pass;
    entry.alias_last_pass = candidate.last_pass;
    entry.alias_slot = candidate.slot;
    entry.alias_predecessor = candidate.predecessor;
    created_indices.push_back(candidate.id.id);
    if (candidate.id.id < this->current_image_states_.size()) {
      this->current_image_states_[candidate.id.id] = {};
    }
    if (candidate.id.id < this->initialized_images_.size()) {
      this->initialized_images_[candidate.id.id] = 0;
    }
    gpu.device->set_name(entry.owned->image, "rt:" + entry.name);
    gpu.device->set_name(*entry.owned->image_view, "rt:" + entry.name + ".view");
    const auto refresh = RendererInternal::refresh_desc(*this->renderer_, candidate.id, *entry.owned);
    if (!refresh) {
      rollback();
      return std::unexpected(refresh.error());
    }
  }

  this->aliased_blocks_ = std::move(new_blocks);
  this->alias_slot_last_.clear();
  this->alias_slot_last_.reserve(slots.size());
  for (const auto& slot : slots) {
    this->alias_slot_last_.push_back(slot.last_image);
  }
  this->aliased_image_count_ = candidates.size();
  VkDeviceSize total_bytes = 0;
  for (const auto& slot : slots) {
    total_bytes += slot.size;
  }
  this->transient_memory_bytes_ = static_cast<size_t>(total_bytes);
  this->alias_plan_dirty_ = false;
  return hierro::Ok();
}

hierro::Status RenderGraph::Impl::build_frame_plan(
  Image* swapchain_image,
  const RenderGraphExternalTarget* external
) {
  HIERRO_RETURN_IF_ERROR(this->ensure_schedule());

  const hierro::Extent2D display_extent =
    external ? external->extent : this->renderer_->get_extent();
  const hierro::Extent2D render_extent =
    this->render_extent_ ? *this->render_extent_ : display_extent;
  auto& plan = this->frame_plan_;
  plan.present_barrier.reset();
  plan.swapchain_acquire_barrier.reset();
  plan.next_image_states.assign(
    this->current_image_states_.begin(),
    this->current_image_states_.end()
  );
  plan.next_buffer_states.assign(
    this->current_buffer_states_.begin(),
    this->current_buffer_states_.end()
  );
  plan.next_swapchain_states.assign(
    this->swapchain_states_.begin(),
    this->swapchain_states_.end()
  );
  plan.next_initialized_images.assign(
    this->initialized_images_.begin(),
    this->initialized_images_.end()
  );
  if (plan.next_image_states.size() < this->registered_.size()) {
    plan.next_image_states.resize(this->registered_.size());
  }
  if (plan.next_initialized_images.size() < this->registered_.size()) {
    plan.next_initialized_images.resize(this->registered_.size(), 0);
  }
  for (size_t index = 1; index < this->registered_.size(); ++index) {
    auto& slot = this->registered_[index];
    if (!slot || !slot->aliased) {
      continue;
    }
    if (index < plan.next_image_states.size()) {
      // Aliased memory contents are undefined at the start of every frame;
      // the first write will synchronize against the previous memory owner.
      plan.next_image_states[index] = ImageTracingState {
        vk::PipelineStageFlagBits2::eAllCommands,
        vk::AccessFlagBits2::eMemoryWrite,
        vk::ImageLayout::eUndefined,
      };
    }
  }
  plan.passes.reserve(this->scheduled_passes_.size());
  plan.passes.resize(this->scheduled_passes_.size());
  const auto find_swapchain_state =
    [](std::vector<std::pair<vk::Image, ImageTracingState>>& states, vk::Image image)
      -> ImageTracingState* {
    for (auto& [candidate, state] : states) {
      if (candidate == image) {
        return &state;
      }
    }
    return nullptr;
  };
  const auto ensure_swapchain_state =
    [&](vk::Image image) -> ImageTracingState& {
    if (auto* state = find_swapchain_state(plan.next_swapchain_states, image); state) {
      return *state;
    }
    plan.next_swapchain_states.emplace_back(image, ImageTracingState {});
    return plan.next_swapchain_states.back().second;
  };
  if (external && swapchain_image) {
    ensure_swapchain_state(swapchain_image->image) = ImageTracingState {
      vk::PipelineStageFlagBits2::eTopOfPipe,
      vk::AccessFlagBits2::eNone,
      external->initial_layout,
    };
    if (external->foreign_queue_family != VK_QUEUE_FAMILY_IGNORED) {
      plan.swapchain_acquire_barrier = vk::ImageMemoryBarrier2()
                                        .setSrcStageMask(vk::PipelineStageFlagBits2::eTopOfPipe)
                                        .setSrcAccessMask(vk::AccessFlagBits2::eNone)
                                        .setDstStageMask(vk::PipelineStageFlagBits2::eAllCommands)
                                        .setDstAccessMask(vk::AccessFlagBits2::eNone)
                                        .setOldLayout(external->initial_layout)
                                        .setNewLayout(external->initial_layout)
                                        .setSrcQueueFamilyIndex(external->foreign_queue_family)
                                        .setDstQueueFamilyIndex(
                                          RendererInternal::gpu(*this->renderer_)
                                            .device->queue_index
                                        )
                                        .setImage(swapchain_image->image)
                                        .setSubresourceRange(
                                          swapchain_image->image_view_info.subresourceRange
                                        );
    }
  }

  const std::span<Image*> table(this->image_table_);

  for (size_t pass_index = 0; pass_index < this->scheduled_passes_.size(); ++pass_index) {
    auto* pass = this->scheduled_passes_[pass_index];
    auto& pass_plan = plan.passes[pass_index];
    pass_plan.pass = pass;
    pass_plan.image_barriers.clear();
    pass_plan.buffer_barriers.clear();
    pass_plan.memory_barriers.clear();
    auto& pass_impl = PassInternal::get(*pass);
    if (!pass_impl.is_compute) {
      HIERRO_ASSIGN_OR_RETURN(
        pass_plan.extent,
        this->resolve_pass_extent(*pass, table, display_extent, render_extent)
      );
    }

    if (std::ranges::contains(PassInternal::get(*pass).image_reads, ImageId::swapchain())) {
      return hierro::Unsupported("pass '" + pass->name + "' reads the swapchain target (unsupported)");
    }
    if (
      PassInternal::get(*pass).is_compute
      && std::ranges::contains(PassInternal::get(*pass).image_writes, ImageId::swapchain())
    ) {
      return hierro::InvalidArgument("compute pass '" + pass->name + "' writes the swapchain target");
    }
    vk::PipelineStageFlags2 read_stage = PassInternal::get(*pass).is_compute
      ? vk::PipelineStageFlagBits2::eComputeShader
      : vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eFragmentShader;

    // Deterministic expected-state order: read order, then write order, with
    // duplicate accesses merged in place.
    auto& expected = this->expected_images_scratch_;
    expected.clear();
    auto merge_expected = [&](ImageId id, const ImageTracingState& state) {
      const auto found = std::find_if(
        expected.begin(),
        expected.end(),
        [id](const auto& item) { return item.first == id; }
      );
      if (found == expected.end()) {
        expected.emplace_back(id, state);
        return;
      }
      found->second.stage |= state.stage;
      found->second.access |= state.access;
    };

    if (pass_impl.is_copy) {
      if (
        pass_impl.copy_src == ImageId{} || pass_impl.copy_dst == ImageId{}
        || pass_impl.copy_src == pass_impl.copy_dst || pass_impl.copy_src == ImageId::swapchain()
        || pass_impl.copy_dst == ImageId::swapchain()
      ) {
        return hierro::InvalidArgument(
          "copy pass '" + pass->name + "' has invalid source/destination"
        );
      }
      auto* src_entry = this->find(pass_impl.copy_src);
      auto* dst_entry = this->find(pass_impl.copy_dst);
      if (!src_entry || !dst_entry) {
        return hierro::InvalidArgument(
          "copy pass '" + pass->name + "' references an unregistered image"
        );
      }
      if (dst_entry->borrowed) {
        return hierro::InvalidArgument("copy pass '" + pass->name + "' writes an imported image");
      }
      if (
        !(src_entry->info.usage & vk::ImageUsageFlagBits::eTransferSrc)
        || !(dst_entry->info.usage & vk::ImageUsageFlagBits::eTransferDst)
      ) {
        return hierro::InvalidArgument(
          "copy pass '" + pass->name + "' requires transfer-src/dst usage"
        );
      }
      if (
        src_entry->info.format != dst_entry->info.format
        || src_entry->info.extent.width != dst_entry->info.extent.width
        || src_entry->info.extent.height != dst_entry->info.extent.height
      ) {
        return hierro::InvalidArgument(
          "copy pass '" + pass->name + "' requires matching format and extent"
        );
      }
      if (
        src_entry->samples != SampleCount::e1 || dst_entry->samples != SampleCount::e1
        || is_depth_vk_format(src_entry->info.format)
        || src_entry->info.imageType != vk::ImageType::e2D
      ) {
        return hierro::InvalidArgument(
          "copy pass '" + pass->name + "' supports single-sample 2D color images"
        );
      }
      merge_expected(
        pass_impl.copy_src,
        ImageTracingState { vk::PipelineStageFlagBits2::eTransfer,
                            vk::AccessFlagBits2::eTransferRead,
                            vk::ImageLayout::eTransferSrcOptimal }
      );
      merge_expected(
        pass_impl.copy_dst,
        ImageTracingState { vk::PipelineStageFlagBits2::eTransfer,
                            vk::AccessFlagBits2::eTransferWrite,
                            vk::ImageLayout::eTransferDstOptimal }
      );
    } else {
      for (auto id : PassInternal::get(*pass).image_reads) {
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
        merge_expected(
          id,
          ImageTracingState { read_stage,
                              vk::AccessFlagBits2::eShaderRead,
                              vk::ImageLayout::eShaderReadOnlyOptimal }
        );
      }

      uint32_t depth_targets = 0;
      for (auto id : PassInternal::get(*pass).image_writes) {
        if (id == ImageId::swapchain()) {
          vk::AccessFlags2 swapchain_access = vk::AccessFlagBits2::eColorAttachmentWrite;
          auto color_it = pass_impl.color_attachments.find(ImageId::swapchain());
          if (
            color_it != pass_impl.color_attachments.end()
            && color_it->second.load_op == LoadOp::eLoad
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
    }

    for (auto& [id, exp] : expected) {
      if (id == ImageId::swapchain()) {
        if (!swapchain_image) {
          return hierro::FailedPrecondition(
            "pass '" + pass->name
            + "' writes the swapchain target but renderer is headless "
              "(no swapchain image). Render to a normal ImageId instead."
          );
        }
        auto& cur = ensure_swapchain_state(swapchain_image->image);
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
        const auto last_write_stage = cur.last_write_stage;
        const auto last_write_access = cur.last_write_access;
        cur = exp;
        cur.last_write_stage = last_write_stage;
        cur.last_write_access = last_write_access;
        if (is_write_access(exp.access)) {
          cur.last_write_stage = exp.stage;
          cur.last_write_access = write_bits_only(exp.access);
        }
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
      if (id.id >= plan.next_image_states.size()) {
        plan.next_image_states.resize(id.id + 1);
      }
      auto& cur = plan.next_image_states[id.id];
      if (entry->aliased && static_cast<int32_t>(pass_index) == entry->alias_first_pass) {
        const ImageTracingState* predecessor_state = nullptr;
        if (
          entry->alias_predecessor != ImageId{}
          && entry->alias_predecessor.id < plan.next_image_states.size()
        ) {
          predecessor_state = &plan.next_image_states[entry->alias_predecessor.id];
        } else if (entry->alias_slot < this->alias_slot_last_.size()) {
          const auto last_id = this->alias_slot_last_[entry->alias_slot];
          if (last_id.id < this->current_image_states_.size()) {
            predecessor_state = &this->current_image_states_[last_id.id];
          }
        }
        vk::PipelineStageFlags2 predecessor_stage = vk::PipelineStageFlagBits2::eAllCommands;
        vk::AccessFlags2 predecessor_access = vk::AccessFlagBits2::eMemoryWrite;
        if (
          predecessor_state
          && (
            predecessor_state->stage != vk::PipelineStageFlagBits2::eNone
            || predecessor_state->last_write_stage != vk::PipelineStageFlagBits2::eNone
          )
        ) {
          predecessor_stage = predecessor_state->stage | predecessor_state->last_write_stage;
          predecessor_access = predecessor_state->last_write_access;
        }
        cur.stage = predecessor_stage;
        cur.access = vk::AccessFlagBits2::eNone;
        cur.layout = vk::ImageLayout::eUndefined;
        pass_plan.memory_barriers.push_back(
          vk::MemoryBarrier2()
            .setSrcStageMask(predecessor_stage)
            .setSrcAccessMask(predecessor_access)
            .setDstStageMask(exp.stage)
            .setDstAccessMask(exp.access)
        );
      }
      bool read_only_pair = cur.layout == exp.layout && is_read_access(cur.access)
        && !is_write_access(cur.access) && is_read_access(exp.access)
        && !is_write_access(exp.access);
      const auto previous_last_write_stage = cur.last_write_stage;
      const auto previous_last_write_access = cur.last_write_access;
      if (
        auto barrier =
          transition_barrier(cur, exp, image->image, range, vk::PipelineStageFlagBits2::eTopOfPipe)
      ) {
        pass_plan.image_barriers.push_back(*barrier);
      }
      if (read_only_pair) {
        cur.stage |= exp.stage;
        cur.access |= exp.access;
        cur.last_write_stage = previous_last_write_stage;
        cur.last_write_access = previous_last_write_access;
      } else {
        cur = exp;
        cur.last_write_stage = previous_last_write_stage;
        cur.last_write_access = previous_last_write_access;
      }
      if (is_write_access(exp.access)) {
        cur.last_write_stage = exp.stage;
        cur.last_write_access = write_bits_only(exp.access);
      }
    }

    vk::PipelineStageFlags2 buffer_stage = pass_impl.is_compute
      ? vk::PipelineStageFlagBits2::eComputeShader
      : vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eFragmentShader
        | vk::PipelineStageFlagBits2::eDrawIndirect;
    const vk::AccessFlags2 buffer_read_access = pass_impl.is_compute
      ? vk::AccessFlags2(vk::AccessFlagBits2::eShaderRead)
      : vk::AccessFlags2(
          vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eIndirectCommandRead
        );
    auto& expected_buffers = this->expected_buffers_scratch_;
    expected_buffers.clear();
    auto merge_expected_buffer = [&](BufferId id, const BufferTracingState& state) {
      const auto found = std::find_if(
        expected_buffers.begin(),
        expected_buffers.end(),
        [id](const auto& item) { return item.first == id; }
      );
      if (found == expected_buffers.end()) {
        expected_buffers.emplace_back(id, state);
        return;
      }
      found->second.stage |= state.stage;
      found->second.access |= state.access;
    };
    for (auto id : pass_impl.buffer_reads) {
      if (!this->buffer_entry(id)) {
        return hierro::InvalidArgument(
          "pass '" + pass->name + "' reads " + this->describe(id) + " which was not registered"
        );
      }
      merge_expected_buffer(id, BufferTracingState { buffer_stage, buffer_read_access });
    }
    for (auto id : pass_impl.buffer_writes) {
      if (!this->buffer_entry(id)) {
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
      auto* entry = this->buffer_entry(id);
      if (!entry) {
        return hierro::Internal("missing buffer entry for barrier: " + this->describe(id));
      }
      if (!entry->buffer) {
        return hierro::NotInitialized("buffer " + this->describe(id) + " has no native handle");
      }
      if (id.id >= plan.next_buffer_states.size()) {
        plan.next_buffer_states.resize(id.id + 1);
      }
      auto& cur = plan.next_buffer_states[id.id];
      bool read_only_pair = is_read_access(cur.access) && !is_write_access(cur.access)
        && is_read_access(exp.access) && !is_write_access(exp.access);
      const auto previous_last_write_stage = cur.last_write_stage;
      const auto previous_last_write_access = cur.last_write_access;
      if (auto barrier = transition_buffer_barrier(cur, exp, entry->buffer)) {
        pass_plan.buffer_barriers.push_back(*barrier);
      }
      if (read_only_pair) {
        cur.stage |= exp.stage;
        cur.access |= exp.access;
        cur.last_write_stage = previous_last_write_stage;
        cur.last_write_access = previous_last_write_access;
      } else {
        cur = exp;
        cur.last_write_stage = previous_last_write_stage;
        cur.last_write_access = previous_last_write_access;
      }
      if (is_write_access(exp.access)) {
        cur.last_write_stage = exp.stage;
        cur.last_write_access = write_bits_only(exp.access);
      }
    }

    for (auto id : pass_impl.image_writes) {
      if (id != ImageId::swapchain() && id != ImageId{}) {
        if (id.id >= plan.next_initialized_images.size()) {
          plan.next_initialized_images.resize(id.id + 1, 0);
        }
        plan.next_initialized_images[id.id] = 1;
      }
    }
  }

  if (swapchain_image) {
    auto& cur = ensure_swapchain_state(swapchain_image->image);
    const ImageTracingState final_state {
      vk::PipelineStageFlagBits2::eBottomOfPipe,
      vk::AccessFlagBits2::eNone,
      external ? external->final_layout : vk::ImageLayout::ePresentSrcKHR,
    };
    auto barrier = transition_barrier(
      cur,
      final_state,
      swapchain_image->image,
      swapchain_image->image_view_info.subresourceRange,
      vk::PipelineStageFlagBits2::eTopOfPipe
    );
    if (external && external->foreign_queue_family != VK_QUEUE_FAMILY_IGNORED) {
      if (!barrier) {
        barrier = vk::ImageMemoryBarrier2()
                    .setSrcStageMask(cur.stage)
                    .setSrcAccessMask(cur.access)
                    .setDstStageMask(vk::PipelineStageFlagBits2::eBottomOfPipe)
                    .setDstAccessMask(vk::AccessFlagBits2::eNone)
                    .setOldLayout(cur.layout)
                    .setNewLayout(final_state.layout)
                    .setImage(swapchain_image->image)
                    .setSubresourceRange(swapchain_image->image_view_info.subresourceRange);
      }
      barrier->srcQueueFamilyIndex = RendererInternal::gpu(*this->renderer_).device->queue_index;
      barrier->dstQueueFamilyIndex = external->foreign_queue_family;
    }
    plan.present_barrier = barrier;
    cur = final_state;
  }

  return hierro::Ok();
}

hierro::StatusOr<hierro::Extent2D> RenderGraph::Impl::resolve_pass_extent(
  const Pass& pass,
  std::span<Image*> table,
  hierro::Extent2D display_extent,
  hierro::Extent2D render_extent
) const {
  std::optional<hierro::Extent2D> extent;
  for (auto id : PassInternal::get(pass).image_writes) {
    hierro::Extent2D current = render_extent;
    if (id == ImageId::swapchain()) {
      current = display_extent;
    } else {
      if (id.id >= table.size() || table[id.id] == nullptr) {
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
          std::max(1u, render_extent.width / divisor),
          std::max(1u, render_extent.height / divisor),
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
  return extent.value_or(render_extent);
}

} // namespace hierro

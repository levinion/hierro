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

hierro::StatusOr<RenderGraph::Impl::FramePlan>
RenderGraph::Impl::build_frame_plan(
  Image* swapchain_image,
  const RenderGraphExternalTarget* external
) {
  HIERRO_RETURN_IF_ERROR(this->ensure_schedule());

  const hierro::Extent2D fallback_extent =
    external ? external->extent : this->renderer_->get_extent();
  FramePlan plan;
  plan.next_image_states = this->current_image_states_;
  plan.next_buffer_states = this->current_buffer_states_;
  plan.next_swapchain_states = this->swapchain_states_;
  plan.next_initialized_images = this->initialized_images_;
  plan.passes.reserve(this->scheduled_passes_.size());
  if (external && swapchain_image) {
    plan.next_swapchain_states[swapchain_image->image] = ImageTracingState {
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
      HIERRO_ASSIGN_OR_RETURN(
        pass_plan.extent,
        this->resolve_pass_extent(*pass, table, fallback_extent)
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

    if (pass_impl.is_copy) {
      if (
        pass_impl.copy_src == INVALID_IMAGE_ID || pass_impl.copy_dst == INVALID_IMAGE_ID
        || pass_impl.copy_src == pass_impl.copy_dst || pass_impl.copy_src == SWAPCHAIN_ID
        || pass_impl.copy_dst == SWAPCHAIN_ID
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
        if (id == SWAPCHAIN_ID) {
          vk::AccessFlags2 swapchain_access = vk::AccessFlagBits2::eColorAttachmentWrite;
          auto color_it = pass_impl.color_attachments.find(SWAPCHAIN_ID);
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
      : vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eFragmentShader
        | vk::PipelineStageFlagBits2::eDrawIndirect;
    const vk::AccessFlags2 buffer_read_access = pass_impl.is_compute
      ? vk::AccessFlags2(vk::AccessFlagBits2::eShaderRead)
      : vk::AccessFlags2(
          vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eIndirectCommandRead
        );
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

} // namespace hierro

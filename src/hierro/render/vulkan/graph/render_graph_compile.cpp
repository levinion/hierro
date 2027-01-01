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

namespace {

using GraphImpl = RenderGraph::Impl;
using ImageTracingState = RenderGraph::Impl::ImageTracingState;
using BufferTracingState = RenderGraph::Impl::BufferTracingState;
using FramePlan = RenderGraph::Impl::FramePlan;

class PassDependencyGraph {
public:
  using Edge = std::pair<size_t, size_t>;

  PassDependencyGraph(
    const std::vector<std::unique_ptr<Pass>>& passes,
    std::vector<bool> active
  )
    : active_(std::move(active)),
      outgoing_(passes.size()),
      indegree_(passes.size(), 0),
      passes_(passes) {}

  size_t count() const {
    return this->passes_.size();
  }

  bool is_active(size_t index) const {
    return this->active_[index];
  }

  size_t active_count() const {
    return static_cast<size_t>(std::ranges::count(this->active_, true));
  }

  void add_edge(size_t from, size_t to, std::string reason) {
    auto& reasons = this->edge_reasons_[Edge { from, to }];
    if (std::find(reasons.begin(), reasons.end(), reason) == reasons.end()) {
      reasons.push_back(std::move(reason));
    }
    if (this->outgoing_[from].insert(to).second) {
      ++this->indegree_[to];
    }
  }

  std::vector<size_t> topological_order() const {
    auto remaining = this->indegree_;
    std::set<size_t> ready;
    const size_t count = this->count();
    for (size_t i = 0; i < count; ++i) {
      if (this->active_[i] && remaining[i] == 0) {
        ready.insert(i);
      }
    }
    std::vector<size_t> order;
    order.reserve(this->active_count());
    while (!ready.empty()) {
      const size_t i = *ready.begin(); // Stable insertion order for independent passes.
      ready.erase(ready.begin());
      order.push_back(i);
      for (const auto next : this->outgoing_[i]) {
        if (--remaining[next] == 0) {
          ready.insert(next);
        }
      }
    }
    return order;
  }

  std::vector<size_t> find_cycle() const {
    const size_t count = this->count();
    auto remaining = this->indegree_;
    std::set<size_t> ready;
    for (size_t i = 0; i < count; ++i) {
      if (this->active_[i] && remaining[i] == 0) {
        ready.insert(i);
      }
    }
    while (!ready.empty()) {
      const size_t i = *ready.begin();
      ready.erase(ready.begin());
      for (const auto next : this->outgoing_[i]) {
        if (--remaining[next] == 0) {
          ready.insert(next);
        }
      }
    }

    std::vector<std::vector<size_t>> neighbors(count);
    for (size_t i = 0; i < count; ++i) {
      if (!this->active_[i] || remaining[i] == 0) {
        continue;
      }
      for (const auto next : this->outgoing_[i]) {
        if (this->active_[next] && remaining[next] > 0) {
          neighbors[i].push_back(next);
        }
      }
      std::ranges::sort(neighbors[i]);
    }

    // Iterative DFS over the unresolved subgraph, preserving the recursive
    // path order so the reported elementary cycle stays deterministic.
    std::vector<uint8_t> state(count, 0); // 0 unvisited, 1 on stack, 2 complete.
    std::vector<size_t> stack;
    struct Frame {
      size_t node = 0;
      size_t next = 0;
    };
    std::vector<Frame> frames;
    for (size_t root = 0; root < count; ++root) {
      if (!this->active_[root] || remaining[root] == 0 || state[root] != 0) {
        continue;
      }
      state[root] = 1;
      stack.push_back(root);
      frames.push_back(Frame { root, 0 });
      while (!frames.empty()) {
        Frame& frame = frames.back();
        if (frame.next >= neighbors[frame.node].size()) {
          state[frame.node] = 2;
          stack.pop_back();
          frames.pop_back();
          continue;
        }
        const size_t next = neighbors[frame.node][frame.next++];
        if (state[next] == 0) {
          state[next] = 1;
          stack.push_back(next);
          frames.push_back(Frame { next, 0 });
        } else if (state[next] == 1) {
          const auto start = std::find(stack.begin(), stack.end(), next);
          return std::vector<size_t>(start, stack.end());
        }
      }
    }
    return {};
  }

  std::string format_cycle(std::string_view kind, const std::vector<size_t>& cycle) const {
    const size_t cycle_size = cycle.empty() ? this->active_count() : cycle.size();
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
      const auto found = this->edge_reasons_.find(Edge { from, to });
      if (found != this->edge_reasons_.end() && !found->second.empty()) {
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
  }

  std::vector<std::unordered_set<size_t>> compute_explicit_successors() const {
    const size_t count = this->count();
    std::vector<std::unordered_set<size_t>> explicit_successors(count);
    for (size_t i = 0; i < count; ++i) {
      if (!this->active_[i]) {
        continue;
      }
      std::vector<size_t> pending(this->outgoing_[i].begin(), this->outgoing_[i].end());
      while (!pending.empty()) {
        const size_t next = pending.back();
        pending.pop_back();
        if (explicit_successors[i].insert(next).second) {
          pending.insert(
            pending.end(),
            this->outgoing_[next].begin(),
            this->outgoing_[next].end()
          );
        }
      }
    }
    return explicit_successors;
  }

private:
  std::vector<bool> active_;
  std::vector<std::unordered_set<size_t>> outgoing_;
  std::vector<size_t> indegree_;
  std::map<Edge, std::vector<std::string>> edge_reasons_;
  const std::vector<std::unique_ptr<Pass>>& passes_;
};

hierro::Status register_explicit_edges(
  GraphImpl& impl,
  PassDependencyGraph& graph,
  const std::unordered_map<Pass*, size_t>& indices
) {
  for (size_t i = 0; i < graph.count(); ++i) {
    if (!graph.is_active(i)) {
      continue;
    }
    for (auto* dependency : PassInternal::get(*impl.passes_[i]).dependencies) {
      const auto it = indices.find(dependency);
      if (it == indices.end()) {
        return hierro::InvalidArgument(
          "pass '" + impl.passes_[i]->name + "' depends on a foreign pass"
        );
      }
      if (!graph.is_active(it->second)) {
        continue; // Disabling an optional pass also disables edges pointing at it.
      }
      graph.add_edge(
        it->second,
        i,
        std::format(
          "explicit: '{}'.after('{}')",
          impl.passes_[i]->name,
          dependency->name
        )
      );
    }
  }
  return hierro::Ok();
}

hierro::Status check_pass_cycle(
  const PassDependencyGraph& graph,
  size_t active_count,
  std::string_view kind
) {
  if (graph.topological_order().size() != active_count) {
    return hierro::InvalidArgument(graph.format_cycle(kind, graph.find_cycle()));
  }
  return hierro::Ok();
}

struct ImageAccess {
  size_t pass = 0;
  bool write = false;
};

struct BufferAccess {
  size_t pass = 0;
  bool read = false;
  bool write = false;
};

struct HazardAccesses {
  std::unordered_map<ImageId, std::vector<ImageAccess>> images;
  std::unordered_map<BufferId, std::vector<BufferAccess>> buffers;
};

std::string_view access_name(bool write) {
  return write ? "write" : "read";
}

std::string_view buffer_access_name(const BufferAccess& use) {
  if (use.read && use.write) {
    return "read+write";
  }
  return use.write ? "write" : "read";
}

bool implicit_hazard_order(
  const GraphImpl& impl,
  const std::vector<std::unordered_set<size_t>>& explicit_successors,
  size_t earlier,
  size_t later,
  std::string& ordering
) {
  if (explicit_successors[later].contains(earlier)) {
    ordering = ", reversed by explicit path";
    return true;
  }
  if (explicit_successors[earlier].contains(later)) {
    return false;
  }
  const auto earlier_phase = PassInternal::get(*impl.passes_[earlier]).phase;
  const auto later_phase = PassInternal::get(*impl.passes_[later]).phase;
  if (earlier_phase && later_phase && *earlier_phase != *later_phase) {
    ordering = std::format(", phase {} -> {}", *earlier_phase, *later_phase);
    return *earlier_phase > *later_phase;
  }
  return false;
}

hierro::StatusOr<HazardAccesses> collect_hazard_accesses(
  GraphImpl& impl,
  const PassDependencyGraph& graph
) {
  HazardAccesses result;
  for (size_t i = 0; i < graph.count(); ++i) {
    if (!graph.is_active(i)) {
      continue;
    }
    auto& pass = *impl.passes_[i];
    auto& pass_impl = PassInternal::get(pass);
    std::unordered_set<ImageId> seen;
    for (auto id : pass_impl.image_reads) {
      if (seen.insert(id).second) {
        result.images[id].push_back(ImageAccess { i, false });
      }
    }
    for (auto id : pass_impl.image_writes) {
      if (std::ranges::contains(pass_impl.image_reads, id)) {
        return hierro::InvalidArgument(
          "pass '" + pass.name + "' reads and writes " + impl.describe(id)
          + " (attachment/storage feedback is unsupported)"
        );
      }
      if (seen.insert(id).second) {
        result.images[id].push_back(ImageAccess { i, true });
      }
    }
  }

  for (size_t i = 0; i < graph.count(); ++i) {
    if (!graph.is_active(i)) {
      continue;
    }
    auto& pass = *impl.passes_[i];
    auto& pass_impl = PassInternal::get(pass);
    std::unordered_set<BufferId> ids;
    for (auto id : pass_impl.buffer_reads) {
      if (!impl.buffer_entry(id)) {
        return hierro::InvalidArgument(
          "pass '" + pass.name + "' reads " + impl.describe(id) + " which was not registered"
        );
      }
      ids.insert(id);
    }
    for (auto id : pass_impl.buffer_writes) {
      if (!impl.buffer_entry(id)) {
        return hierro::InvalidArgument(
          "pass '" + pass.name + "' writes " + impl.describe(id) + " which was not registered"
        );
      }
      ids.insert(id);
    }
    for (auto id : ids) {
      result.buffers[id].push_back(BufferAccess {
        i,
        std::ranges::contains(pass_impl.buffer_reads, id),
        std::ranges::contains(pass_impl.buffer_writes, id),
      });
    }
  }
  return result;
}

void register_hazard_edges(
  GraphImpl& impl,
  PassDependencyGraph& graph,
  const std::vector<std::unordered_set<size_t>>& explicit_successors,
  const HazardAccesses& accesses
) {
  for (const auto& [id, uses] : accesses.images) {
    for (size_t a = 0; a < uses.size(); ++a) {
      for (size_t b = a + 1; b < uses.size(); ++b) {
        if (!uses[a].write && !uses[b].write) {
          continue;
        }
        const auto earlier = uses[a].pass;
        const auto later = uses[b].pass;
        std::string reason = std::format(
          "image '{}' ({} -> {}, declaration order #{} -> #{}",
          impl.describe(id),
          access_name(uses[a].write),
          access_name(uses[b].write),
          earlier,
          later
        );
        std::string ordering;
        const bool reversed = implicit_hazard_order(
          impl,
          explicit_successors,
          earlier,
          later,
          ordering
        );
        reason += ordering + ")";
        if (reversed) {
          graph.add_edge(later, earlier, std::move(reason));
        } else {
          graph.add_edge(earlier, later, std::move(reason));
        }
      }
    }
  }

  for (const auto& [id, uses] : accesses.buffers) {
    for (size_t a = 0; a < uses.size(); ++a) {
      for (size_t b = a + 1; b < uses.size(); ++b) {
        if (!uses[a].write && !uses[b].write) {
          continue;
        }
        const auto earlier = uses[a].pass;
        const auto later = uses[b].pass;
        std::string reason = std::format(
          "buffer '{}' ({} -> {}, declaration order #{} -> #{}",
          impl.describe(id),
          buffer_access_name(uses[a]),
          buffer_access_name(uses[b]),
          earlier,
          later
        );
        std::string ordering;
        const bool reversed = implicit_hazard_order(
          impl,
          explicit_successors,
          earlier,
          later,
          ordering
        );
        reason += ordering + ")";
        if (reversed) {
          graph.add_edge(later, earlier, std::move(reason));
        } else {
          graph.add_edge(earlier, later, std::move(reason));
        }
      }
    }
  }
}

template<typename Id>
void link_producers_to_predecessors(
  const std::unordered_map<Id, std::vector<size_t>>& readers,
  const std::unordered_map<Id, std::vector<size_t>>& writers,
  const std::vector<size_t>& topo_position,
  std::vector<std::unordered_set<size_t>>& predecessors
) {
  for (const auto& [id, read_passes] : readers) {
    const auto writer_it = writers.find(id);
    if (writer_it == writers.end()) {
      continue;
    }
    for (const auto reader : read_passes) {
      std::optional<size_t> producer;
      for (const auto writer : writer_it->second) {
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
}

std::vector<bool> compute_kept_passes(
  GraphImpl& impl,
  const PassDependencyGraph& graph,
  const std::unordered_map<Pass*, size_t>& indices,
  const std::vector<size_t>& order
) {
  const size_t count = graph.count();
  std::vector<size_t> topo_position(count, 0);
  for (size_t position = 0; position < order.size(); ++position) {
    topo_position[order[position]] = position;
  }

  std::unordered_set<size_t> roots;
  for (size_t i = 0; i < count; ++i) {
    if (!graph.is_active(i)) {
      continue;
    }
    auto& pass_impl = PassInternal::get(*impl.passes_[i]);
    for (auto id : pass_impl.image_writes) {
      if (
        id == ImageId::swapchain()
        || (id.id < impl.exported_images_.size() && impl.exported_images_[id.id] != 0)
      ) {
        roots.insert(i);
      }
    }
    for (auto id : pass_impl.buffer_writes) {
      if (id.id < impl.exported_buffers_.size() && impl.exported_buffers_[id.id] != 0) {
        roots.insert(i);
      }
    }
  }

  impl.has_external_roots_ = !roots.empty();
  std::vector<bool> keep(count, false);
  if (roots.empty()) {
    // Headless/offscreen graphs without explicit roots keep all enabled passes.
    for (size_t i = 0; i < count; ++i) {
      keep[i] = graph.is_active(i);
    }
    return keep;
  }

  std::vector<std::unordered_set<size_t>> predecessors(count);
  for (size_t i = 0; i < count; ++i) {
    if (!graph.is_active(i)) {
      continue;
    }
    for (auto* dependency : PassInternal::get(*impl.passes_[i]).dependencies) {
      const auto it = indices.find(dependency);
      if (it != indices.end() && graph.is_active(it->second)) {
        predecessors[i].insert(it->second);
      }
    }
  }

  std::unordered_map<ImageId, std::vector<size_t>> image_readers;
  std::unordered_map<ImageId, std::vector<size_t>> image_writers;
  std::unordered_map<BufferId, std::vector<size_t>> buffer_readers;
  std::unordered_map<BufferId, std::vector<size_t>> buffer_writers;
  for (size_t i = 0; i < count; ++i) {
    if (!graph.is_active(i)) {
      continue;
    }
    auto& pass_impl = PassInternal::get(*impl.passes_[i]);
    for (auto id : pass_impl.image_reads) {
      image_readers[id].push_back(i);
    }
    for (auto id : pass_impl.image_writes) {
      image_writers[id].push_back(i);
      if (attachment_loads(pass_impl, id)) {
        image_readers[id].push_back(i);
      }
    }
    for (auto id : pass_impl.buffer_reads) {
      buffer_readers[id].push_back(i);
    }
    for (auto id : pass_impl.buffer_writes) {
      buffer_writers[id].push_back(i);
    }
  }
  link_producers_to_predecessors(image_readers, image_writers, topo_position, predecessors);
  link_producers_to_predecessors(buffer_readers, buffer_writers, topo_position, predecessors);

  std::vector<size_t> stack(roots.begin(), roots.end());
  while (!stack.empty()) {
    const size_t pass = stack.back();
    stack.pop_back();
    if (keep[pass]) {
      continue;
    }
    keep[pass] = true;
    for (const auto predecessor : predecessors[pass]) {
      stack.push_back(predecessor);
    }
  }
  return keep;
}

void emit_schedule(
  GraphImpl& impl,
  const PassDependencyGraph& graph,
  const std::unordered_map<Pass*, size_t>& indices,
  const std::vector<size_t>& order,
  const std::vector<bool>& keep
) {
  std::vector<Pass*> ordered;
  ordered.reserve(order.size());
  for (const auto i : order) {
    if (keep[i]) {
      ordered.push_back(impl.passes_[i].get());
    }
  }
  impl.scheduled_passes_ = std::move(ordered);
  impl.pass_infos_.clear();
  impl.pass_infos_.reserve(graph.count());
  std::vector<bool> emitted(graph.count(), false);
  const auto emit_pass = [&](size_t index) {
    const auto& pass_impl = PassInternal::get(*impl.passes_[index]);
    emitted[index] = true;
    impl.pass_infos_.push_back(
      RenderGraph::PassInfo {
        impl.passes_[index]->name,
        pass_impl.enabled,
        pass_impl.enabled && !keep[index],
        pass_impl.image_writes,
        pass_impl.image_reads,
        impl.passes_[index]->id(),
      }
    );
  };
  for (auto* pass : impl.scheduled_passes_) {
    const auto found = indices.find(pass);
    if (found != indices.end()) {
      emit_pass(found->second);
    }
  }
  for (size_t i = 0; i < graph.count(); ++i) {
    if (!emitted[i]) {
      emit_pass(i);
    }
  }
}

struct ImageLifetime {
  bool seen = false;
  bool aliasable = true;
  int32_t first_pass = -1;
  int32_t last_pass = -1;
};

struct AliasCandidate {
  ImageId id;
  int32_t first_pass = 0;
  int32_t last_pass = 0;
  VkMemoryRequirements memory_requirements {};
  uint32_t slot = UINT32_MAX;
  ImageId predecessor = ImageId{};
};

struct AliasSlot {
  int32_t last_pass = -1;
  VkDeviceSize size = 0;
  VkDeviceSize alignment = 1;
  uint32_t memory_type_bits = 0;
  ImageId last_image = ImageId{};
};

struct AliasPacking {
  std::vector<AliasCandidate> candidates;
  std::vector<AliasSlot> slots;
};

void clear_alias_plan_state(GraphImpl& impl) {
  impl.alias_slot_last_.clear();
  impl.aliased_image_count_ = 0;
  impl.transient_memory_bytes_ = 0;
  impl.alias_plan_dirty_ = false;
}

void append_touched_image(std::vector<ImageId>& touched, ImageId id) {
  if (id != ImageId::swapchain() && id != ImageId{}) {
    touched.push_back(id);
  }
}

std::vector<ImageLifetime> compute_image_lifetimes(const GraphImpl& impl) {
  std::vector<ImageLifetime> lifetimes(impl.registered_.size());
  for (size_t pass_index = 0; pass_index < impl.scheduled_passes_.size(); ++pass_index) {
    const auto& pass_impl = PassInternal::get(*impl.scheduled_passes_[pass_index]);
    std::vector<ImageId> touched;
    touched.reserve(pass_impl.image_reads.size() + pass_impl.image_writes.size());
    for (auto id : pass_impl.image_reads) {
      append_touched_image(touched, id);
    }
    for (auto id : pass_impl.image_writes) {
      append_touched_image(touched, id);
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
        const bool reads = std::ranges::contains(pass_impl.image_reads, id);
        const bool writes = std::ranges::contains(pass_impl.image_writes, id);
        if (!writes || reads || !first_access_clean_overwrite(pass_impl, id)) {
          lt.aliasable = false;
        }
      }
      lt.last_pass = static_cast<int32_t>(pass_index);
    }
  }
  return lifetimes;
}

hierro::StatusOr<std::vector<AliasCandidate>> collect_alias_candidates(
  GraphImpl& impl,
  GpuContext& gpu,
  const std::vector<ImageLifetime>& lifetimes
) {
  std::vector<AliasCandidate> candidates;
  const vk::Device device = *gpu.device->device;
  for (size_t index = 1; index < impl.registered_.size(); ++index) {
    auto& slot = impl.registered_[index];
    if (!slot || slot->borrowed || slot->texture) {
      continue;
    }
    if (index < impl.exported_images_.size() && impl.exported_images_[index] != 0) {
      continue;
    }
    if (index >= lifetimes.size()) {
      continue;
    }
    const auto& lt = lifetimes[index];
    if (!lt.seen || !lt.aliasable) {
      continue;
    }
    AliasCandidate candidate;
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
  return candidates;
}

AliasPacking pack_alias_slots(std::vector<AliasCandidate> candidates) {
  std::sort(
    candidates.begin(),
    candidates.end(),
    [](const AliasCandidate& a, const AliasCandidate& b) {
      if (a.first_pass != b.first_pass) {
        return a.first_pass < b.first_pass;
      }
      return a.id.id < b.id.id;
    }
  );
  std::vector<AliasSlot> slots;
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
      AliasSlot slot;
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
  std::vector<AliasSlot> shared_slots;
  std::vector<uint32_t> slot_remap(slots.size(), UINT32_MAX);
  for (size_t i = 0; i < slots.size(); ++i) {
    if (slot_uses[i] >= 2) {
      slot_remap[i] = static_cast<uint32_t>(shared_slots.size());
      shared_slots.push_back(slots[i]);
    }
  }
  std::vector<AliasCandidate> shared_candidates;
  shared_candidates.reserve(candidates.size());
  for (auto candidate : candidates) {
    if (slot_uses[candidate.slot] < 2) {
      continue;
    }
    candidate.slot = slot_remap[candidate.slot];
    shared_candidates.push_back(candidate);
  }
  return AliasPacking {
    std::move(shared_candidates),
    std::move(shared_slots),
  };
}

hierro::StatusOr<std::vector<std::unique_ptr<AliasedAllocationBlock>>> allocate_alias_blocks(
  GpuContext& gpu,
  const std::vector<AliasSlot>& slots
) {
  std::vector<std::unique_ptr<AliasedAllocationBlock>> blocks;
  blocks.reserve(slots.size());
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
    blocks.push_back(std::move(block));
  }
  return blocks;
}

void rollback_alias_binding(
  GraphImpl& impl,
  const std::vector<size_t>& created_indices,
  std::vector<std::unique_ptr<AliasedAllocationBlock>>& new_blocks
) {
  for (const size_t index : created_indices) {
    auto& slot = impl.registered_[index];
    if (!slot) {
      continue;
    }
    slot->owned.reset();
    slot->aliased = false;
    slot->alias_first_pass = -1;
    slot->alias_last_pass = -1;
    slot->alias_slot = UINT32_MAX;
    slot->alias_predecessor = ImageId{};
    if (index < impl.current_image_states_.size()) {
      impl.current_image_states_[index] = {};
    }
    if (index < impl.initialized_images_.size()) {
      impl.initialized_images_[index] = 0;
    }
  }
  new_blocks.clear();
  impl.alias_slot_last_.clear();
  impl.aliased_image_count_ = 0;
  impl.transient_memory_bytes_ = 0;
  impl.alias_plan_dirty_ = true;
}

hierro::Status bind_aliased_images(
  GraphImpl& impl,
  GpuContext& gpu,
  const std::vector<AliasCandidate>& candidates,
  const std::vector<AliasSlot>& slots,
  std::vector<std::unique_ptr<AliasedAllocationBlock>>& new_blocks
) {
  std::vector<std::unique_ptr<Image>> replaced_images;
  for (const auto& candidate : candidates) {
    auto& entry = *impl.registered_[candidate.id.id];
    if (entry.owned) {
      replaced_images.push_back(std::move(entry.owned));
    }
  }
  if (!replaced_images.empty()) {
    RendererInternal::scheduler(*impl.renderer_)
      .defer_release(
        [images = std::move(replaced_images)]() mutable { images.clear(); }
      );
  }

  std::vector<size_t> created_indices;
  for (const auto& candidate : candidates) {
    auto& entry = *impl.registered_[candidate.id.id];
    auto created = Image::init_aliased(
      gpu,
      entry.info,
      new_blocks[candidate.slot]->allocation,
      0
    );
    if (!created) {
      rollback_alias_binding(impl, created_indices, new_blocks);
      return std::unexpected(created.error());
    }
    entry.owned = std::move(*created);
    entry.aliased = true;
    entry.alias_first_pass = candidate.first_pass;
    entry.alias_last_pass = candidate.last_pass;
    entry.alias_slot = candidate.slot;
    entry.alias_predecessor = candidate.predecessor;
    created_indices.push_back(candidate.id.id);
    if (candidate.id.id < impl.current_image_states_.size()) {
      impl.current_image_states_[candidate.id.id] = {};
    }
    if (candidate.id.id < impl.initialized_images_.size()) {
      impl.initialized_images_[candidate.id.id] = 0;
    }
    gpu.device->set_name(entry.owned->image, "rt:" + entry.name);
    gpu.device->set_name(*entry.owned->image_view, "rt:" + entry.name + ".view");
    const auto refresh =
      RendererInternal::refresh_desc(*impl.renderer_, candidate.id, *entry.owned);
    if (!refresh) {
      rollback_alias_binding(impl, created_indices, new_blocks);
      return std::unexpected(refresh.error());
    }
  }

  impl.aliased_blocks_ = std::move(new_blocks);
  impl.alias_slot_last_.clear();
  impl.alias_slot_last_.reserve(slots.size());
  for (const auto& slot : slots) {
    impl.alias_slot_last_.push_back(slot.last_image);
  }
  impl.aliased_image_count_ = candidates.size();
  VkDeviceSize total_bytes = 0;
  for (const auto& slot : slots) {
    total_bytes += slot.size;
  }
  impl.transient_memory_bytes_ = static_cast<size_t>(total_bytes);
  impl.alias_plan_dirty_ = false;
  return hierro::Ok();
}

using SwapchainStateList = std::vector<std::pair<vk::Image, ImageTracingState>>;

ImageTracingState* find_swapchain_state(SwapchainStateList& states, vk::Image image) {
  for (auto& [candidate, state] : states) {
    if (candidate == image) {
      return &state;
    }
  }
  return nullptr;
}

ImageTracingState& ensure_swapchain_state(SwapchainStateList& states, vk::Image image) {
  if (auto* state = find_swapchain_state(states, image); state) {
    return *state;
  }
  states.emplace_back(image, ImageTracingState {});
  return states.back().second;
}

void initialize_frame_plan(
  GraphImpl& impl,
  Image* swapchain_image,
  const RenderGraphExternalTarget* external
) {
  auto& plan = impl.frame_plan_;
  plan.present_barrier.reset();
  plan.swapchain_acquire_barrier.reset();
  plan.next_image_states.assign(
    impl.current_image_states_.begin(),
    impl.current_image_states_.end()
  );
  plan.next_buffer_states.assign(
    impl.current_buffer_states_.begin(),
    impl.current_buffer_states_.end()
  );
  plan.next_swapchain_states.assign(
    impl.swapchain_states_.begin(),
    impl.swapchain_states_.end()
  );
  plan.next_initialized_images.assign(
    impl.initialized_images_.begin(),
    impl.initialized_images_.end()
  );
  if (plan.next_image_states.size() < impl.registered_.size()) {
    plan.next_image_states.resize(impl.registered_.size());
  }
  if (plan.next_initialized_images.size() < impl.registered_.size()) {
    plan.next_initialized_images.resize(impl.registered_.size(), 0);
  }
  for (size_t index = 1; index < impl.registered_.size(); ++index) {
    auto& slot = impl.registered_[index];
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
  plan.passes.reserve(impl.scheduled_passes_.size());
  plan.passes.resize(impl.scheduled_passes_.size());

  if (external && swapchain_image) {
    ensure_swapchain_state(plan.next_swapchain_states, swapchain_image->image) =
      ImageTracingState {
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
                                          RendererInternal::gpu(*impl.renderer_)
                                            .device->queue_index
                                        )
                                        .setImage(swapchain_image->image)
                                        .setSubresourceRange(
                                          swapchain_image->image_view_info.subresourceRange
                                        );
    }
  }
}

void finalize_swapchain_present(
  GraphImpl& impl,
  Image* swapchain_image,
  const RenderGraphExternalTarget* external
) {
  if (!swapchain_image) {
    return;
  }
  auto& plan = impl.frame_plan_;
  auto& cur = ensure_swapchain_state(plan.next_swapchain_states, swapchain_image->image);
  const bool headless = !external && impl.renderer_->is_headless();
  const ImageTracingState final_state {
    headless ? vk::PipelineStageFlagBits2::eTransfer
             : vk::PipelineStageFlagBits2::eBottomOfPipe,
    headless ? vk::AccessFlagBits2::eTransferRead : vk::AccessFlagBits2::eNone,
    external ? external->final_layout
      : headless ? vk::ImageLayout::eTransferSrcOptimal
                 : vk::ImageLayout::ePresentSrcKHR,
  };
  auto barrier = RenderGraph::Impl::transition_barrier(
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
    barrier->srcQueueFamilyIndex = RendererInternal::gpu(*impl.renderer_).device->queue_index;
    barrier->dstQueueFamilyIndex = external->foreign_queue_family;
  }
  plan.present_barrier = barrier;
  cur = final_state;
}

void merge_expected_image(
  std::vector<std::pair<ImageId, ImageTracingState>>& expected,
  ImageId id,
  const ImageTracingState& state
) {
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
}

void merge_expected_buffer(
  std::vector<std::pair<BufferId, BufferTracingState>>& expected,
  BufferId id,
  const BufferTracingState& state
) {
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
}

hierro::Status prepare_expected_images(GraphImpl& impl, const Pass& pass) {
  const auto& pass_impl = PassInternal::get(pass);
  if (std::ranges::contains(pass_impl.image_reads, ImageId::swapchain())) {
    return hierro::Unsupported(
      "pass '" + pass.name + "' reads the swapchain target (unsupported)"
    );
  }
  if (
    pass_impl.is_compute
    && std::ranges::contains(pass_impl.image_writes, ImageId::swapchain())
  ) {
    return hierro::InvalidArgument(
      "compute pass '" + pass.name + "' writes the swapchain target"
    );
  }
  const vk::PipelineStageFlags2 read_stage = pass_impl.is_compute
    ? vk::PipelineStageFlagBits2::eComputeShader
    : vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eFragmentShader;

  // Deterministic expected-state order: read order, then write order, with
  // duplicate accesses merged in place.
  auto& expected = impl.expected_images_scratch_;
  expected.clear();

  if (pass_impl.is_copy) {
    if (
      pass_impl.copy_src == ImageId{} || pass_impl.copy_dst == ImageId{}
      || pass_impl.copy_src == pass_impl.copy_dst
      || pass_impl.copy_src == ImageId::swapchain()
      || pass_impl.copy_dst == ImageId::swapchain()
    ) {
      return hierro::InvalidArgument(
        "copy pass '" + pass.name + "' has invalid source/destination"
      );
    }
    auto* src_entry = impl.find(pass_impl.copy_src);
    auto* dst_entry = impl.find(pass_impl.copy_dst);
    if (!src_entry || !dst_entry) {
      return hierro::InvalidArgument(
        "copy pass '" + pass.name + "' references an unregistered image"
      );
    }
    if (dst_entry->borrowed) {
      return hierro::InvalidArgument(
        "copy pass '" + pass.name + "' writes an imported image"
      );
    }
    if (
      !(src_entry->info.usage & vk::ImageUsageFlagBits::eTransferSrc)
      || !(dst_entry->info.usage & vk::ImageUsageFlagBits::eTransferDst)
    ) {
      return hierro::InvalidArgument(
        "copy pass '" + pass.name + "' requires transfer-src/dst usage"
      );
    }
    if (
      src_entry->info.format != dst_entry->info.format
      || src_entry->info.extent.width != dst_entry->info.extent.width
      || src_entry->info.extent.height != dst_entry->info.extent.height
    ) {
      return hierro::InvalidArgument(
        "copy pass '" + pass.name + "' requires matching format and extent"
      );
    }
    if (
      src_entry->samples != SampleCount::e1 || dst_entry->samples != SampleCount::e1
      || is_depth_vk_format(src_entry->info.format)
      || src_entry->info.imageType != vk::ImageType::e2D
    ) {
      return hierro::InvalidArgument(
        "copy pass '" + pass.name + "' supports single-sample 2D color images"
      );
    }
    merge_expected_image(
      expected,
      pass_impl.copy_src,
      ImageTracingState { vk::PipelineStageFlagBits2::eTransfer,
                          vk::AccessFlagBits2::eTransferRead,
                          vk::ImageLayout::eTransferSrcOptimal }
    );
    merge_expected_image(
      expected,
      pass_impl.copy_dst,
      ImageTracingState { vk::PipelineStageFlagBits2::eTransfer,
                          vk::AccessFlagBits2::eTransferWrite,
                          vk::ImageLayout::eTransferDstOptimal }
    );
    return hierro::Ok();
  }

  for (auto id : pass_impl.image_reads) {
    auto* entry = impl.find(id);
    if (!entry) {
      return hierro::InvalidArgument(
        "pass '" + pass.name + "' reads " + impl.describe(id) + " which was not registered"
      );
    }
    if (!(entry->info.usage & vk::ImageUsageFlagBits::eSampled)) {
      return hierro::InvalidArgument(
        "pass '" + pass.name + "' samples " + impl.describe(id)
        + " but it lacks eSampled usage"
      );
    }
    merge_expected_image(
      expected,
      id,
      ImageTracingState { read_stage,
                          vk::AccessFlagBits2::eShaderRead,
                          vk::ImageLayout::eShaderReadOnlyOptimal }
    );
  }

  uint32_t depth_targets = 0;
  for (auto id : pass_impl.image_writes) {
    if (id == ImageId::swapchain()) {
      vk::AccessFlags2 swapchain_access = vk::AccessFlagBits2::eColorAttachmentWrite;
      auto color_it = pass_impl.color_attachments.find(ImageId::swapchain());
      if (
        color_it != pass_impl.color_attachments.end()
        && color_it->second.load_op == LoadOp::eLoad
      ) {
        swapchain_access |= vk::AccessFlagBits2::eColorAttachmentRead;
      }
      merge_expected_image(
        expected,
        id,
        ImageTracingState { vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                            swapchain_access,
                            vk::ImageLayout::eColorAttachmentOptimal }
      );
      continue;
    }
    auto* entry = impl.find(id);
    if (!entry) {
      return hierro::InvalidArgument(
        "pass '" + pass.name + "' writes " + impl.describe(id) + " which was not registered"
      );
    }
    if (entry->borrowed) {
      return hierro::InvalidArgument(
        "pass '" + pass.name + "' writes '" + entry->name + "' (imported, read-only)"
      );
    }
    const bool is_depth = is_depth_vk_format(entry->info.format);
    const bool loads_attachment = attachment_loads(pass_impl, id);
    if (!pass_impl.is_compute && is_depth) {
      if (++depth_targets > 1) {
        return hierro::InvalidArgument("pass writes multiple depth targets");
      }
    }
    vk::PipelineStageFlags2 write_stage;
    vk::AccessFlags2 write_access;
    vk::ImageLayout write_layout;
    if (pass_impl.is_compute) {
      if (is_depth || !(entry->info.usage & vk::ImageUsageFlagBits::eStorage)) {
        return hierro::InvalidArgument(
          "compute pass '" + pass.name + "' writes " + impl.describe(id)
          + " without a compatible storage image"
        );
      }
      write_stage = vk::PipelineStageFlagBits2::eComputeShader;
      write_access = vk::AccessFlagBits2::eShaderWrite;
      write_layout = vk::ImageLayout::eGeneral;
    } else if (is_depth) {
      if (!(entry->info.usage & vk::ImageUsageFlagBits::eDepthStencilAttachment)) {
        return hierro::InvalidArgument(
          "graphics pass '" + pass.name + "' writes depth target " + impl.describe(id)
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
          "graphics pass '" + pass.name + "' writes " + impl.describe(id)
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
    merge_expected_image(
      expected,
      id,
      ImageTracingState { write_stage, write_access, write_layout }
    );
  }
  return hierro::Ok();
}

hierro::Status emit_swapchain_image_barrier(
  GraphImpl& impl,
  const Pass& pass,
  FramePlan::PassPlan& pass_plan,
  Image* swapchain_image,
  const ImageTracingState& exp
) {
  if (!swapchain_image) {
    return hierro::FailedPrecondition(
      "pass '" + pass.name
      + "' writes the swapchain target but renderer is headless "
        "(no swapchain image). Render to a normal ImageId instead."
    );
  }
  auto& cur = ensure_swapchain_state(
    impl.frame_plan_.next_swapchain_states,
    swapchain_image->image
  );
  if (
    auto barrier = RenderGraph::Impl::transition_barrier(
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
  return hierro::Ok();
}

hierro::Status emit_regular_image_barrier(
  GraphImpl& impl,
  size_t pass_index,
  FramePlan::PassPlan& pass_plan,
  ImageId id,
  const ImageTracingState& exp
) {
  auto& plan = impl.frame_plan_;
  auto* entry = impl.find(id);
  if (!entry) {
    return hierro::Internal("missing image entry for barrier: " + impl.describe(id));
  }
  Image* image = entry->borrowed ? entry->borrowed : entry->owned.get();
  if (!image) {
    return hierro::Internal("missing image handle for barrier: " + impl.describe(id));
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
    } else if (entry->alias_slot < impl.alias_slot_last_.size()) {
      const auto last_id = impl.alias_slot_last_[entry->alias_slot];
      if (last_id.id < impl.current_image_states_.size()) {
        predecessor_state = &impl.current_image_states_[last_id.id];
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
      predecessor_stage =
        predecessor_state->stage | predecessor_state->last_write_stage;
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
  const bool read_only_pair = cur.layout == exp.layout && is_read_access(cur.access)
    && !is_write_access(cur.access) && is_read_access(exp.access)
    && !is_write_access(exp.access);
  const auto previous_last_write_stage = cur.last_write_stage;
  const auto previous_last_write_access = cur.last_write_access;
  if (
    auto barrier = RenderGraph::Impl::transition_barrier(
      cur,
      exp,
      image->image,
      range,
      vk::PipelineStageFlagBits2::eTopOfPipe
    )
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
  return hierro::Ok();
}

hierro::Status emit_image_barriers(
  GraphImpl& impl,
  size_t pass_index,
  const Pass& pass,
  FramePlan::PassPlan& pass_plan,
  Image* swapchain_image
) {
  for (auto& [id, exp] : impl.expected_images_scratch_) {
    if (id == ImageId::swapchain()) {
      HIERRO_RETURN_IF_ERROR(emit_swapchain_image_barrier(
        impl,
        pass,
        pass_plan,
        swapchain_image,
        exp
      ));
    } else {
      HIERRO_RETURN_IF_ERROR(emit_regular_image_barrier(
        impl,
        pass_index,
        pass_plan,
        id,
        exp
      ));
    }
  }
  return hierro::Ok();
}

hierro::Status collect_expected_buffers(GraphImpl& impl, const Pass& pass) {
  const auto& pass_impl = PassInternal::get(pass);
  const vk::PipelineStageFlags2 buffer_stage = pass_impl.is_compute
    ? vk::PipelineStageFlagBits2::eComputeShader
    : vk::PipelineStageFlagBits2::eVertexShader | vk::PipelineStageFlagBits2::eFragmentShader
      | vk::PipelineStageFlagBits2::eDrawIndirect;
  const vk::AccessFlags2 buffer_read_access = pass_impl.is_compute
    ? vk::AccessFlags2(vk::AccessFlagBits2::eShaderRead)
    : vk::AccessFlags2(
        vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eIndirectCommandRead
      );
  auto& expected_buffers = impl.expected_buffers_scratch_;
  expected_buffers.clear();
  for (auto id : pass_impl.buffer_reads) {
    if (!impl.buffer_entry(id)) {
      return hierro::InvalidArgument(
        "pass '" + pass.name + "' reads " + impl.describe(id) + " which was not registered"
      );
    }
    merge_expected_buffer(
      expected_buffers,
      id,
      BufferTracingState { buffer_stage, buffer_read_access }
    );
  }
  for (auto id : pass_impl.buffer_writes) {
    if (!impl.buffer_entry(id)) {
      return hierro::InvalidArgument(
        "pass '" + pass.name + "' writes " + impl.describe(id) + " which was not registered"
      );
    }
    merge_expected_buffer(
      expected_buffers,
      id,
      BufferTracingState { buffer_stage, vk::AccessFlagBits2::eShaderWrite }
    );
  }
  return hierro::Ok();
}

hierro::Status emit_buffer_barriers(GraphImpl& impl, FramePlan::PassPlan& pass_plan) {
  auto& plan = impl.frame_plan_;
  for (auto& [id, exp] : impl.expected_buffers_scratch_) {
    auto* entry = impl.buffer_entry(id);
    if (!entry) {
      return hierro::Internal("missing buffer entry for barrier: " + impl.describe(id));
    }
    if (!entry->buffer) {
      return hierro::NotInitialized("buffer " + impl.describe(id) + " has no native handle");
    }
    if (id.id >= plan.next_buffer_states.size()) {
      plan.next_buffer_states.resize(id.id + 1);
    }
    auto& cur = plan.next_buffer_states[id.id];
    const bool read_only_pair = is_read_access(cur.access) && !is_write_access(cur.access)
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
  return hierro::Ok();
}

void mark_initialized_images(GraphImpl& impl, const Pass& pass) {
  auto& plan = impl.frame_plan_;
  for (auto id : PassInternal::get(pass).image_writes) {
    if (id != ImageId::swapchain() && id != ImageId{}) {
      if (id.id >= plan.next_initialized_images.size()) {
        plan.next_initialized_images.resize(id.id + 1, 0);
      }
      plan.next_initialized_images[id.id] = 1;
    }
  }
}

} // namespace

hierro::Status RenderGraph::Impl::ensure_schedule() {
  if (!this->schedule_dirty_) {
    return hierro::Ok();
  }
  const size_t count = this->passes_.size();
  std::vector<bool> active(count, false);
  std::unordered_map<Pass*, size_t> indices;
  for (size_t i = 0; i < count; ++i) {
    auto& impl = PassInternal::get(*this->passes_[i]);
    indices.emplace(this->passes_[i].get(), i);
    if (impl.enabled) {
      active[i] = true;
    }
  }

  PassDependencyGraph graph(this->passes_, std::move(active));
  const size_t active_count = graph.active_count();
  HIERRO_RETURN_IF_ERROR(register_explicit_edges(*this, graph, indices));
  HIERRO_RETURN_IF_ERROR(check_pass_cycle(graph, active_count, "pass dependency"));

  // Explicit paths and ascending phases may reverse resource hazards' declaration order.
  const auto explicit_successors = graph.compute_explicit_successors();
  HIERRO_ASSIGN_OR_RETURN(auto accesses, collect_hazard_accesses(*this, graph));
  register_hazard_edges(*this, graph, explicit_successors, accesses);

  auto order = graph.topological_order();
  if (order.size() != active_count) {
    return InvalidArgument(graph.format_cycle("resource dependency", graph.find_cycle()));
  }

  const auto keep = compute_kept_passes(*this, graph, indices, order);
  emit_schedule(*this, graph, indices, order, keep);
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
    clear_alias_plan_state(*this);
    return hierro::Ok();
  }
  if (!this->has_external_roots_) {
    // Offscreen graphs without exported roots have no way to tell which
    // intermediate targets the caller will inspect via readback, so keep
    // every target independently addressable.
    clear_alias_plan_state(*this);
    return hierro::Ok();
  }

  const auto lifetimes = compute_image_lifetimes(*this);
  HIERRO_ASSIGN_OR_RETURN(auto candidates, collect_alias_candidates(*this, gpu, lifetimes));
  if (candidates.empty()) {
    clear_alias_plan_state(*this);
    return hierro::Ok();
  }
  auto packing = pack_alias_slots(std::move(candidates));
  if (packing.candidates.empty()) {
    clear_alias_plan_state(*this);
    return hierro::Ok();
  }
  HIERRO_ASSIGN_OR_RETURN(auto blocks, allocate_alias_blocks(gpu, packing.slots));
  return bind_aliased_images(*this, gpu, packing.candidates, packing.slots, blocks);
}

hierro::Status RenderGraph::Impl::build_frame_plan(
  Image* swapchain_image,
  const RenderGraphExternalTarget* external
) {
  HIERRO_RETURN_IF_ERROR(this->ensure_schedule());

  const hierro::Extent2D display_extent =
    external ? external->extent : this->renderer_->get_extent();
  const hierro::Extent2D render_extent = this->resolve_render_extent(display_extent);
  initialize_frame_plan(*this, swapchain_image, external);

  const std::span<Image*> table(this->image_table_);
  for (size_t pass_index = 0; pass_index < this->scheduled_passes_.size(); ++pass_index) {
    auto* pass = this->scheduled_passes_[pass_index];
    auto& pass_plan = this->frame_plan_.passes[pass_index];
    pass_plan.pass = pass;
    pass_plan.image_barriers.clear();
    pass_plan.buffer_barriers.clear();
    pass_plan.memory_barriers.clear();

    const auto& pass_impl = PassInternal::get(*pass);
    if (!pass_impl.is_compute) {
      HIERRO_ASSIGN_OR_RETURN(
        pass_plan.extent,
        this->resolve_pass_extent(*pass, table, display_extent, render_extent)
      );
    }
    HIERRO_RETURN_IF_ERROR(prepare_expected_images(*this, *pass));
    HIERRO_RETURN_IF_ERROR(
      emit_image_barriers(*this, pass_index, *pass, pass_plan, swapchain_image)
    );
    HIERRO_RETURN_IF_ERROR(collect_expected_buffers(*this, *pass));
    HIERRO_RETURN_IF_ERROR(emit_buffer_barriers(*this, pass_plan));
    mark_initialized_images(*this, *pass);
  }

  finalize_swapchain_present(*this, swapchain_image, external);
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

#pragma once

#include <cstddef>
#include <optional>
#include <set>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hierro {

struct DirectedGraph {
  std::vector<std::unordered_set<size_t>> outgoing;
  std::vector<size_t> indegree;

  explicit DirectedGraph(size_t node_count) :
    outgoing(node_count),
    indegree(node_count, 0) {}

  void add_edge(size_t from, size_t to) {
    if (from == to) {
      return;
    }
    if (this->outgoing[from].insert(to).second) {
      ++this->indegree[to];
    }
  }
};

// Deterministic Kahn ordering: the smallest ready node index wins ties, so
// unconstrained nodes preserve registration order.
inline std::optional<std::vector<size_t>> deterministic_topo_sort(
  size_t node_count,
  const std::vector<std::unordered_set<size_t>>& outgoing,
  std::vector<size_t> indegree
) {
  std::set<size_t> ready;
  for (size_t i = 0; i < node_count; ++i) {
    if (indegree[i] == 0) {
      ready.insert(i);
    }
  }
  std::vector<size_t> order;
  order.reserve(node_count);
  while (!ready.empty()) {
    const size_t current = *ready.begin();
    ready.erase(ready.begin());
    order.push_back(current);
    for (const auto next : outgoing[current]) {
      if (--indegree[next] == 0) {
        ready.insert(next);
      }
    }
  }
  if (order.size() != node_count) {
    return std::nullopt;
  }
  return order;
}

} // namespace hierro

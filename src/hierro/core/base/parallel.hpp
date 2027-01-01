#pragma once

#include "hierro/core/base/task_pool.hpp"
#include <entt/entt.hpp>
#include <algorithm>
#include <cstddef>
#include <functional>
#include <tuple>
#include <type_traits>
#include <utility>

namespace hierro {

// Parallel EnTT view iteration for value-only hot loops. It must never add,
// remove or otherwise structurally mutate entities/components.
template<typename View, typename Fn>
void parallel_each(TaskPool* pool, View view, size_t min_batch_size, Fn&& fn) {
  if (!pool) {
    view.each(std::forward<Fn>(fn));
    return;
  }
  const auto* storage = view.handle();
  const size_t count = storage->size();
  if (count <= std::max<size_t>(min_batch_size, 1)) {
    view.each(std::forward<Fn>(fn));
    return;
  }
  pool->parallel_for(count, min_batch_size, [&](size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
      const auto entity = (*storage)[i];
      if (!view.contains(entity)) {
        continue;
      }
      auto components = view.get(entity);
      std::apply(
        [&](auto&... component) {
          if constexpr (std::is_invocable_v<Fn&, entt::entity, decltype(component)...>) {
            std::invoke(fn, entity, component...);
          } else {
            std::invoke(fn, component...);
          }
        },
        components
      );
    }
  });
}

} // namespace hierro

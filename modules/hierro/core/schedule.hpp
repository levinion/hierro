#pragma once

#include "hierro/core/world.hpp"
#include "hierro/core/status.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <type_traits>
#include <utility>
#include <vector>

namespace hierro {

enum class Stage : uint8_t {
  Startup = 0,
  First,
  PreUpdate,
  Update,
  PostUpdate,
  RenderExtract,
  Render,
  Last,
  Count,
};

using SystemFn = std::function<hierro::Status(World&)>;

class Schedule {
public:
  void add_system(Stage stage, SystemFn fn);

  template<typename F>
    requires(!std::is_same_v<std::decay_t<F>, SystemFn>) && std::is_invocable_v<F&, World&>
  void add_system(Stage stage, F&& fn) {
    if (static_cast<size_t>(stage) >= kStageCount) {
      return;
    }
    using Result = std::invoke_result_t<F&, World&>;
    static_assert(
      std::is_void_v<Result> || std::is_convertible_v<Result, hierro::Status>,
      "systems must return void or hierro::Status"
    );
    this->systems_[static_cast<size_t>(stage)].emplace_back(
      [fn = std::forward<F>(fn)](World& world) mutable -> hierro::Status {
        if constexpr (std::is_void_v<Result>) {
          fn(world);
          return hierro::Ok();
        } else {
          return fn(world);
        }
      }
    );
  }

  hierro::Status run_stage(Stage stage, World& world);
  hierro::Status run_frame(World& world);

private:
  static constexpr size_t kStageCount = static_cast<size_t>(Stage::Count);
  std::array<std::vector<SystemFn>, kStageCount> systems_;
};

} // namespace hierro

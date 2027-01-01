#pragma once

#include "hierro/core/base/function.hpp"
#include "hierro/core/ecs/world.hpp"
#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#ifndef HIERRO_ENABLE_DEBUG_TOOLS
  #define HIERRO_ENABLE_DEBUG_TOOLS 1
#endif

namespace hierro {

class World;

struct DebugOverlayState {
  bool visible = true;
};

class DebugUi {
public:
  virtual ~DebugUi() = default;
  virtual void text(std::string_view str) = 0;
  virtual void text_muted(std::string_view str) = 0;
  virtual void separator() = 0;
  virtual bool checkbox(std::string_view label, bool& value) = 0;
  virtual bool slider_float(
    std::string_view label,
    float& value,
    float min_v,
    float max_v,
    std::string_view fmt = "%.3f"
  ) = 0;
  virtual bool slider_int(std::string_view label, int& value, int min_v, int max_v) = 0;
  virtual bool
  drag_float(std::string_view label, float& value, float speed, float min_v, float max_v) = 0;
  virtual bool
  combo(std::string_view label, int& current, std::span<const std::string_view> items) = 0;
  virtual bool button(std::string_view label) = 0;
  virtual bool collapsing_header(std::string_view label, bool default_open = false) = 0;
  virtual void progress_bar(float fraction, std::string_view label = {}) = 0;
  virtual void graph_image(std::string_view name, uint32_t width, uint32_t height) = 0;
  virtual void push_id(std::string_view id) = 0;
  virtual void pop_id() = 0;
};

using DebugPanelDraw = MoveOnlyFunction<void(World&, DebugUi&)>;

struct DebugPanelEntry {
  std::string title;
  int order = 0;
  bool default_open = false;
  DebugPanelDraw draw;
};

class DebugPanelRegistry {
public:
  DebugPanelRegistry() = default;

  DebugPanelRegistry(const DebugPanelRegistry& other) {
    for (const auto& entry : other.panels_) {
      this->panels_.push_back(
        DebugPanelEntry { entry.title, entry.order, entry.default_open, DebugPanelDraw {} }
      );
    }
  }

  DebugPanelRegistry& operator=(const DebugPanelRegistry& other) {
    if (this == &other) {
      return *this;
    }
    this->panels_.clear();
    for (const auto& entry : other.panels_) {
      this->panels_.push_back(
        DebugPanelEntry { entry.title, entry.order, entry.default_open, DebugPanelDraw {} }
      );
    }
    return *this;
  }

  DebugPanelRegistry(DebugPanelRegistry&&) noexcept = default;
  DebugPanelRegistry& operator=(DebugPanelRegistry&&) noexcept = default;

  void add_panel(std::string title, int order, bool default_open, DebugPanelDraw draw) {
    for (auto& entry : this->panels_) {
      if (entry.title == title) {
        entry.order = order;
        entry.default_open = default_open;
        entry.draw = std::move(draw);
        this->sort();
        return;
      }
    }
    this->panels_.push_back(
      DebugPanelEntry { std::move(title), order, default_open, std::move(draw) }
    );
    this->sort();
  }

  std::span<const DebugPanelEntry> panels() const {
    return this->panels_;
  }

private:
  void sort() {
    std::stable_sort(
      this->panels_.begin(),
      this->panels_.end(),
      [](const DebugPanelEntry& a, const DebugPanelEntry& b) { return a.order < b.order; }
    );
  }

  std::vector<DebugPanelEntry> panels_;
};

#if HIERRO_ENABLE_DEBUG_TOOLS
// Plugins call this from Stage::Startup. When DebugOverlayPlugin is absent the
// registry resource does not exist, so no panel state or draw closure is kept.
inline void register_debug_panel_if_present(
  World& world,
  std::string_view title,
  int order,
  bool default_open,
  DebugPanelDraw draw
) {
  if (auto* registry = world.try_resource<DebugPanelRegistry>(); registry) {
    registry->add_panel(std::string(title), order, default_open, std::move(draw));
  }
}

// Lambda overload: when the registry is absent the callable is never converted
// into a heap-backed panel closure.
template<typename Fn>
  requires(!std::is_same_v<std::remove_cvref_t<Fn>, DebugPanelDraw>)
inline void register_debug_panel_if_present(
  World& world,
  std::string_view title,
  int order,
  bool default_open,
  Fn&& draw
) {
  if (auto* registry = world.try_resource<DebugPanelRegistry>(); registry) {
    registry
      ->add_panel(std::string(title), order, default_open, DebugPanelDraw(std::forward<Fn>(draw)));
  }
}
#else
// In release builds the call is fully empty. No registry access, closure
// construction, or title string materialization remains.
inline void register_debug_panel_if_present(World&, std::string_view, int, bool, DebugPanelDraw) {}

template<typename Fn>
  requires(!std::is_same_v<std::remove_cvref_t<Fn>, DebugPanelDraw>)
inline void register_debug_panel_if_present(World&, std::string_view, int, bool, Fn&&) {}
#endif

} // namespace hierro

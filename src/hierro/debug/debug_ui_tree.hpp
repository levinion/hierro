#pragma once

#include "hierro/core/base/debug_panel.hpp"
#include <memory>
#include <span>

namespace hierro {

class World;

// Retained UiTree backend for DebugUi. Owns the ECS entities of the debug
// overlay window and reuses them by stable widget path between frames.
class DebugUiTree final: public DebugUi {
public:
  DebugUiTree();
  ~DebugUiTree() override;

  DebugUiTree(const DebugUiTree&) = delete;
  DebugUiTree& operator=(const DebugUiTree&) = delete;

  void render(World& world, std::span<const DebugPanelEntry> panels, bool& visible);
  void clear(World& world);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;

  void text(std::string_view str) override;
  void text_muted(std::string_view str) override;
  void separator() override;
  bool checkbox(std::string_view label, bool& value) override;
  bool slider_float(
    std::string_view label,
    float& value,
    float min_v,
    float max_v,
    std::string_view fmt = "%.3f"
  ) override;
  bool slider_int(std::string_view label, int& value, int min_v, int max_v) override;
  bool
  drag_float(std::string_view label, float& value, float speed, float min_v, float max_v) override;
  bool
  combo(std::string_view label, int& current, std::span<const std::string_view> items) override;
  bool button(std::string_view label) override;
  bool collapsing_header(std::string_view label, bool default_open = false) override;
  void progress_bar(float fraction, std::string_view label = {}) override;
  void graph_image(std::string_view name, uint32_t width, uint32_t height) override;
  void push_id(std::string_view id) override;
  void pop_id() override;
};

} // namespace hierro

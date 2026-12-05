#pragma once

#include "hierro/ui/ui_widgets.hpp"
#include <memory>

namespace hierro {

// Internal panel/surface implementation. The public scoped API is UiPanel and
// UiScope; this type is intentionally kept out of the public header.
struct UiPanelContext {
  explicit UiPanelContext(World& world, UiWidgetState& state);
  explicit UiPanelContext(World& world);
  ~UiPanelContext();

  UiPanelContext(const UiPanelContext&) = delete;
  UiPanelContext& operator=(const UiPanelContext&) = delete;

  void begin_panel(
    std::string_view title,
    glm::vec2 default_pos,
    glm::vec2 size,
    bool* visible = nullptr
  );
  void end_panel();
  bool collapsing_header(uint64_t id, std::string_view label, bool default_open = false);
  void text(std::string_view str);
  void text_muted(std::string_view str);
  void separator();
  bool checkbox(uint64_t id, std::string_view label, bool& value);
  bool button(uint64_t id, std::string_view label);
  bool slider_float(
    uint64_t id,
    std::string_view label,
    float& value,
    float min_v,
    float max_v,
    std::string_view fmt = "%.3f"
  );
  bool slider_int(uint64_t id, std::string_view label, int& value, int min_v, int max_v);
  bool
  text_input(uint64_t id, std::string_view label, std::string& value, std::string_view placeholder);
  bool drag_float(
    uint64_t id,
    std::string_view label,
    float& value,
    float speed,
    float min_v,
    float max_v
  );
  bool
  combo(uint64_t id, std::string_view label, int& current, std::span<const std::string_view> items);
  void progress_bar(float fraction, std::string_view label = {});
  void graph_image(ImageId id, uint32_t width, uint32_t height);
  uint64_t id(std::string_view label) const;
  void push_id(std::string_view id);
  void pop_id();
  void close_guide();
  UiWidgetState& state();
  bool is_minimized() const;

  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro

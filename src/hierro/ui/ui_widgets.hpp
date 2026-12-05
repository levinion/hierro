#pragma once

#include "hierro/core/handle.hpp"
#include "hierro/render/resource_id.hpp"
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hierro {

class World;

struct UiWidgetState {
  std::unordered_map<uint64_t, bool> collapsed;
  uint64_t active_id = 0;
  uint64_t open_combo_id = 0;
  glm::vec2 panel_pos { -1.f, -1.f };
  glm::vec2 panel_size { -1.f, -1.f };
  glm::vec2 drag_offset { 0.f };
  glm::vec2 resize_offset { 0.f };
  bool minimized = false;
  float popup_scroll = 0.f;
  float scroll_y = 0.f;
  uint64_t pending_combo_id = 0;
  int pending_combo_value = 0;
  uint64_t active_text_input_id = 0;
  size_t text_input_cursor = 0;
};

struct UiPanelContext;

// Scoped, C++-23-style widget surface. Every section is a closure scope; IDs,
// indentation and hit-region clips are managed automatically.
class UiScope {
public:
  UiScope(const UiScope&) = delete;
  UiScope& operator=(const UiScope&) = delete;

  template<typename Fn>
  void section(std::string_view title, bool default_open, Fn&& body) {
    const bool open = this->begin_section(title, default_open);
    if (open) {
      body(*this);
    }
    this->end_section(open);
  }

  void text(std::string_view str);
  void text_muted(std::string_view str);
  void separator();
  bool checkbox(std::string_view label, bool& value);
  bool button(std::string_view label);
  bool slider(
    std::string_view label,
    float& value,
    float min_v,
    float max_v,
    std::string_view fmt = "%.3f"
  );
  bool slider(std::string_view label, int& value, int min_v, int max_v);
  bool text_input(std::string_view label, std::string& value, std::string_view placeholder = {});
  bool drag(std::string_view label, float& value, float speed, float min_v, float max_v);
  bool combo(std::string_view label, int& current, std::span<const std::string_view> items);
  void progress_bar(float fraction, std::string_view label = {});
  void graph_image(ImageId id, uint32_t width, uint32_t height);

  // Compatibility bridge used by DebugUi adapters. Normal application code
  // should use section() and the scoped controls above.
  bool collapsing_header(std::string_view label, bool default_open = false);
  void push_id(std::string_view id);
  void pop_id();

private:
  friend class UiPanel;

  UiScope(UiPanelContext* context, bool active);

  bool active() const {
    return this->active_;
  }

  bool begin_section(std::string_view title, bool default_open);
  void end_section(bool open);

  UiPanelContext* context_ = nullptr;
  bool active_ = false;
};

class UiPanel {
public:
  UiPanel(World& world, UiWidgetState& state);
  ~UiPanel();

  UiPanel(const UiPanel&) = delete;
  UiPanel& operator=(const UiPanel&) = delete;

  template<typename Fn>
  void window(
    std::string_view title,
    glm::vec2 default_pos,
    glm::vec2 default_size,
    bool* visible,
    Fn&& body
  ) {
    UiScope scope = this->begin_window(title, default_pos, default_size, visible);
    if (scope.active()) {
      body(scope);
    }
    this->end_window();
  }

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;

  UiScope begin_window(
    std::string_view title,
    glm::vec2 default_pos,
    glm::vec2 default_size,
    bool* visible
  );
  void end_window();
};

} // namespace hierro

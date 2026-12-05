#pragma once

#include "hierro/core/handle.hpp"
#include "hierro/render/resource_id.hpp"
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
  bool minimized = false;
  float popup_scroll = 0.f;
  float scroll_y = 0.f;
};

// Immediate-mode widgets emitted through UiBuilder/UiDrawQueue/UiHitTestQueue.
// All dimensions are logical pixels and are scaled by SurfaceProvider content
// scale when commands and hit regions are submitted.
class UiPanelContext {
public:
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
  UiWidgetState& state();
  bool is_minimized() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro

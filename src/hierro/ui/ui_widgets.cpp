#include "hierro/ui/ui_widgets.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/surface_provider.hpp"
#include "hierro/core/world.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/ui/ui_builder.hpp"
#include "hierro/ui/ui_components.hpp"
#include "hierro/ui/ui_hit_test.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <utility>
#include <vector>

namespace hierro {
namespace {
  constexpr float kPanelHeader = 34.f;
  constexpr float kPanelPadding = 12.f;
  constexpr float kRowGap = 6.f;
  constexpr float kRowHeight = 26.f;

  uint64_t hash_text(std::string_view text, uint64_t seed = 1469598103934665603ull) {
    for (const unsigned char byte : text) {
      seed ^= byte;
      seed *= 1099511628211ull;
    }
    return seed;
  }

  UiRect physical_rect(float x, float y, float width, float height, float scale) {
    return UiRect {
      static_cast<int32_t>(std::lround(x * scale)),
      static_cast<int32_t>(std::lround(y * scale)),
      static_cast<uint32_t>(static_cast<float>(std::max(0L, std::lround(width * scale)))),
      static_cast<uint32_t>(static_cast<float>(std::max(0L, std::lround(height * scale)))),
    };
  }

} // namespace

struct UiPanelContext::Impl {
  Impl(World& world, UiWidgetState* external) : world(world), owned_state(), state(external) {
    if (!this->state) {
      this->state = &this->owned_state;
    }
    this->reset_frame();
  }

  void reset_frame() {
    this->queue = &this->world.ensure_resource<UiDrawQueue>();
    this->hits = &this->world.ensure_resource<UiHitTestQueue>();
    this->capture = &this->world.ensure_resource<UiInputCapture>();
    this->input = this->world.try_resource<Input>();
    this->font = nullptr;
    if (
      !this->world.has_resource<UiDefaultFont>()
      && this->world.try_resource<RenderDevice>() != nullptr
    ) {
      auto* render = this->world.try_resource<RenderDevice>();
      if (auto font = FontAtlas::create_builtin_bitmap(render->resources(), 1); font) {
        this->world.insert_resource<UiDefaultFont>(UiDefaultFont { std::move(*font) });
      }
    }
    if (auto* fallback = this->world.try_resource<UiDefaultFont>(); fallback) {
      this->font = &fallback->font;
    }
    this->scale = 1.f;
    if (
      auto* surface = this->world.try_resource<std::shared_ptr<SurfaceProvider>>();
      surface && *surface
    ) {
      this->scale = std::max((*surface)->content_scale(), 0.0001f);
    }
    this->mouse = this->input ? this->input->mouse_position() : glm::vec2 {};
    this->mouse_physical = this->mouse * this->scale;
    this->panel_open = false;
    this->builder.reset();
    this->id_stack.clear();
    this->content_used = 0.f;
  }

  float font_height() const {
    return this->font && this->font->valid() ? std::max(this->font->line_height(), 1.f) : 18.f;
  }

  bool hovered(float x, float y, float width, float height, float radius = 0.f) const {
    const auto rect = physical_rect(x, y, width, height, this->scale);
    return UiHitTestQueue::rounded_rect_contains(
      rect,
      glm::vec4(radius * this->scale),
      this->mouse_physical
    );
  }

  bool hovered_row(float height = kRowHeight) const {
    return this->hovered(this->content_x, this->row_top(), this->content_width, height);
  }

  void capture_hover(bool hover) {
    if (hover && this->capture) {
      this->capture->want_mouse = true;
    }
  }

  float row_top() const {
    return this->content_y - this->state->scroll_y + this->content_used;
  }

  void advance(float height) {
    this->content_used += height + kRowGap;
  }

  void draw_text(std::string_view text, float x, float y, uint32_t color, float max_width = -1.f) {
    if (!this->builder || !this->font || !this->font->valid() || text.empty()) {
      return;
    }
    const float width = max_width < 0.f ? this->content_width : max_width;
    this->builder->add_text_scaled(
      *this->font,
      glm::vec2(x * this->scale, y * this->scale),
      text,
      color,
      width * this->scale,
      this->scale
    );
  }

  void draw_rect(
    float x,
    float y,
    float width,
    float height,
    float radius,
    uint32_t fill,
    float border_width = 0.f,
    uint32_t border = 0u
  ) {
    if (!this->builder || width <= 0.f || height <= 0.f) {
      return;
    }
    this->builder->add_rounded_rect(
      physical_rect(x, y, width, height, this->scale),
      glm::vec4(radius * this->scale),
      fill,
      border_width * this->scale,
      border
    );
  }

  void hit(uint64_t widget_id, float x, float y, float width, float height, float radius) {
    this->hits->submit(
      UiHitRegion {
        .id = widget_id,
        .z_layer = ui_layer::kDebug,
        .bounds = physical_rect(x, y, width, height, this->scale),
        .corner_radii = glm::vec4(radius * this->scale),
        .clip = {},
        .opaque_to_pointer = true,
      }
    );
  }

  bool clicked(bool hover) const {
    return hover && this->input && this->input->just_released(MouseButton::Left);
  }

  bool mouse_down() const {
    return this->input && this->input->pressed(MouseButton::Left);
  }

  World& world;
  UiWidgetState owned_state;
  UiWidgetState* state = nullptr;
  UiDrawQueue* queue = nullptr;
  UiHitTestQueue* hits = nullptr;
  UiInputCapture* capture = nullptr;
  Input* input = nullptr;
  const FontAtlas* font = nullptr;
  std::unique_ptr<UiBuilder> builder;
  std::vector<uint64_t> id_stack;
  float scale = 1.f;
  glm::vec2 mouse {};
  glm::vec2 mouse_physical {};
  float content_x = 0.f;
  float content_y = 0.f;
  float content_width = 0.f;
  float content_bottom = 0.f;
  float content_used = 0.f;
  UiRect content_clip {};
  float panel_scroll_step = 28.f;
  bool hover_panel = false;
  bool panel_open = false;
  uint64_t panel_id = 0;
  uint64_t drag_id = 0;
  uint64_t close_id = 0;
  bool* visible = nullptr;
};

UiPanelContext::UiPanelContext(World& world, UiWidgetState& state) :
  impl_(std::make_unique<Impl>(world, &state)) {}

UiPanelContext::UiPanelContext(World& world) : impl_(std::make_unique<Impl>(world, nullptr)) {}

UiPanelContext::~UiPanelContext() = default;

UiWidgetState& UiPanelContext::state() {
  return *this->impl_->state;
}

uint64_t UiPanelContext::id(std::string_view label) const {
  uint64_t value = 1469598103934665603ull;
  for (const auto parent : this->impl_->id_stack) {
    value ^= parent;
    value *= 1099511628211ull;
  }
  return hash_text(label, value);
}

void UiPanelContext::push_id(std::string_view label) {
  this->impl_->id_stack.push_back(this->id(label));
}

void UiPanelContext::pop_id() {
  if (!this->impl_->id_stack.empty()) {
    this->impl_->id_stack.pop_back();
  }
}

void UiPanelContext::begin_panel(
  std::string_view title,
  glm::vec2 default_pos,
  glm::vec2 size,
  bool* visible
) {
  auto& impl = *this->impl_;
  impl.reset_frame();
  if (visible && !*visible) {
    return;
  }
  impl.visible = visible;
  if (impl.state->panel_pos.x < 0.f) {
    impl.state->panel_pos = default_pos;
  }
  impl.panel_id = this->id(title);
  impl.drag_id = impl.panel_id ^ 0x6a09e667f3bcc909ull;
  impl.close_id = impl.panel_id ^ 0xbb67ae8584caa73bull;
  if (impl.state->active_id == impl.drag_id) {
    if (impl.input && impl.mouse_down()) {
      impl.state->panel_pos += impl.input->mouse_delta();
      if (impl.capture) {
        impl.capture->want_mouse = true;
      }
    } else {
      impl.state->active_id = 0;
    }
  }

  const glm::vec2 panel_pos = impl.state->panel_pos;
  const UiRect panel_rect = physical_rect(panel_pos.x, panel_pos.y, size.x, size.y, impl.scale);
  impl.hover_panel = UiHitTestQueue::rounded_rect_contains(
    panel_rect,
    glm::vec4(14.f * impl.scale),
    impl.mouse_physical
  );
  impl.capture_hover(impl.hover_panel);
  if (impl.hover_panel && impl.input && impl.input->scroll_delta().y != 0.f) {
    impl.state->scroll_y =
      std::max(0.f, impl.state->scroll_y - impl.input->scroll_delta().y * impl.panel_scroll_step);
    if (impl.capture) {
      impl.capture->want_mouse = true;
    }
  }

  impl.builder = std::make_unique<UiBuilder>(ui_layer::kDebug);
  impl.builder->add_backdrop_blur(
    panel_rect,
    glm::vec4(12.f * impl.scale),
    12.f * impl.scale,
    0x55101820u,
    1.f,
    0xffffff24u
  );
  impl.builder->add_shadow(
    panel_rect,
    glm::vec4(12.f * impl.scale),
    glm::vec2(0.f, 6.f * impl.scale),
    16.f * impl.scale,
    0x00000099u
  );
  impl.builder->add_rounded_rect(
    panel_rect,
    glm::vec4(12.f * impl.scale),
    0x0f141cc8u,
    1.f * impl.scale,
    0xffffff24u
  );
  impl.draw_text(
    title,
    panel_pos.x + 14.f,
    panel_pos.y + (kPanelHeader - impl.font_height()) * 0.5f,
    0xffffffffu
  );
  impl.draw_rect(
    panel_pos.x + kPanelPadding,
    panel_pos.y + kPanelHeader - 1.f,
    size.x - kPanelPadding * 2.f,
    1.f,
    0.f,
    0xffffff12u
  );

  const auto close_rect =
    physical_rect(panel_pos.x + size.x - 32.f, panel_pos.y + 5.f, 24.f, 24.f, impl.scale);
  const bool close_hovered = UiHitTestQueue::rounded_rect_contains(
    close_rect,
    glm::vec4(7.f * impl.scale),
    impl.mouse_physical
  );
  impl.builder->add_rounded_rect(
    close_rect,
    glm::vec4(7.f * impl.scale),
    close_hovered ? 0xffffff33u : 0xffffff12u
  );
  impl.draw_text("x", panel_pos.x + size.x - 25.f, panel_pos.y + 6.f, 0xffffffffu);
  impl.hits->submit(
    UiHitRegion {
      .id = impl.close_id,
      .z_layer = ui_layer::kDebug,
      .bounds = close_rect,
      .corner_radii = glm::vec4(7.f * impl.scale),
      .clip = {},
      .opaque_to_pointer = true,
    }
  );
  impl.hits->submit(
    UiHitRegion {
      .id = impl.panel_id,
      .z_layer = ui_layer::kDebug,
      .bounds = panel_rect,
      .corner_radii = glm::vec4(14.f * impl.scale),
      .clip = {},
      .opaque_to_pointer = true,
    }
  );

  const bool title_hovered =
    impl.hovered(panel_pos.x + 8.f, panel_pos.y + 4.f, size.x - 44.f, 26.f, 8.f);
  if (impl.input && impl.input->just_pressed(MouseButton::Left) && title_hovered) {
    impl.state->active_id = impl.drag_id;
    if (impl.capture) {
      impl.capture->want_mouse = true;
    }
  }
  if (impl.clicked(close_hovered)) {
    if (impl.visible) {
      *impl.visible = false;
    }
  }

  impl.content_x = panel_pos.x + kPanelPadding;
  impl.content_y = panel_pos.y + kPanelHeader;
  impl.content_width = std::max(0.f, size.x - kPanelPadding * 2.f);
  impl.content_bottom = panel_pos.y + size.y - 8.f;
  impl.content_used = 0.f;
  impl.content_clip = physical_rect(
    impl.content_x,
    impl.content_y,
    impl.content_width,
    std::max(0.f, impl.content_bottom - impl.content_y),
    impl.scale
  );
  impl.builder->push_clip(impl.content_clip);
  impl.panel_open = true;
}

void UiPanelContext::end_panel() {
  auto& impl = *this->impl_;
  if (!impl.panel_open) {
    return;
  }
  const float content_height =
    std::max(0.f, impl.content_used - (impl.content_used > 0.f ? kRowGap : 0.f));
  const float viewport = std::max(0.f, impl.content_bottom - impl.content_y);
  const float max_scroll = std::max(0.f, content_height - viewport);
  impl.state->scroll_y = std::clamp(impl.state->scroll_y, 0.f, max_scroll);
  impl.builder->pop_clip();
  if (content_height > viewport && viewport > 0.f) {
    const int32_t track_width = std::max(2, int32_t(4.f * impl.scale));
    const int32_t track_x = int32_t((impl.content_x + impl.content_width - 4.f) * impl.scale);
    const int32_t track_y = int32_t(impl.content_y * impl.scale);
    const int32_t track_height = std::max(1, int32_t(viewport * impl.scale));
    const float thumb_height =
      std::max(20.f * impl.scale, float(track_height) * viewport / content_height);
    const int32_t thumb_y =
      track_y + int32_t((float(track_height) - thumb_height) * (impl.state->scroll_y / max_scroll));
    impl.builder->add_rounded_rect(
      UiRect { track_x, track_y, uint32_t(track_width), uint32_t(track_height) },
      glm::vec4(float(track_width) * 0.5f),
      0xffffff18u
    );
    impl.builder->add_rounded_rect(
      UiRect {
        track_x,
        thumb_y,
        uint32_t(track_width),
        uint32_t(std::max(1.f, thumb_height)),
      },
      glm::vec4(float(track_width) * 0.5f),
      0xffffff66u
    );
  }
  impl.builder->submit(*impl.queue);
  impl.capture_hover(impl.hover_panel || impl.state->active_id != 0);
  impl.panel_open = false;
  impl.builder.reset();
}

bool UiPanelContext::collapsing_header(
  uint64_t header_id,
  std::string_view label,
  bool default_open
) {
  auto& impl = *this->impl_;
  if (!impl.panel_open) {
    return false;
  }
  auto found = impl.state->collapsed.find(header_id);
  if (found == impl.state->collapsed.end()) {
    found = impl.state->collapsed.emplace(header_id, !default_open).first;
  }
  const bool open = !found->second;
  const float y = impl.row_top();
  const bool hover = impl.hovered_row(kRowHeight);
  impl.capture_hover(hover || impl.state->active_id == header_id);
  impl.draw_rect(
    impl.content_x,
    y,
    impl.content_width,
    kRowHeight,
    6.f,
    hover ? 0xffffff1cu : 0xffffff0au
  );
  impl.draw_text(open ? "v" : ">", impl.content_x + 8.f, y + 4.f, 0x99ccffffu);
  impl.draw_text(label, impl.content_x + 26.f, y + 4.f, 0xffffffffu);
  impl.hit(header_id, impl.content_x, y, impl.content_width, kRowHeight, 6.f);
  bool toggled = false;
  if (impl.clicked(hover)) {
    found->second = !found->second;
    toggled = true;
  }
  impl.advance(kRowHeight);
  return toggled ? !found->second : open;
}

void UiPanelContext::text(std::string_view str) {
  auto& impl = *this->impl_;
  if (!impl.panel_open) {
    return;
  }
  const auto measured = impl.font && impl.font->valid()
    ? impl.font->measure_text(str, impl.content_width)
    : glm::vec2 {};
  const float height = std::max(impl.font_height(), measured.y);
  impl.draw_text(str, impl.content_x, impl.row_top(), 0xffffffffu);
  impl.advance(height + 4.f);
}

void UiPanelContext::text_muted(std::string_view str) {
  auto& impl = *this->impl_;
  if (!impl.panel_open) {
    return;
  }
  const auto measured = impl.font && impl.font->valid()
    ? impl.font->measure_text(str, impl.content_width)
    : glm::vec2 {};
  const float height = std::max(impl.font_height(), measured.y);
  impl.draw_text(str, impl.content_x, impl.row_top(), 0x9aa7b8ffu);
  impl.advance(height + 4.f);
}

void UiPanelContext::separator() {
  auto& impl = *this->impl_;
  if (!impl.panel_open) {
    return;
  }
  impl.draw_rect(impl.content_x, impl.row_top() + 3.f, impl.content_width, 1.f, 0.f, 0xffffff22u);
  impl.advance(8.f);
}

bool UiPanelContext::checkbox(uint64_t checkbox_id, std::string_view label, bool& value) {
  auto& impl = *this->impl_;
  if (!impl.panel_open) {
    return false;
  }
  const float y = impl.row_top();
  const bool hover = impl.hovered_row(24.f);
  impl.capture_hover(hover);
  impl.draw_rect(
    impl.content_x,
    y + 3.f,
    18.f,
    18.f,
    4.f,
    value ? 0x4c8bf5ffu : 0x24303fccu,
    1.f,
    0xffffff44u
  );
  if (value) {
    impl.draw_rect(impl.content_x + 5.f, y + 8.f, 8.f, 8.f, 2.f, 0xffffffffu);
  }
  impl.draw_text(label, impl.content_x + 26.f, y + 2.f, 0xffffffffu);
  impl.hit(checkbox_id, impl.content_x, y, impl.content_width, 24.f, 4.f);
  bool changed = false;
  if (impl.clicked(hover)) {
    value = !value;
    changed = true;
  }
  impl.advance(24.f);
  return changed;
}

bool UiPanelContext::button(uint64_t button_id, std::string_view label) {
  auto& impl = *this->impl_;
  if (!impl.panel_open) {
    return false;
  }
  const float y = impl.row_top();
  const bool hover = impl.hovered_row(kRowHeight);
  impl.capture_hover(hover);
  impl.draw_rect(
    impl.content_x,
    y,
    impl.content_width,
    kRowHeight,
    6.f,
    hover ? 0x4c8bf5ffu : 0x2a3b50eeu,
    1.f,
    0xffffff44u
  );
  impl.draw_text(label, impl.content_x + 10.f, y + 4.f, 0xffffffffu);
  impl.hit(button_id, impl.content_x, y, impl.content_width, kRowHeight, 6.f);
  const bool clicked = impl.clicked(hover);
  impl.advance(kRowHeight);
  return clicked;
}

bool UiPanelContext::slider_float(
  uint64_t slider_id,
  std::string_view label,
  float& value,
  float min_v,
  float max_v,
  std::string_view fmt
) {
  auto& impl = *this->impl_;
  if (!impl.panel_open) {
    return false;
  }
  const float y = impl.row_top();
  const float track_y = y + 21.f;
  const bool hover =
    impl.hovered(impl.content_x, track_y, impl.content_width, 9.f, 4.f) || impl.hovered_row(36.f);
  impl.capture_hover(hover || impl.state->active_id == slider_id);
  bool changed = false;
  if (hover && impl.input && impl.input->just_pressed(MouseButton::Left)) {
    impl.state->active_id = slider_id;
  }
  if (impl.state->active_id == slider_id && impl.input && impl.input->pressed(MouseButton::Left)) {
    if (impl.capture) {
      impl.capture->want_mouse = true;
    }
    const float denominator = std::max(1.f, impl.content_width);
    const float fraction = std::clamp((impl.mouse.x - impl.content_x) / denominator, 0.f, 1.f);
    const float next = min_v + (max_v - min_v) * fraction;
    changed = next != value;
    value = next;
  }
  if (impl.state->active_id == slider_id && impl.input && !impl.input->pressed(MouseButton::Left)) {
    impl.state->active_id = 0;
  }
  const float fraction =
    max_v > min_v ? std::clamp((value - min_v) / (max_v - min_v), 0.f, 1.f) : 0.f;
  char number[96];
  std::snprintf(number, sizeof(number), std::string(fmt).c_str(), double(value));
  impl.draw_text(label, impl.content_x, y, 0xdce7f5ffu);
  impl.draw_text(number, impl.content_x + impl.content_width - 70.f, y, 0xffffffffu);
  impl.draw_rect(impl.content_x, track_y, impl.content_width, 8.f, 4.f, 0xffffff20u);
  impl.draw_rect(impl.content_x, track_y, impl.content_width * fraction, 8.f, 4.f, 0x4c8bf5ffu);
  impl.hit(slider_id, impl.content_x, track_y, impl.content_width, 12.f, 4.f);
  impl.advance(36.f);
  return changed;
}

bool UiPanelContext::slider_int(
  uint64_t slider_id,
  std::string_view label,
  int& value,
  int min_v,
  int max_v
) {
  float as_float = float(value);
  const bool changed =
    this->slider_float(slider_id, label, as_float, float(min_v), float(max_v), "%.0f");
  const int next = std::clamp(int(std::lround(as_float)), min_v, max_v);
  const bool value_changed = next != value;
  value = next;
  return changed && value_changed;
}

bool UiPanelContext::drag_float(
  uint64_t drag_id,
  std::string_view label,
  float& value,
  float speed,
  float min_v,
  float max_v
) {
  auto& impl = *this->impl_;
  if (!impl.panel_open) {
    return false;
  }
  const float y = impl.row_top();
  const bool hover = impl.hovered_row(36.f);
  impl.capture_hover(hover || impl.state->active_id == drag_id);
  if (hover && impl.input && impl.input->just_pressed(MouseButton::Left)) {
    impl.state->active_id = drag_id;
  }
  bool changed = false;
  if (impl.state->active_id == drag_id && impl.input && impl.input->pressed(MouseButton::Left)) {
    if (impl.capture) {
      impl.capture->want_mouse = true;
    }
    const float next = value + impl.input->mouse_delta().x * speed;
    const float clamped = std::clamp(next, min_v, max_v);
    changed = clamped != value;
    value = clamped;
  }
  if (impl.state->active_id == drag_id && impl.input && !impl.input->pressed(MouseButton::Left)) {
    impl.state->active_id = 0;
  }
  char number[96];
  std::snprintf(number, sizeof(number), "%.3f", double(value));
  impl.draw_text(label, impl.content_x, y, 0xdce7f5ffu);
  impl.draw_text(number, impl.content_x + impl.content_width - 70.f, y, 0xffffffffu);
  const float fraction =
    max_v > min_v ? std::clamp((value - min_v) / (max_v - min_v), 0.f, 1.f) : 0.f;
  impl.draw_rect(impl.content_x, y + 21.f, impl.content_width, 8.f, 4.f, 0xffffff20u);
  impl.draw_rect(impl.content_x, y + 21.f, impl.content_width * fraction, 8.f, 4.f, 0x4c8bf5ffu);
  impl.hit(drag_id, impl.content_x, y, impl.content_width, 32.f, 4.f);
  impl.advance(36.f);
  return changed;
}

bool UiPanelContext::combo(
  uint64_t combo_id,
  std::string_view label,
  int& current,
  std::span<const std::string_view> items
) {
  auto& impl = *this->impl_;
  if (!impl.panel_open) {
    return false;
  }
  const float y = impl.row_top();
  const bool hover = impl.hovered_row(kRowHeight);
  impl.capture_hover(hover || impl.state->open_combo_id == combo_id);
  impl.draw_rect(
    impl.content_x,
    y,
    impl.content_width,
    kRowHeight,
    6.f,
    hover ? 0x30475feeu : 0x1e2b3beeu,
    1.f,
    0xffffff33u
  );
  const std::string_view current_text =
    current >= 0 && size_t(current) < items.size() ? items[size_t(current)] : "None";
  impl.draw_text(label, impl.content_x + 10.f, y + 4.f, 0xdce7f5ffu);
  impl.draw_text(current_text, impl.content_x + impl.content_width - 100.f, y + 4.f, 0xffffffffu);
  impl.draw_text("v", impl.content_x + impl.content_width - 18.f, y + 4.f, 0x99ccffffu);
  impl.hit(combo_id, impl.content_x, y, impl.content_width, kRowHeight, 6.f);
  bool changed = false;
  if (impl.clicked(hover)) {
    if (impl.state->open_combo_id == combo_id) {
      impl.state->open_combo_id = 0;
    } else {
      impl.state->open_combo_id = combo_id;
    }
  }
  if (impl.state->open_combo_id == combo_id && !items.empty()) {
    bool inside_options = hover;
    impl.builder->pop_clip();
    const float option_top = y + kRowHeight + 2.f;
    for (size_t i = 0; i < items.size(); ++i) {
      const float option_y = option_top + float(i) * 24.f;
      const bool option_hover =
        impl.hovered(impl.content_x, option_y, impl.content_width, 24.f, 4.f);
      inside_options = inside_options || option_hover;
      impl.capture_hover(option_hover);
      impl.draw_rect(
        impl.content_x,
        option_y,
        impl.content_width,
        24.f,
        4.f,
        option_hover ? 0x4c8bf5ffu : 0x15202feeu
      );
      impl.draw_text(items[i], impl.content_x + 10.f, option_y + 2.f, 0xffffffffu);
      const uint64_t option_id = combo_id ^ (0x9e3779b97f4a7c15ull * (i + 1));
      impl.hit(option_id, impl.content_x, option_y, impl.content_width, 24.f, 4.f);
      if (impl.clicked(option_hover)) {
        current = int(i);
        impl.state->open_combo_id = 0;
        changed = true;
      }
    }
    impl.builder->push_clip(physical_rect(
      impl.content_x,
      impl.content_y,
      impl.content_width,
      std::max(0.f, impl.content_bottom - impl.content_y),
      impl.scale
    ));
    if (impl.input && impl.input->just_pressed(MouseButton::Left) && !inside_options) {
      impl.state->open_combo_id = 0;
    }
  }
  impl.advance(kRowHeight);
  return changed;
}

void UiPanelContext::progress_bar(float fraction, std::string_view label) {
  auto& impl = *this->impl_;
  if (!impl.panel_open) {
    return;
  }
  const float y = impl.row_top();
  const float clamped = std::clamp(fraction, 0.f, 1.f);
  const float label_height = label.empty() ? 0.f : impl.font_height();
  if (!label.empty()) {
    impl.draw_text(label, impl.content_x, y, 0xffffffffu, 0.f);
  }
  const float bar_y = y + label_height + (label.empty() ? 0.f : 3.f);
  impl.draw_rect(impl.content_x, bar_y, impl.content_width, 7.f, 3.5f, 0xffffff20u);
  impl.draw_rect(impl.content_x, bar_y, impl.content_width * clamped, 7.f, 3.5f, 0x4c8bf5ffu);
  impl.advance(label_height + 12.f);
}

void UiPanelContext::graph_image(ImageId image, uint32_t width, uint32_t height) {
  auto& impl = *this->impl_;
  if (!impl.panel_open || !impl.builder || width == 0 || height == 0) {
    return;
  }
  const float y = impl.row_top();
  const float draw_width = std::min(float(width), impl.content_width);
  const float draw_height = float(height) * draw_width / float(width);
  if (draw_width <= 0.f || draw_height <= 0.f) {
    return;
  }
  impl.builder->add_graph_image(
    physical_rect(impl.content_x, y, draw_width, draw_height, impl.scale),
    image,
    glm::vec4(6.f * impl.scale)
  );
  impl.advance(draw_height + 4.f);
}

} // namespace hierro

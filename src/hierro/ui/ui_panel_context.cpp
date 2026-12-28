#include "hierro/ui/ui_widgets.hpp"
#include "hierro/ui/ui_widgets_internal.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/surface_provider.hpp"
#include "hierro/core/time.hpp"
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

std::string truncate_to_width(const FontAtlas* font, std::string_view text, float max_width) {
  if (!font || !font->valid() || max_width <= 0.f || text.empty()) {
    return std::string(text);
  }
  if (font->measure_text(text).x <= max_width) {
    return std::string(text);
  }
  constexpr std::string_view ellipsis = "...";
  const float ellipsis_width = font->measure_text(ellipsis).x;
  std::string result;
  result.reserve(text.size());
  for (const char byte : text) {
    std::string next = result;
    next.push_back(byte);
    if (font->measure_text(next).x + ellipsis_width > max_width) {
      break;
    }
    result.push_back(byte);
  }
  result += ellipsis;
  return result;
}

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
    this->content_open = false;
    this->builder.reset();
    this->id_stack.clear();
    this->indent_stack.clear();
    this->content_indent = 0.f;
    this->guides.clear();
    this->content_used = 0.f;
    this->popup = {};
    this->popup_consumed = false;
    this->viewport = glm::vec2(800.f, 600.f);
    if (auto* render = this->world.try_resource<RenderDevice>(); render) {
      const auto extent = render->get_renderer().get_extent();
      if (extent.width > 0 && extent.height > 0) {
        this->viewport = glm::vec2(float(extent.width), float(extent.height)) / this->scale;
      }
    }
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

  float content_left() const {
    return this->content_x + this->content_indent;
  }

  float content_available_width() const {
    return std::max(0.f, this->content_width - this->content_indent);
  }

  bool hovered_row(float height = kRowHeight) const {
    return this
      ->hovered(this->content_left(), this->row_top(), this->content_available_width(), height);
  }

  void capture_hover(bool hover) {
    if (hover && this->capture) {
      this->capture->want_mouse = true;
    }
  }

  float row_top() const {
    return this->content_y - this->state->scroll_y + this->content_used;
  }

  float content_end() const {
    return this->row_top() - (this->content_used > 0.f ? kRowGap : 0.f);
  }

  void advance(float height) {
    this->content_used += height + kRowGap;
  }

  void draw_text(std::string_view text, float x, float y, uint32_t color, float max_width = -1.f) {
    if (!this->builder || !this->font || !this->font->valid() || text.empty()) {
      return;
    }
    const float width = max_width < 0.f ? this->content_available_width() : max_width;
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

  bool popup_contains_pointer() const {
    if (this->popup_consumed) {
      return true;
    }
    if (!this->popup.open || this->popup.height <= 0.f) {
      return false;
    }
    return this->mouse.x >= this->popup.x && this->mouse.x <= this->popup.x + this->popup.width
      && this->mouse.y >= this->popup.y && this->mouse.y <= this->popup.y + this->popup.height;
  }

  struct Popup {
    bool open = false;
    uint64_t id = 0;
    float x = 0.f;
    float y = 0.f;
    float width = 0.f;
    float height = 0.f;
    float scroll = 0.f;
    int current = 0;
    std::vector<std::string> items;
  };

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
  float content_indent = 0.f;
  std::vector<float> indent_stack;

  struct Guide {
    float x = 0.f;
    float y = 0.f;
    float end = -1.f;
    size_t depth = 0;
  };

  std::vector<Guide> guides;
  UiRect content_clip {};
  float panel_scroll_step = 28.f;
  bool hover_panel = false;
  bool panel_open = false;
  bool content_open = false;
  uint64_t panel_id = 0;
  uint64_t drag_id = 0;
  uint64_t minimize_id = 0;
  uint64_t close_id = 0;
  uint64_t resize_id = 0;
  glm::vec2 viewport { 800.f, 600.f };
  Popup popup {};
  bool popup_consumed = false;
  bool* visible = nullptr;

  glm::vec2 clamp_panel_size(glm::vec2 value) const {
    const float min_w = std::min(260.f, this->viewport.x);
    const float min_h = std::min(180.f, this->viewport.y);
    const float max_w = std::max(min_w, this->viewport.x);
    const float max_h = std::max(min_h, this->viewport.y);
    return glm::vec2(std::clamp(value.x, min_w, max_w), std::clamp(value.y, min_h, max_h));
  }

  glm::vec2 clamp_panel_position(glm::vec2 value, glm::vec2 panel_size) const {
    const float max_x = std::max(0.f, this->viewport.x - panel_size.x);
    const float max_y = std::max(0.f, this->viewport.y - panel_size.y);
    return glm::vec2(std::clamp(value.x, 0.f, max_x), std::clamp(value.y, 0.f, max_y));
  }

  glm::vec2 update_panel_drag_and_resize() {
    const glm::vec2 active_size = this->state->panel_size;
    glm::vec2 active_display_size(
      active_size.x,
      this->state->minimized ? kPanelHeader : active_size.y
    );
    if (this->state->active_id == this->drag_id) {
      if (this->input && this->mouse_down()) {
        this->state->panel_pos =
          this->clamp_panel_position(this->mouse - this->state->drag_offset, active_display_size);
        if (this->capture) {
          this->capture->want_mouse = true;
        }
      } else {
        this->state->active_id = 0;
      }
    } else if (this->state->active_id == this->resize_id) {
      if (this->input && this->mouse_down()) {
        this->state->panel_size = this->clamp_panel_size(
          this->mouse + this->state->resize_offset - this->state->panel_pos
        );
        this->state->panel_pos = this->clamp_panel_position(
          this->state->panel_pos,
          glm::vec2(
            this->state->panel_size.x,
            this->state->minimized ? kPanelHeader : this->state->panel_size.y
          )
        );
        if (this->capture) {
          this->capture->want_mouse = true;
        }
      } else {
        this->state->active_id = 0;
      }
    }
    return active_display_size;
  }

  void handle_title_buttons(bool& should_close) {
    const auto pre_close_rect = physical_rect(
      this->state->panel_pos.x + this->state->panel_size.x - 32.f,
      this->state->panel_pos.y + 5.f,
      24.f,
      24.f,
      this->scale
    );
    const auto pre_minimize_rect = physical_rect(
      this->state->panel_pos.x + this->state->panel_size.x - 60.f,
      this->state->panel_pos.y + 5.f,
      24.f,
      24.f,
      this->scale
    );
    const bool pre_close_hovered = UiHitTestQueue::rounded_rect_contains(
      pre_close_rect,
      glm::vec4(7.f * this->scale),
      this->mouse_physical
    );
    const bool pre_minimize_hovered = UiHitTestQueue::rounded_rect_contains(
      pre_minimize_rect,
      glm::vec4(7.f * this->scale),
      this->mouse_physical
    );
    if (this->clicked(pre_minimize_hovered)) {
      this->state->minimized = !this->state->minimized;
      this->state->active_id = 0;
    } else if (this->clicked(pre_close_hovered)) {
      if (this->visible) {
        *this->visible = false;
      }
      should_close = true;
    }
  }

  void draw_panel_chrome(std::string_view title, const UiRect& panel_rect) {
    const glm::vec2 panel_pos = this->state->panel_pos;
    const glm::vec2 panel_size = this->state->panel_size;
    this->builder = std::make_unique<UiBuilder>(ui_layer::kDebug);
    this->builder->add_backdrop_blur(
      panel_rect,
      glm::vec4(12.f * this->scale),
      12.f * this->scale,
      0x55101820u,
      1.f,
      0xffffff24u
    );
    this->builder->add_shadow(
      panel_rect,
      glm::vec4(12.f * this->scale),
      glm::vec2(0.f, 6.f * this->scale),
      16.f * this->scale,
      0x00000099u
    );
    this->builder->add_rounded_rect(
      panel_rect,
      glm::vec4(12.f * this->scale),
      0x0f141cc8u,
      1.f * this->scale,
      0xffffff24u
    );
    this->draw_text(
      truncate_to_width(this->font, title, panel_size.x - 92.f),
      panel_pos.x + 14.f,
      panel_pos.y + (kPanelHeader - this->font_height()) * 0.5f,
      0xffffffffu,
      0.f
    );
    if (!this->state->minimized) {
      this->draw_rect(
        panel_pos.x + kPanelPadding,
        panel_pos.y + kPanelHeader - 1.f,
        panel_size.x - kPanelPadding * 2.f,
        1.f,
        0.f,
        0xffffff12u
      );
    }

    this->hits->submit(
      UiHitRegion {
        .id = this->panel_id,
        .z_layer = ui_layer::kDebug,
        .bounds = panel_rect,
        .corner_radii = glm::vec4(12.f * this->scale),
        .clip = {},
        .opaque_to_pointer = true,
      }
    );
    const auto close_rect = physical_rect(
      panel_pos.x + panel_size.x - 32.f,
      panel_pos.y + 5.f,
      24.f,
      24.f,
      this->scale
    );
    const auto minimize_rect = physical_rect(
      panel_pos.x + panel_size.x - 60.f,
      panel_pos.y + 5.f,
      24.f,
      24.f,
      this->scale
    );
    const bool close_hovered = UiHitTestQueue::rounded_rect_contains(
      close_rect,
      glm::vec4(7.f * this->scale),
      this->mouse_physical
    );
    const bool minimize_hovered = UiHitTestQueue::rounded_rect_contains(
      minimize_rect,
      glm::vec4(7.f * this->scale),
      this->mouse_physical
    );
    this->builder->add_rounded_rect(
      close_rect,
      glm::vec4(7.f * this->scale),
      close_hovered ? 0xffffff33u : 0xffffff12u
    );
    this->builder->add_rounded_rect(
      minimize_rect,
      glm::vec4(7.f * this->scale),
      minimize_hovered ? 0xffffff33u : 0xffffff12u
    );
    this->draw_text(
      "x",
      panel_pos.x + panel_size.x - 25.f,
      panel_pos.y + 6.f,
      0xffffffffu,
      0.f
    );
    this->draw_text(
      this->state->minimized ? "+" : "-",
      panel_pos.x + panel_size.x - 53.f,
      panel_pos.y + 6.f,
      0xffffffffu,
      0.f
    );
    this->hits->submit(
      UiHitRegion {
        .id = this->close_id,
        .z_layer = ui_layer::kDebug,
        .bounds = close_rect,
        .corner_radii = glm::vec4(7.f * this->scale),
        .clip = {},
        .opaque_to_pointer = true,
      }
    );
    this->hits->submit(
      UiHitRegion {
        .id = this->minimize_id,
        .z_layer = ui_layer::kDebug,
        .bounds = minimize_rect,
        .corner_radii = glm::vec4(7.f * this->scale),
        .clip = {},
        .opaque_to_pointer = true,
      }
    );

    const bool title_hovered =
      this->hovered(panel_pos.x + 8.f, panel_pos.y + 4.f, panel_size.x - 72.f, 26.f, 8.f)
      && !close_hovered && !minimize_hovered;
    if (this->input && this->input->just_pressed(MouseButton::Left) && title_hovered) {
      this->state->active_id = this->drag_id;
      this->state->drag_offset = this->mouse - panel_pos;
      if (this->capture) {
        this->capture->want_mouse = true;
      }
    }
  }

  void draw_resize_handle(glm::vec2 panel_pos, glm::vec2 panel_size) {
    const float handle_x = panel_pos.x + panel_size.x - 15.f;
    const float handle_y = panel_pos.y + panel_size.y - 15.f;
    const bool resize_hovered = this->hovered(
      panel_pos.x + panel_size.x - 20.f,
      panel_pos.y + panel_size.y - 20.f,
      20.f,
      20.f
    );
    this->draw_rect(
      handle_x,
      handle_y,
      11.f,
      1.f,
      0.f,
      resize_hovered ? 0x8ec5ffbbu : 0xffffff33u
    );
    this->draw_rect(
      handle_x + 4.f,
      handle_y + 4.f,
      7.f,
      1.f,
      0.f,
      resize_hovered ? 0x8ec5ffbbu : 0xffffff33u
    );
    this->draw_rect(
      handle_x + 8.f,
      handle_y + 8.f,
      3.f,
      1.f,
      0.f,
      resize_hovered ? 0x8ec5ffbbu : 0xffffff33u
    );
    this->hits->submit(
      UiHitRegion {
        .id = this->resize_id,
        .z_layer = ui_layer::kDebug,
        .bounds = physical_rect(
          panel_pos.x + panel_size.x - 20.f,
          panel_pos.y + panel_size.y - 20.f,
          20.f,
          20.f,
          this->scale
        ),
        .corner_radii = {},
        .clip = {},
        .opaque_to_pointer = true,
      }
    );
    if (
      this->input && this->input->just_pressed(MouseButton::Left)
      && this->hovered(
        panel_pos.x + panel_size.x - 20.f,
        panel_pos.y + panel_size.y - 20.f,
        20.f,
        20.f
      )
    ) {
      this->state->active_id = this->resize_id;
      this->state->resize_offset = panel_pos + panel_size - this->mouse;
      if (this->capture) {
        this->capture->want_mouse = true;
      }
    }
  }

  void draw_guides_and_scrollbar(
    float content_height,
    float viewport,
    float max_scroll
  ) {
    this->state->scroll_y = std::clamp(this->state->scroll_y, 0.f, max_scroll);
    const float bottom = this->content_end();
    for (auto& guide : this->guides) {
      if (guide.end < 0.f) {
        guide.end = bottom;
      }
      const float guide_end = std::max(guide.y, guide.end);
      if (guide_end > guide.y) {
        this->draw_rect(guide.x, guide.y, 2.f, guide_end - guide.y, 0.f, 0xffffff1cu);
      }
    }
    this->builder->pop_clip();
    if (content_height > viewport && viewport > 0.f) {
      const int32_t track_width = std::max(2, int32_t(4.f * this->scale));
      const int32_t track_x = int32_t((this->content_x + this->content_width - 4.f) * this->scale);
      const int32_t track_y = int32_t(this->content_y * this->scale);
      const int32_t track_height = std::max(1, int32_t(viewport * this->scale));
      const float thumb_height = std::min(
        float(track_height),
        std::max(20.f * this->scale, float(track_height) * viewport / content_height)
      );
      const int32_t thumb_y = track_y
        + int32_t((float(track_height) - thumb_height)
                  * (this->state->scroll_y / std::max(0.0001f, max_scroll)));
      this->builder->add_rounded_rect(
        UiRect { track_x, track_y, uint32_t(track_width), uint32_t(track_height) },
        glm::vec4(float(track_width) * 0.5f),
        0xffffff18u
      );
      this->builder->add_rounded_rect(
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
  }

  void draw_combo_popup() {
    const int32_t popup_z = ui_layer::kDebug + 20;
    UiBuilder popup_builder(popup_z);
    const auto popup_rect = physical_rect(
      this->popup.x,
      this->popup.y,
      this->popup.width,
      this->popup.height,
      this->scale
    );
    popup_builder.add_shadow(
      popup_rect,
      glm::vec4(8.f * this->scale),
      glm::vec2(0.f, 4.f * this->scale),
      10.f * this->scale,
      0x00000099u
    );
    popup_builder.add_rounded_rect(
      popup_rect,
      glm::vec4(8.f * this->scale),
      0x161c26f2u,
      1.f * this->scale,
      0xffffff2cu
    );
    const auto popup_clip = physical_rect(
      this->popup.x + 4.f,
      this->popup.y + 4.f,
      this->popup.width - 8.f,
      this->popup.height - 8.f,
      this->scale
    );
    this->hits->submit(
      UiHitRegion {
        .id = this->popup.id,
        .z_layer = popup_z,
        .bounds = popup_rect,
        .corner_radii = glm::vec4(8.f * this->scale),
        .clip = {},
        .opaque_to_pointer = true,
      }
    );
    popup_builder.push_clip(popup_clip);
    for (size_t i = 0; i < this->popup.items.size(); ++i) {
      const float item_y =
        this->popup.y + 4.f + float(i) * 24.f - this->popup.scroll;
      if (item_y + 24.f < this->popup.y || item_y > this->popup.y + this->popup.height) {
        continue;
      }
      const bool item_hover =
        this->hovered(this->popup.x + 4.f, item_y, this->popup.width - 8.f, 24.f, 4.f);
      this->capture_hover(item_hover);
      popup_builder.add_rounded_rect(
        physical_rect(
          this->popup.x + 4.f,
          item_y,
          this->popup.width - 8.f,
          24.f,
          this->scale
        ),
        glm::vec4(4.f * this->scale),
        item_hover ? 0x4c8bf5ffu : 0x161c26ffu
      );
      const auto label = truncate_to_width(
        this->font,
        this->popup.items[i],
        this->popup.width - 24.f
      );
      if (this->font && this->font->valid()) {
        popup_builder.add_text_scaled(
          *this->font,
          glm::vec2(
            (this->popup.x + 12.f) * this->scale,
            (item_y + 2.f) * this->scale
          ),
          label,
          0xffffffffu,
          (this->popup.width - 24.f) * this->scale,
          this->scale
        );
      }
      this->hits->submit(
        UiHitRegion {
          .id = this->popup.id ^ (0x9e3779b97f4a7c15ull * (i + 1)),
          .z_layer = popup_z,
          .bounds = physical_rect(
            this->popup.x + 4.f,
            item_y,
            this->popup.width - 8.f,
            24.f,
            this->scale
          ),
          .corner_radii = glm::vec4(4.f * this->scale),
          .clip = {},
          .opaque_to_pointer = true,
        }
      );
    }
    popup_builder.pop_clip();
    popup_builder.submit(*this->queue);
    this->capture_hover(this->popup_contains_pointer());
    this->popup = {};
  }

  void ensure_text_codepoints(std::string_view text) {
    if (text.empty() || !this->font) {
      return;
    }
    if (auto* render = this->world.try_resource<RenderDevice>(); render) {
      auto* font = const_cast<FontAtlas*>(this->font);
      (void)font->ensure_codepoints(render->resources(), decode_utf8(text));
    }
  }

  void insert_text_codepoints(
    std::string& value,
    size_t& cursor,
    std::span<const uint32_t> codepoints
  ) {
    for (const uint32_t codepoint : codepoints) {
      if (codepoint < 0x20u || codepoint == 0x7Fu) {
        continue;
      }
      const auto encoded = encode_utf8(codepoint);
      if (value.size() + encoded.size() > 256u) {
        continue;
      }
      value.insert(cursor, encoded);
      cursor += encoded.size();
      if (this->font) {
        if (auto* render = this->world.try_resource<RenderDevice>(); render) {
          const std::array<uint32_t, 1> missing { codepoint };
          (void)const_cast<FontAtlas*>(this->font)->ensure_codepoints(
            render->resources(),
            missing
          );
        }
      }
    }
  }

  bool handle_text_input_keys(
    uint64_t text_input_id,
    std::string& value,
    bool& submitted
  ) {
    if (this->capture) {
      this->capture->want_keyboard = true;
    }
    auto& cursor = this->state->text_input_cursor;
    cursor = std::min(cursor, value.size());
    const bool command = this->input->pressed(Key::LeftControl)
      || this->input->pressed(Key::RightControl) || this->input->pressed(Key::LeftSuper)
      || this->input->pressed(Key::RightSuper);
    auto& clipboard = this->world.ensure_resource<Clipboard>();
    if (command && this->input->just_pressed(Key::C)) {
      clipboard.write(value);
    }
    if (command && this->input->just_pressed(Key::V)) {
      const auto pasted = decode_utf8(clipboard.read());
      this->insert_text_codepoints(value, cursor, pasted);
      return true;
    }
    if (this->input->just_pressed(Key::Escape)) {
      if (this->state->active_text_input_id == text_input_id) {
        this->state->active_text_input_id = 0;
      }
    } else {
      if (this->input->just_pressed(Key::Home)) {
        cursor = 0;
      }
      if (this->input->just_pressed(Key::End)) {
        cursor = value.size();
      }
      if (this->input->just_pressed(Key::Left) && cursor > 0) {
        cursor = utf8_prev_boundary(value, cursor);
      }
      if (this->input->just_pressed(Key::Right) && cursor < value.size()) {
        cursor = utf8_next_boundary(value, cursor);
      }
      if (this->input->just_pressed(Key::Backspace) && cursor > 0) {
        const size_t previous = utf8_prev_boundary(value, cursor);
        value.erase(previous, cursor - previous);
        cursor = previous;
      }
      if (this->input->just_pressed(Key::Delete) && cursor < value.size()) {
        const size_t next = utf8_next_boundary(value, cursor);
        value.erase(cursor, next - cursor);
      }
      if (this->input->just_pressed(Key::Enter)) {
        submitted = true;
      }
      if (!command) {
        this->insert_text_codepoints(value, cursor, this->input->text_inputs());
      }
    }
    return false;
  }

  void draw_text_cursor(
    const std::string& value,
    size_t cursor,
    float text_x,
    float text_y,
    float text_width
  ) {
    if (!this->font || !this->font->valid()) {
      return;
    }
    const auto prefix =
      this->font->measure_text(value.substr(0, std::min(cursor, value.size())));
    const float cursor_x = std::min(text_x + prefix.x, text_x + text_width);
    double seconds = 0.0;
    if (const auto* time = this->world.try_resource<Time>(); time) {
      seconds = time->elapsed_seconds;
    }
    if (std::fmod(seconds, 1.0) < 0.55) {
      this->draw_rect(cursor_x, text_y, 1.f, 16.f, 0.f, 0xffffffddu);
    }
  }

  bool handle_combo_popup_interaction(
    uint64_t combo_id,
    bool is_open,
    bool hover,
    std::span<const std::string_view> items,
    float popup_x,
    float popup_y,
    float popup_width,
    float popup_height
  ) {
    bool inside_popup = false;
    const float total_height = float(items.size()) * 24.f + 8.f;
    if (is_open && !items.empty()) {
      inside_popup = this->mouse.x >= popup_x && this->mouse.x <= popup_x + popup_width
        && this->mouse.y >= popup_y && this->mouse.y <= popup_y + popup_height;
      const float max_popup_scroll = std::max(0.f, total_height - popup_height);
      if (
        inside_popup && this->input && this->input->scroll_delta().y != 0.f
        && max_popup_scroll > 0.f
      ) {
        this->state->popup_scroll = std::clamp(
          this->state->popup_scroll - this->input->scroll_delta().y * 28.f,
          0.f,
          max_popup_scroll
        );
        this->capture_hover(true);
        this->popup_consumed = true;
      }
      if (inside_popup) {
        this->popup_consumed = true;
        const float item_y = this->mouse.y - popup_y - 4.f + this->state->popup_scroll;
        const int item_index = int(std::floor(item_y / 24.f));
        if (
          this->input && this->input->just_released(MouseButton::Left) && item_index >= 0
          && size_t(item_index) < items.size()
        ) {
          const float local_y = item_y - float(item_index) * 24.f;
          if (local_y >= 0.f && local_y <= 24.f) {
            this->state->pending_combo_id = combo_id;
            this->state->pending_combo_value = item_index;
            this->state->open_combo_id = 0;
            this->state->popup_scroll = 0.f;
            inside_popup = false;
          }
        }
      }
      if (
        this->input && this->input->just_pressed(MouseButton::Left) && !inside_popup && !hover
      ) {
        this->state->open_combo_id = 0;
      }
    }
    if (this->clicked(hover)) {
      if (this->state->open_combo_id == combo_id) {
        this->state->open_combo_id = 0;
      } else {
        this->state->open_combo_id = combo_id;
        this->state->popup_scroll = 0.f;
      }
    }
    return inside_popup;
  }
};

UiPanelContext::UiPanelContext(World& world, UiWidgetState& state) :
  impl_(std::make_unique<Impl>(world, &state)) {}

UiPanelContext::UiPanelContext(World& world) : impl_(std::make_unique<Impl>(world, nullptr)) {}

UiPanelContext::~UiPanelContext() = default;

UiWidgetState& UiPanelContext::state() {
  return *this->impl_->state;
}

bool UiPanelContext::is_minimized() const {
  return this->impl_->state->minimized;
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
  this->impl_->indent_stack.push_back(this->impl_->content_indent);
}

void UiPanelContext::pop_id() {
  this->close_guide();
  if (!this->impl_->id_stack.empty()) {
    this->impl_->id_stack.pop_back();
  }
  if (!this->impl_->indent_stack.empty()) {
    this->impl_->content_indent = this->impl_->indent_stack.back();
    this->impl_->indent_stack.pop_back();
  }
}

void UiPanelContext::close_guide() {
  auto& impl = *this->impl_;
  const float bottom = impl.content_end();
  for (auto it = impl.guides.rbegin(); it != impl.guides.rend(); ++it) {
    if (it->end < 0.f && it->depth >= impl.id_stack.size()) {
      it->end = bottom;
    }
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
  if (impl.state->panel_size.x < 0.f) {
    impl.state->panel_size = size;
  }
  impl.state->panel_size = impl.clamp_panel_size(impl.state->panel_size);
  impl.panel_id = this->id(title);
  impl.drag_id = impl.panel_id ^ 0x6a09e667f3bcc909ull;
  impl.minimize_id = impl.panel_id ^ 0x510e527fade682d1ull;
  impl.close_id = impl.panel_id ^ 0xbb67ae8584caa73bull;
  impl.resize_id = impl.panel_id ^ 0x9b05688c2b3e6c1full;

  const bool was_minimized = impl.state->minimized;
  glm::vec2 active_display_size = impl.update_panel_drag_and_resize();
  bool should_close = false;
  impl.handle_title_buttons(should_close);
  if (should_close) {
    return;
  }
  if (impl.state->minimized != was_minimized) {
    active_display_size.y = impl.state->minimized ? kPanelHeader : impl.state->panel_size.y;
  }
  impl.state->panel_pos = impl.clamp_panel_position(impl.state->panel_pos, active_display_size);

  const glm::vec2 panel_pos = impl.state->panel_pos;
  const glm::vec2 panel_size = impl.state->panel_size;
  const float display_height = impl.state->minimized ? kPanelHeader : panel_size.y;
  const UiRect panel_rect =
    physical_rect(panel_pos.x, panel_pos.y, panel_size.x, display_height, impl.scale);
  impl.hover_panel = UiHitTestQueue::rounded_rect_contains(
    panel_rect,
    glm::vec4(12.f * impl.scale),
    impl.mouse_physical
  );
  impl.capture_hover(impl.hover_panel);
  if (
    !impl.state->minimized && impl.hover_panel && impl.input && impl.input->scroll_delta().y != 0.f
  ) {
    impl.state->scroll_y =
      std::max(0.f, impl.state->scroll_y - impl.input->scroll_delta().y * impl.panel_scroll_step);
    if (impl.capture) {
      impl.capture->want_mouse = true;
    }
  }

  impl.draw_panel_chrome(title, panel_rect);
  if (!impl.state->minimized) {
    impl.draw_resize_handle(panel_pos, panel_size);
  }

  impl.content_x = panel_pos.x + kPanelPadding;
  impl.content_y = panel_pos.y + kPanelHeader;
  impl.content_width = std::max(0.f, panel_size.x - kPanelPadding * 2.f);
  impl.content_bottom = panel_pos.y + display_height - 8.f;
  impl.content_used = 0.f;
  impl.content_indent = 0.f;
  impl.indent_stack.clear();
  impl.panel_open = true;
  impl.content_open = !impl.state->minimized;
  if (impl.content_open) {
    impl.content_clip = physical_rect(
      impl.content_x,
      impl.content_y,
      impl.content_width,
      std::max(0.f, impl.content_bottom - impl.content_y),
      impl.scale
    );
    impl.builder->push_clip(impl.content_clip);
  }
}

void UiPanelContext::end_panel() {
  auto& impl = *this->impl_;
  if (!impl.panel_open) {
    return;
  }
  if (impl.content_open) {
    const float content_height =
      std::max(0.f, impl.content_used - (impl.content_used > 0.f ? kRowGap : 0.f));
    const float viewport = std::max(0.f, impl.content_bottom - impl.content_y);
    const float max_scroll = std::max(0.f, content_height - viewport);
    impl.draw_guides_and_scrollbar(content_height, viewport, max_scroll);
  }
  impl.builder->submit(*impl.queue);
  if (impl.popup.open) {
    impl.draw_combo_popup();
  }
  impl.capture_hover(impl.hover_panel || impl.state->active_id != 0);
  impl.panel_open = false;
  impl.content_open = false;
  impl.builder.reset();
}

bool UiPanelContext::collapsing_header(
  uint64_t header_id,
  std::string_view label,
  bool default_open
) {
  auto& impl = *this->impl_;
  if (!impl.panel_open || !impl.content_open) {
    return false;
  }
  if (impl.popup_contains_pointer()) {
    impl.capture_hover(true);
    return false;
  }
  auto found = impl.state->collapsed.find(header_id);
  if (found == impl.state->collapsed.end()) {
    found = impl.state->collapsed.emplace(header_id, !default_open).first;
  }
  const bool open = !found->second;
  const bool nested = impl.content_indent > 0.f;
  const float row_height = nested ? 23.f : kRowHeight;
  const float y = impl.row_top();
  const float left = impl.content_left();
  const float width = impl.content_available_width();
  const bool hover = impl.hovered(left, y, width, row_height, 6.f);
  impl.capture_hover(hover || impl.state->active_id == header_id);
  impl.draw_rect(
    left,
    y,
    width,
    row_height,
    6.f,
    hover ? (nested ? 0xffffff14u : 0xffffff24u) : (nested ? 0xffffff0eu : 0xffffff1au)
  );
  impl.draw_text(open ? "v" : ">", left + 8.f, y + 4.f, 0x99ccffffu, 0.f);
  impl.draw_text(
    truncate_to_width(impl.font, label, std::max(0.f, width - 34.f)),
    left + 26.f,
    y + 4.f,
    0xffffffffu,
    0.f
  );
  impl.hit(header_id, left, y, width, row_height, 6.f);
  bool toggled = false;
  if (impl.clicked(hover)) {
    found->second = !found->second;
    toggled = true;
  }
  impl.advance(row_height);
  const bool now_open = toggled ? !found->second : open;
  if (now_open) {
    impl.content_indent += 12.f;
    impl.guides.push_back(
      Impl::Guide {
        impl.content_x + impl.content_indent - 7.f,
        y + row_height,
        -1.f,
        impl.id_stack.size(),
      }
    );
  }
  return now_open;
}

void UiPanelContext::text(std::string_view str) {
  auto& impl = *this->impl_;
  if (!impl.panel_open || !impl.content_open) {
    return;
  }
  const auto measured = impl.font && impl.font->valid()
    ? impl.font->measure_text(str, impl.content_available_width())
    : glm::vec2 {};
  const float height = std::max(impl.font_height(), measured.y);
  impl.draw_text(str, impl.content_left(), impl.row_top(), 0xffffffffu);
  impl.advance(height + 4.f);
}

void UiPanelContext::text_muted(std::string_view str) {
  auto& impl = *this->impl_;
  if (!impl.panel_open || !impl.content_open) {
    return;
  }
  const auto measured = impl.font && impl.font->valid()
    ? impl.font->measure_text(str, impl.content_available_width())
    : glm::vec2 {};
  const float height = std::max(impl.font_height(), measured.y);
  impl.draw_text(str, impl.content_left(), impl.row_top(), 0x9aa7b8ffu);
  impl.advance(height + 4.f);
}

void UiPanelContext::separator() {
  auto& impl = *this->impl_;
  if (!impl.panel_open || !impl.content_open) {
    return;
  }
  impl.draw_rect(
    impl.content_left(),
    impl.row_top() + 3.f,
    impl.content_available_width(),
    1.f,
    0.f,
    0xffffff22u
  );
  impl.advance(8.f);
}

bool UiPanelContext::checkbox(uint64_t checkbox_id, std::string_view label, bool& value) {
  auto& impl = *this->impl_;
  if (!impl.panel_open || !impl.content_open) {
    return false;
  }
  if (impl.popup_contains_pointer()) {
    impl.capture_hover(true);
    return false;
  }
  const float y = impl.row_top();
  const bool hover = impl.hovered_row(24.f);
  impl.capture_hover(hover);
  impl.draw_rect(
    impl.content_left(),
    y + 3.f,
    18.f,
    18.f,
    4.f,
    value ? 0x4c8bf5ffu : 0x24303fccu,
    1.f,
    0xffffff44u
  );
  if (value) {
    impl.draw_rect(impl.content_left() + 5.f, y + 8.f, 8.f, 8.f, 2.f, 0xffffffffu);
  }
  impl.draw_text(
    truncate_to_width(impl.font, label, std::max(0.f, impl.content_available_width() - 32.f)),
    impl.content_left() + 26.f,
    y + 2.f,
    0xffffffffu,
    0.f
  );
  impl.hit(checkbox_id, impl.content_left(), y, impl.content_available_width(), 24.f, 4.f);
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
  if (!impl.panel_open || !impl.content_open) {
    return false;
  }
  if (impl.popup_contains_pointer()) {
    impl.capture_hover(true);
    return false;
  }
  const float y = impl.row_top();
  const bool hover = impl.hovered_row(kRowHeight);
  impl.capture_hover(hover);
  impl.draw_rect(
    impl.content_left(),
    y,
    impl.content_available_width(),
    kRowHeight,
    6.f,
    hover ? 0x4c8bf5ffu : 0x2a3b50eeu,
    1.f,
    0xffffff44u
  );
  impl.draw_text(
    truncate_to_width(impl.font, label, std::max(0.f, impl.content_available_width() - 20.f)),
    impl.content_left() + 10.f,
    y + 4.f,
    0xffffffffu,
    0.f
  );
  impl.hit(button_id, impl.content_left(), y, impl.content_available_width(), kRowHeight, 6.f);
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
  if (!impl.panel_open || !impl.content_open) {
    return false;
  }
  if (impl.popup_contains_pointer()) {
    impl.capture_hover(true);
    return false;
  }
  const float y = impl.row_top();
  const float track_y = y + 21.f;
  const bool hover =
    impl.hovered(impl.content_left(), track_y, impl.content_available_width(), 9.f, 4.f)
    || impl.hovered_row(36.f);
  impl.capture_hover(hover || impl.state->active_id == slider_id);
  bool changed = false;
  if (hover && impl.input && impl.input->just_pressed(MouseButton::Left)) {
    impl.state->active_id = slider_id;
  }
  if (impl.state->active_id == slider_id && impl.input && impl.input->pressed(MouseButton::Left)) {
    if (impl.capture) {
      impl.capture->want_mouse = true;
    }
    const float denominator = std::max(1.f, impl.content_available_width());
    const float fraction = std::clamp((impl.mouse.x - impl.content_left()) / denominator, 0.f, 1.f);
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
  impl.draw_text(label, impl.content_left(), y, 0xdce7f5ffu);
  impl
    .draw_text(number, impl.content_left() + impl.content_available_width() - 70.f, y, 0xffffffffu);
  impl
    .draw_rect(impl.content_left(), track_y, impl.content_available_width(), 8.f, 4.f, 0xffffff20u);
  impl.draw_rect(
    impl.content_left(),
    track_y,
    impl.content_available_width() * fraction,
    8.f,
    4.f,
    0x4c8bf5ffu
  );
  impl.hit(slider_id, impl.content_left(), track_y, impl.content_available_width(), 12.f, 4.f);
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

bool UiPanelContext::text_input(
  uint64_t text_input_id,
  std::string_view label,
  std::string& value,
  std::string_view placeholder
) {
  auto& impl = *this->impl_;
  if (!impl.panel_open || !impl.content_open) {
    return false;
  }
  if (impl.popup_contains_pointer()) {
    impl.capture_hover(true);
    return false;
  }
  impl.ensure_text_codepoints(value);
  impl.ensure_text_codepoints(placeholder);
  const float y = impl.row_top();
  const float left = impl.content_left();
  const float available = impl.content_available_width();
  const float label_width = impl.font && impl.font->valid()
    ? std::min(available * 0.42f, impl.font->measure_text(label).x + 8.f)
    : 0.f;
  const float field_x = left + label_width;
  const float field_width = std::max(0.f, available - label_width);
  const bool hover = impl.hovered(field_x, y, field_width, 26.f, 6.f);
  impl.capture_hover(hover);
  impl.draw_text(truncate_to_width(impl.font, label, label_width), left, y + 4.f, 0x9aa7b8ffu);
  const bool active = impl.state->active_text_input_id == text_input_id;
  impl.draw_rect(
    field_x,
    y,
    field_width,
    26.f,
    6.f,
    0x111822e6u,
    active ? 2.f : 1.f,
    active ? 0x4c8bf5ddu : 0xffffff30u
  );
  const auto display = value.empty() ? placeholder : std::string_view(value);
  const float text_x = field_x + 8.f;
  const float text_width = std::max(0.f, field_width - 16.f);
  impl.draw_text(
    truncate_to_width(impl.font, display, text_width),
    text_x,
    y + 5.f,
    value.empty() ? 0x6e7a8au : 0xffffffffu,
    text_width
  );
  impl.hit(text_input_id, field_x, y, field_width, 26.f, 6.f);
  if (impl.input && impl.input->just_pressed(MouseButton::Left) && !hover && active) {
    impl.state->active_text_input_id = 0;
  }
  if (impl.clicked(hover)) {
    impl.state->active_text_input_id = text_input_id;
    impl.state->text_input_cursor = value.size();
    if (impl.capture) {
      impl.capture->want_keyboard = true;
    }
  }
  bool submitted = false;
  if (active && impl.input) {
    if (impl.handle_text_input_keys(text_input_id, value, submitted)) {
      return submitted;
    }
    if (impl.state->active_text_input_id == text_input_id && impl.font && impl.font->valid()) {
      impl.draw_text_cursor(
        value,
        impl.state->text_input_cursor,
        text_x,
        y + 5.f,
        text_width
      );
    }
  }
  impl.advance(28.f);
  return submitted;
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
  if (!impl.panel_open || !impl.content_open) {
    return false;
  }
  if (impl.popup_contains_pointer()) {
    impl.capture_hover(true);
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
  impl.draw_text(label, impl.content_left(), y, 0xdce7f5ffu);
  impl
    .draw_text(number, impl.content_left() + impl.content_available_width() - 70.f, y, 0xffffffffu);
  const float fraction =
    max_v > min_v ? std::clamp((value - min_v) / (max_v - min_v), 0.f, 1.f) : 0.f;
  impl.draw_rect(
    impl.content_left(),
    y + 21.f,
    impl.content_available_width(),
    8.f,
    4.f,
    0xffffff20u
  );
  impl.draw_rect(
    impl.content_left(),
    y + 21.f,
    impl.content_available_width() * fraction,
    8.f,
    4.f,
    0x4c8bf5ffu
  );
  impl.hit(drag_id, impl.content_left(), y, impl.content_available_width(), 32.f, 4.f);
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
  if (!impl.panel_open || !impl.content_open) {
    return false;
  }
  const bool is_open = impl.state->open_combo_id == combo_id;
  if (impl.popup_contains_pointer() && !is_open) {
    impl.capture_hover(true);
    return false;
  }
  bool changed = false;
  if (impl.state->pending_combo_id == combo_id) {
    current = impl.state->pending_combo_value;
    impl.state->pending_combo_id = 0;
    changed = true;
  }
  const float x = impl.content_left();
  const float width = impl.content_available_width();
  const float y = impl.row_top();
  const bool hover = impl.hovered_row(kRowHeight);
  impl.capture_hover(hover || is_open);
  impl.draw_rect(
    x,
    y,
    width,
    kRowHeight,
    6.f,
    hover || is_open ? 0x30475feeu : 0x1e2b3beeu,
    1.f,
    0xffffff33u
  );
  const std::string_view current_text =
    current >= 0 && size_t(current) < items.size() ? items[size_t(current)] : "None";
  const auto selected_text = truncate_to_width(impl.font, current_text, width - 120.f);
  impl.draw_text(
    truncate_to_width(impl.font, label, width * 0.45f),
    x + 10.f,
    y + 4.f,
    0xdce7f5ffu,
    0.f
  );
  impl.draw_text(selected_text, x + width - 106.f, y + 4.f, 0xffffffffu, 0.f);
  impl.draw_text("v", x + width - 18.f, y + 4.f, 0x99ccffffu, 0.f);
  impl.hit(combo_id, x, y, width, kRowHeight, 6.f);

  float popup_x = x;
  float popup_y = y + kRowHeight + 2.f;
  float popup_width = width;
  const float total_height = float(items.size()) * 24.f + 8.f;
  float popup_height = std::min(240.f, total_height);
  const bool inside_popup = impl.handle_combo_popup_interaction(
    combo_id,
    is_open,
    hover,
    items,
    popup_x,
    popup_y,
    popup_width,
    popup_height
  );
  if (impl.state->open_combo_id == combo_id && !items.empty() && !changed) {
    impl.popup.open = true;
    impl.popup.id = combo_id;
    impl.popup.x = popup_x;
    impl.popup.y = popup_y;
    impl.popup.width = popup_width;
    impl.popup.height = popup_height;
    impl.popup.scroll = impl.state->popup_scroll;
    impl.popup.current = current;
    impl.popup.items.clear();
    impl.popup.items.reserve(items.size());
    for (const auto item : items) {
      impl.popup.items.emplace_back(item);
    }
    if (inside_popup) {
      impl.capture_hover(true);
    }
  }
  impl.advance(kRowHeight);
  return changed;
}

void UiPanelContext::progress_bar(float fraction, std::string_view label) {
  auto& impl = *this->impl_;
  if (!impl.panel_open || !impl.content_open) {
    return;
  }
  const float y = impl.row_top();
  const float clamped = std::clamp(fraction, 0.f, 1.f);
  const float label_height = label.empty() ? 0.f : impl.font_height();
  if (!label.empty()) {
    impl.draw_text(
      truncate_to_width(impl.font, label, impl.content_available_width()),
      impl.content_left(),
      y,
      0xffffffffu,
      0.f
    );
  }
  const float bar_y = y + label_height + (label.empty() ? 0.f : 3.f);
  impl
    .draw_rect(impl.content_left(), bar_y, impl.content_available_width(), 7.f, 3.5f, 0xffffff20u);
  impl.draw_rect(
    impl.content_left(),
    bar_y,
    impl.content_available_width() * clamped,
    7.f,
    3.5f,
    0x4c8bf5ffu
  );
  impl.advance(label_height + 12.f);
}

void UiPanelContext::graph_image(ImageId image, uint32_t width, uint32_t height) {
  auto& impl = *this->impl_;
  if (!impl.panel_open || !impl.builder || width == 0 || height == 0) {
    return;
  }
  const float y = impl.row_top();
  const float draw_width = std::min(float(width), impl.content_available_width());
  const float draw_height = float(height) * draw_width / float(width);
  if (draw_width <= 0.f || draw_height <= 0.f) {
    return;
  }
  impl.builder->add_graph_image(
    physical_rect(impl.content_left(), y, draw_width, draw_height, impl.scale),
    image,
    glm::vec4(6.f * impl.scale)
  );
  impl.advance(draw_height + 4.f);
}

} // namespace hierro

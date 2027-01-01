#pragma once

#include "hierro/core/handle.hpp"
#include "hierro/render/texture.hpp"
#include "hierro/render/texture_asset.hpp"
#include "hierro/ui/font.hpp"
#include "hierro/ui/ui_draw_list.hpp"
#include "hierro/ui/ui_layout.hpp"
#include <cstddef>
#include <entt/entity/entity.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <glm/glm.hpp>

namespace hierro {

enum class UiAnchor : uint8_t {
  TopLeft = 0,
  TopRight,
  BottomLeft,
  BottomRight,
  Center,
  Stretch,
};

struct UiNode {
  UiAnchor anchor = UiAnchor::TopLeft;
  glm::vec2 offset { 0.f }; // Root distance to the anchor edge in logical pixels.
  UiLayoutDir dir = UiLayoutDir::Column;
  UiAlign align = UiAlign::Start;
  UiEdges padding {};
  float gap = 0.f;
  UiSize width = UiSize::fit();
  UiSize height = UiSize::fit();
  int32_t z_layer = ui_layer::kOverlay;
  bool clip_children = false;
  bool visible = true;

  static UiNode anchored(UiAnchor anchor, glm::vec2 offset = { 0.f, 0.f }) {
    UiNode node;
    node.anchor = anchor;
    node.offset = offset;
    return node;
  }

  UiNode& size(float width_px, float height_px) {
    this->width = UiSize::fixed(width_px);
    this->height = UiSize::fixed(height_px);
    return *this;
  }

  UiNode& width_px(float value) {
    this->width = UiSize::fixed(value);
    return *this;
  }

  UiNode& height_px(float value) {
    this->height = UiSize::fixed(value);
    return *this;
  }

  UiNode& row(float item_gap = 0.f) {
    this->dir = UiLayoutDir::Row;
    this->gap = item_gap;
    return *this;
  }

  UiNode& column(float item_gap = 0.f) {
    this->dir = UiLayoutDir::Column;
    this->gap = item_gap;
    return *this;
  }

  UiNode& stack() {
    this->dir = UiLayoutDir::Stack;
    return *this;
  }

  UiNode& center() {
    this->align = UiAlign::Center;
    return *this;
  }

  UiNode& pad(UiEdges edges) {
    this->padding = edges;
    return *this;
  }

  UiNode& layer(int32_t z) {
    this->z_layer = z;
    return *this;
  }

  UiNode& clip(bool enabled = true) {
    this->clip_children = enabled;
    return *this;
  }
};

struct UiShadowStyle {
  glm::vec2 offset { 0.f, 4.f };
  float softness = 8.f;
  uint32_t color = 0x00000080u;
};

struct UiBlurStyle {
  float radius = 8.f;
  uint32_t tint = 0x55141820u;
};

struct UiStyle {
  uint32_t fill = 0u; // 0 = transparent, do not draw a fill.
  glm::vec4 corner_radii { 0.f };
  float border_width = 0.f;
  uint32_t border_color = 0u;
  std::optional<UiShadowStyle> shadow;
  std::optional<UiBlurStyle> backdrop_blur;

  static UiStyle glass_pill(float radius = 16.f) {
    UiStyle style;
    style.fill = 0x0f141cc8u;
    style.corner_radii = glm::vec4(radius);
    style.border_width = 1.f;
    style.border_color = 0xffffff24u;
    style.shadow = UiShadowStyle {};
    style.backdrop_blur = UiBlurStyle {};
    return style;
  }

  static UiStyle card(float radius = 12.f) {
    UiStyle style;
    style.fill = 0x0f141cccu;
    style.corner_radii = glm::vec4(radius);
    style.border_width = 1.f;
    style.border_color = 0xffffff24u;
    style.shadow = UiShadowStyle {};
    return style;
  }

  static UiStyle solid(uint32_t rgba, float radius = 0.f) {
    UiStyle style;
    style.fill = rgba;
    style.corner_radii = glm::vec4(radius);
    return style;
  }
};

struct UiText {
  std::string text;
  uint32_t color = 0xffffffffu;
  float scale = 1.f;
  FontAtlas* font = nullptr; // nullptr = UiDefaultFont; may rasterize missing glyphs.
  Handle<FontAtlas> font_handle {}; // Takes priority once the asset is loaded.
};

struct UiImage {
  Handle<TextureAsset> texture {};
  uint32_t tint = 0xffffffffu;
};

struct UiGraphImage {
  ImageId image = ImageId{};
  uint32_t tint = 0xffffffffu;
};

struct UiInteraction {
  bool hovered = false;
  bool pressed = false;
  bool just_clicked = false;
  bool block_pointer = true;
};

struct UiPointerEnter {
  glm::vec2 position { 0.f };
};

struct UiPointerLeave {
  glm::vec2 position { 0.f };
};

struct UiPointerDown {
  glm::vec2 position { 0.f };
};

struct UiPointerUp {
  glm::vec2 position { 0.f };
};

struct UiClick {
  glm::vec2 position { 0.f };
};

struct UiScroll {
  float offset_y = 0.f; // Logical vertical scroll offset, always >= 0.
  float content_height = 0.f; // Read-only write-back: total logical content height.
  float step = 28.f; // Logical pixels per wheel notch.
  bool show_scrollbar = true;
};

struct UiComputedRect {
  UiRect physical {};
};

struct UiFocusState {
  entt::entity focused = entt::null;
};

struct UiTextInput {
  std::string value;
  std::string placeholder;
  size_t cursor = 0; // UTF-8 byte offset, always on a scalar boundary.
  size_t max_length = 256; // Maximum byte length.
  bool focused = false;
  bool submitted = false; // True for the frame Enter was pressed.
};

struct UiDefaultFont {
  FontAtlas font;
};

class World;

// Updates layout, draws and interaction state for every UiNode hierarchy.
void update_ui_tree(World& world);

} // namespace hierro

#include "hierro/ui/ui_builder.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace hierro {
namespace {
  uint32_t pack_rgba(uint32_t rgba) {
    const uint32_t r = (rgba >> 24) & 0xffu;
    const uint32_t g = (rgba >> 16) & 0xffu;
    const uint32_t b = (rgba >> 8) & 0xffu;
    const uint32_t a = rgba & 0xffu;
    return r | (g << 8) | (b << 16) | (a << 24);
  }

  UiRect intersect_clip(UiRect a, UiRect b) {
    const int32_t right = std::min(a.x + int32_t(a.width), b.x + int32_t(b.width));
    const int32_t bottom = std::min(a.y + int32_t(a.height), b.y + int32_t(b.height));
    const int32_t left = std::max(a.x, b.x);
    const int32_t top = std::max(a.y, b.y);
    if (right <= left || bottom <= top) {
      return {};
    }
    return UiRect { left, top, uint32_t(right - left), uint32_t(bottom - top) };
  }
} // namespace

UiBuilder::UiBuilder(int32_t z_layer) : z_layer_(z_layer) {}

int32_t UiBuilder::z_layer() const {
  return this->z_layer_;
}

UiDrawList& UiBuilder::list() {
  return this->list_;
}

const UiDrawList& UiBuilder::list() const {
  return this->list_;
}

void UiBuilder::clear() {
  this->list_ = {};
  this->blur_regions_.clear();
  this->clips_.clear();
}

void UiBuilder::submit(UiDrawQueue& queue) {
  queue.submit(this->z_layer_, std::move(this->list_));
  for (const auto& region : this->blur_regions_) {
    queue.submit_blur(region);
  }
  this->list_ = {};
  this->blur_regions_.clear();
  this->clips_.clear();
}

void UiBuilder::push_clip(UiRect clip) {
  if (this->clips_.empty()) {
    this->clips_.push_back(clip);
  } else {
    this->clips_.push_back(intersect_clip(this->clips_.back(), clip));
  }
}

void UiBuilder::pop_clip() {
  if (!this->clips_.empty()) {
    this->clips_.pop_back();
  }
}

UiRect UiBuilder::current_clip() const {
  return this->clips_.empty() ? UiRect {} : this->clips_.back();
}

void UiBuilder::append_quad(
  float x,
  float y,
  float width,
  float height,
  glm::vec4 sdf_bounds,
  glm::vec2 uv_min,
  glm::vec2 uv_max,
  uint32_t color,
  SampledImage texture,
  uint32_t flags,
  glm::vec4 radii,
  glm::vec4 border_color,
  float border_width,
  float shadow_softness
) {
  UiDrawCmd command;
  command.index_offset = static_cast<uint32_t>(this->list_.indices.size());
  command.index_count = 6;
  command.vertex_offset = static_cast<int32_t>(this->list_.vertices.size());
  command.scissor = this->current_clip();
  command.texture = texture;
  command.flags = flags;
  command.rect_bounds = sdf_bounds;
  command.corner_radii = radii;
  command.border_color = border_color;
  command.border_width = border_width;
  command.shadow_softness = shadow_softness;

  const uint32_t base = static_cast<uint32_t>(this->list_.vertices.size());
  this->list_.vertices.push_back({ glm::vec2(x, y), uv_min, color });
  this->list_.vertices.push_back({ glm::vec2(x + width, y), glm::vec2(uv_max.x, uv_min.y), color });
  this->list_.vertices.push_back({ glm::vec2(x + width, y + height), uv_max, color });
  this->list_.vertices.push_back(
    { glm::vec2(x, y + height), glm::vec2(uv_min.x, uv_max.y), color }
  );
  this->list_.indices.insert(
    this->list_.indices.end(),
    { base + 0u, base + 1u, base + 2u, base + 0u, base + 2u, base + 3u }
  );
  this->list_.commands.push_back(std::move(command));
}

void UiBuilder::add_rect(UiRect rect, uint32_t rgba) {
  this->append_quad(
    float(rect.x),
    float(rect.y),
    float(rect.width),
    float(rect.height),
    glm::vec4(float(rect.x), float(rect.y), float(rect.width), float(rect.height)),
    glm::vec2(0.f),
    glm::vec2(1.f),
    pack_rgba(rgba),
    SampledImage {},
    0u,
    glm::vec4(0.f),
    glm::vec4(0.f),
    0.f,
    0.f
  );
}

void UiBuilder::add_rounded_rect(
  UiRect rect,
  glm::vec4 radii,
  uint32_t fill_rgba,
  float border_width,
  uint32_t border_rgba
) {
  this->append_quad(
    float(rect.x),
    float(rect.y),
    float(rect.width),
    float(rect.height),
    glm::vec4(float(rect.x), float(rect.y), float(rect.width), float(rect.height)),
    glm::vec2(0.f),
    glm::vec2(1.f),
    pack_rgba(fill_rgba),
    SampledImage {},
    static_cast<uint32_t>(UiDrawFlags::SdfRoundedRect),
    radii,
    glm::vec4(
      float((border_rgba >> 24) & 0xffu) / 255.f,
      float((border_rgba >> 16) & 0xffu) / 255.f,
      float((border_rgba >> 8) & 0xffu) / 255.f,
      float(border_rgba & 0xffu) / 255.f
    ),
    border_width,
    0.f
  );
}

void UiBuilder::add_shadow(
  UiRect rect,
  glm::vec4 radii,
  glm::vec2 offset,
  float softness,
  uint32_t rgba
) {
  const float margin = std::max(softness, 0.f) + 1.f;
  this->append_quad(
    float(rect.x) + offset.x - margin,
    float(rect.y) + offset.y - margin,
    float(rect.width) + margin * 2.f,
    float(rect.height) + margin * 2.f,
    glm::vec4(
      float(rect.x) + offset.x,
      float(rect.y) + offset.y,
      float(rect.width),
      float(rect.height)
    ),
    glm::vec2(0.f),
    glm::vec2(1.f),
    pack_rgba(rgba),
    SampledImage {},
    static_cast<uint32_t>(UiDrawFlags::SdfShadow),
    radii,
    glm::vec4(0.f),
    0.f,
    softness
  );
}

void UiBuilder::add_image(
  UiRect rect,
  SampledImage image,
  glm::vec4 radii,
  uint32_t tint_rgba,
  bool premultiplied
) {
  const bool rounded = radii.x > 0.f || radii.y > 0.f || radii.z > 0.f || radii.w > 0.f;
  uint32_t flags = rounded ? static_cast<uint32_t>(UiDrawFlags::SdfRoundedRect) : 0u;
  if (premultiplied) {
    flags |= static_cast<uint32_t>(UiDrawFlags::PremultipliedAlpha);
  }
  this->append_quad(
    float(rect.x),
    float(rect.y),
    float(rect.width),
    float(rect.height),
    glm::vec4(float(rect.x), float(rect.y), float(rect.width), float(rect.height)),
    glm::vec2(0.f),
    glm::vec2(1.f),
    pack_rgba(tint_rgba),
    image,
    flags,
    radii,
    glm::vec4(0.f),
    0.f,
    0.f
  );
}

void UiBuilder::add_backdrop_blur(
  UiRect bounds,
  glm::vec4 radii,
  float radius,
  uint32_t tint_rgba,
  float border_width,
  uint32_t border_rgba
) {
  this->blur_regions_.push_back(
    UiBlurRegion {
      .z_layer = this->z_layer_,
      .bounds = bounds,
      .corner_radii = radii,
      .radius = radius,
      .tint_rgba = tint_rgba,
      .border_width = border_width,
      .border_rgba = border_rgba,
    }
  );
}

void UiBuilder::add_graph_image(
  UiRect rect,
  ImageId graph_image,
  glm::vec4 radii,
  uint32_t tint_rgba,
  bool premultiplied
) {
  const bool rounded = radii.x > 0.f || radii.y > 0.f || radii.z > 0.f || radii.w > 0.f;
  uint32_t flags = rounded ? static_cast<uint32_t>(UiDrawFlags::SdfRoundedRect) : 0u;
  if (premultiplied) {
    flags |= static_cast<uint32_t>(UiDrawFlags::PremultipliedAlpha);
  }
  this->append_quad(
    float(rect.x),
    float(rect.y),
    float(rect.width),
    float(rect.height),
    glm::vec4(float(rect.x), float(rect.y), float(rect.width), float(rect.height)),
    glm::vec2(0.f),
    glm::vec2(1.f),
    pack_rgba(tint_rgba),
    SampledImage {},
    flags,
    radii,
    glm::vec4(0.f),
    0.f,
    0.f
  );
  this->list_.commands.back().graph_image = graph_image;
}

void UiBuilder::add_text(
  const FontAtlas& font,
  glm::vec2 pos,
  std::string_view utf8,
  uint32_t rgba,
  float max_width
) {
  this->add_text_scaled(font, pos, utf8, rgba, max_width, 1.f);
}

void UiBuilder::add_text_scaled(
  const FontAtlas& font,
  glm::vec2 pos,
  std::string_view utf8,
  uint32_t rgba,
  float max_width,
  float scale
) {
  if (!font.valid() || utf8.empty() || scale <= 0.f) {
    return;
  }
  const auto layout = font.layout_text(utf8, max_width > 0.f ? max_width / scale : 0.f);
  const uint32_t color = pack_rgba(rgba);
  for (const auto& text_glyph : layout.glyphs) {
    if (text_glyph.glyph.size.x <= 0.f || text_glyph.glyph.size.y <= 0.f) {
      continue;
    }
    const float x = std::round(pos.x + text_glyph.position.x * scale);
    const float y = std::round(pos.y + text_glyph.position.y * scale);
    const float width = std::max(1.f, std::round(text_glyph.glyph.size.x * scale));
    const float height = std::max(1.f, std::round(text_glyph.glyph.size.y * scale));
    this->append_quad(
      x,
      y,
      width,
      height,
      glm::vec4(0.f),
      text_glyph.glyph.uv_min,
      text_glyph.glyph.uv_max,
      color,
      text_glyph.texture,
      static_cast<uint32_t>(UiDrawFlags::TextAlphaMask),
      glm::vec4(0.f),
      glm::vec4(0.f),
      0.f,
      0.f
    );
  }
}

} // namespace hierro

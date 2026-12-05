#pragma once

#include "hierro/ui/font.hpp"
#include "hierro/ui/ui_draw_list.hpp"
#include <cstdint>
#include <string_view>
#include <vector>
#include <glm/glm.hpp>

namespace hierro {

// Immediate-mode-style builder for native 2D UI primitives. Colors use
// 0xRRGGBBAA the first time they enter this API and are stored as packed
// RGBA8 vertices for the UI shader.
class UiBuilder {
public:
  explicit UiBuilder(int32_t z_layer = ui_layer::kContent);

  int32_t z_layer() const;
  UiDrawList& list();
  const UiDrawList& list() const;
  void clear();
  void submit(UiDrawQueue& queue);

  void push_clip(UiRect clip);
  void pop_clip();

  void add_rect(UiRect rect, uint32_t rgba);
  void add_rounded_rect(
    UiRect rect,
    glm::vec4 radii,
    uint32_t fill_rgba,
    float border_width = 0.f,
    uint32_t border_rgba = 0
  );
  void add_shadow(UiRect rect, glm::vec4 radii, glm::vec2 offset, float softness, uint32_t rgba);
  void add_image(
    UiRect rect,
    SampledImage image,
    glm::vec4 radii = {},
    uint32_t tint_rgba = 0xffffffffu,
    bool premultiplied = false
  );
  void add_graph_image(
    UiRect rect,
    ImageId graph_image,
    glm::vec4 radii = {},
    uint32_t tint_rgba = 0xffffffffu,
    bool premultiplied = false
  );
  void add_text(
    const FontAtlas& font,
    glm::vec2 pos,
    std::string_view utf8,
    uint32_t rgba,
    float max_width = 0.f
  );
  void add_text_scaled(
    const FontAtlas& font,
    glm::vec2 pos,
    std::string_view utf8,
    uint32_t rgba,
    float max_width,
    float scale
  );
  void add_backdrop_blur(
    UiRect bounds,
    glm::vec4 radii = {},
    float radius = 8.f,
    uint32_t tint_rgba = 0x55141820u,
    float border_width = 0.f,
    uint32_t border_rgba = 0
  );

private:
  UiRect current_clip() const;
  void append_quad(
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
  );

  int32_t z_layer_ = ui_layer::kContent;
  UiDrawList list_;
  std::vector<UiBlurRegion> blur_regions_;
  std::vector<UiRect> clips_;
};

} // namespace hierro

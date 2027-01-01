#pragma once

#include "hierro/core/asset/handle.hpp"
#include "hierro/core/spatial/transform.hpp"
#include "hierro/core/base/types.hpp"
#include "hierro/render/rhi/pipeline.hpp"
#include "hierro/render/rhi/texture.hpp"
#include "hierro/render/app/texture_asset.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace hierro {

struct Camera2d;

inline glm::mat4
view_proj_2d(const Camera2d& camera, const Transform& transform, Extent2D viewport);
inline glm::mat4
view_proj_2d(const Camera2d& camera, const GlobalTransform& transform, Extent2D viewport);

struct Camera2d {
  float zoom = 1.f;
  bool active = true;
  glm::vec4 clear_color { 0.05f, 0.06f, 0.09f, 1.f };
  bool clear = true;

  glm::mat4 view_projection(const Transform& transform, Extent2D viewport) const {
    return view_proj_2d(*this, transform, viewport);
  }

  glm::mat4 view_projection(const GlobalTransform& transform, Extent2D viewport) const {
    return view_proj_2d(*this, transform, viewport);
  }
};

inline glm::mat4
view_proj_2d(const Camera2d& camera, const Transform& transform, Extent2D viewport) {
  const float width = viewport.width > 0 ? float(viewport.width) : 1.f;
  const float height = viewport.height > 0 ? float(viewport.height) : 1.f;
  const float zoom = camera.zoom > 0.0001f ? camera.zoom : 0.0001f;
  const float half_width = width / (2.f * zoom);
  const float half_height = height / (2.f * zoom);
  const glm::mat4 projection =
    glm::ortho(-half_width, half_width, -half_height, half_height, -1000.f, 1000.f);
  const glm::mat4 view =
    glm::rotate(glm::mat4(1.f), -transform.rotation_z(), glm::vec3(0.f, 0.f, 1.f))
    * glm::translate(glm::mat4(1.f), glm::vec3(-transform.xy(), 0.f));
  return projection * view;
}

inline glm::mat4
view_proj_2d(const Camera2d& camera, const GlobalTransform& transform, Extent2D viewport) {
  const glm::vec2 position(transform.matrix[3]);
  const float rotation = glm::atan(transform.matrix[0][1], transform.matrix[0][0]);
  Transform local;
  local.position = glm::vec3(position, 0.f);
  local.rotation = glm::angleAxis(rotation, glm::vec3(0.f, 0.f, 1.f));
  return view_proj_2d(camera, local, viewport);
}

inline glm::vec2 screen_to_world_2d(
  const Camera2d& camera,
  const Transform& transform,
  glm::vec2 screen_pos,
  Extent2D viewport
) {
  if (viewport.width == 0 || viewport.height == 0) {
    return transform.xy();
  }
  const glm::vec2 ndc(
    screen_pos.x / float(viewport.width) * 2.f - 1.f,
    screen_pos.y / float(viewport.height) * 2.f - 1.f
  );
  const auto inverse = glm::inverse(view_proj_2d(camera, transform, viewport));
  const glm::vec4 world = inverse * glm::vec4(ndc, 0.f, 1.f);
  return world.w != 0.f ? glm::vec2(world) / world.w : transform.xy();
}

inline glm::vec2 screen_to_world_2d(
  const Camera2d& camera,
  const GlobalTransform& transform,
  glm::vec2 screen_pos,
  Extent2D viewport
) {
  const glm::vec2 position(transform.matrix[3]);
  const float rotation = glm::atan(transform.matrix[0][1], transform.matrix[0][0]);
  Transform local;
  local.position = glm::vec3(position, 0.f);
  local.rotation = glm::angleAxis(rotation, glm::vec3(0.f, 0.f, 1.f));
  return screen_to_world_2d(camera, local, screen_pos, viewport);
}

struct Sprite {
  Handle<TextureAsset> texture {};
  glm::vec2 size { 32.f, 32.f };
  glm::vec4 color { 1.f };
  glm::vec4 uv_rect { 0.f, 0.f, 1.f, 1.f };
  glm::vec2 anchor { 0.5f, 0.5f };
  float z_order = 0.f;
  bool flip_x = false;
  bool flip_y = false;
  bool visible = true;
  BlendMode blend = BlendMode::eAlpha;
  bool soft_circle = false;

  static Sprite sheet_cell(
    Handle<TextureAsset> tex,
    glm::vec2 size,
    uint32_t col,
    uint32_t row,
    uint32_t cols,
    uint32_t rows
  ) {
    Sprite sprite;
    sprite.texture = tex;
    sprite.size = size;
    const float columns = float(cols == 0 ? 1u : cols);
    const float row_count = float(rows == 0 ? 1u : rows);
    sprite.uv_rect = glm::vec4(
      float(col) / columns,
      float(row) / row_count,
      float(col + 1u) / columns,
      float(row + 1u) / row_count
    );
    return sprite;
  }
};

using Sprite2d = Sprite;

enum class Shape2dKind : uint8_t {
  Circle = 0,
  RoundedRect = 1,
  Capsule = 2,
  Polygon = 3,
  Arc = 4,
  RadialGlow = 5,
};

struct Shape2d {
  Shape2dKind kind = Shape2dKind::Circle;
  glm::vec2 size { 32.f, 32.f };
  glm::vec4 fill_color { 1.f };
  glm::vec4 stroke_color { 0.f };
  float stroke_width = 0.f;
  float corner_radius = 0.f;
  float param0 = 0.f;
  float param1 = 0.f;
  float feather = 0.f;
  float z_order = 0.f;
  bool visible = true;
  BlendMode blend = BlendMode::eAlpha;

  static Shape2d
  circle(float radius, glm::vec4 fill, glm::vec4 stroke = glm::vec4(0.f), float stroke_w = 0.f) {
    Shape2d shape;
    shape.kind = Shape2dKind::Circle;
    shape.size = { std::max(radius, 0.f) * 2.f, std::max(radius, 0.f) * 2.f };
    shape.fill_color = fill;
    shape.stroke_color = stroke;
    shape.stroke_width = stroke_w;
    return shape;
  }

  static Shape2d ring(float radius, float thickness, glm::vec4 color) {
    Shape2d shape = Shape2d::circle(radius, color);
    const float outer = std::max(radius, 0.0001f);
    shape.param1 = std::clamp(1.f - std::max(thickness, 0.f) / outer, 0.f, 0.999f);
    return shape;
  }

  static Shape2d rounded_rect(
    glm::vec2 size,
    float radius,
    glm::vec4 fill,
    glm::vec4 stroke = glm::vec4(0.f),
    float stroke_w = 0.f
  ) {
    Shape2d shape;
    shape.kind = Shape2dKind::RoundedRect;
    shape.size = size;
    shape.corner_radius = radius;
    shape.fill_color = fill;
    shape.stroke_color = stroke;
    shape.stroke_width = stroke_w;
    return shape;
  }

  static Shape2d capsule(glm::vec2 a, glm::vec2 b, float thickness, glm::vec4 color) {
    Shape2d shape;
    shape.kind = Shape2dKind::Capsule;
    shape.size = { glm::length(b - a), std::max(thickness, 0.f) };
    shape.fill_color = color;
    return shape;
  }

  static Shape2d
  diamond(glm::vec2 size, glm::vec4 fill, glm::vec4 stroke = glm::vec4(0.f), float stroke_w = 0.f) {
    Shape2d shape;
    shape.kind = Shape2dKind::Polygon;
    shape.size = size;
    shape.param0 = 4.f;
    shape.fill_color = fill;
    shape.stroke_color = stroke;
    shape.stroke_width = stroke_w;
    return shape;
  }

  static Shape2d
  arc(float radius, float thickness, float start_rad, float sweep_rad, glm::vec4 color) {
    Shape2d shape;
    shape.kind = Shape2dKind::Arc;
    shape.size = { std::max(radius, 0.f) * 2.f, std::max(radius, 0.f) * 2.f };
    shape.fill_color = color;
    shape.param0 = start_rad;
    shape.param1 = sweep_rad;
    shape.stroke_width = std::max(thickness, 0.f);
    return shape;
  }

  static Shape2d glow(
    float radius,
    glm::vec4 color,
    float falloff = 4.5f,
    BlendMode blend = BlendMode::eAdditive
  ) {
    Shape2d shape;
    shape.kind = Shape2dKind::RadialGlow;
    shape.size = { std::max(radius, 0.f) * 2.f, std::max(radius, 0.f) * 2.f };
    shape.fill_color = color;
    shape.param0 = std::max(falloff, 0.0001f);
    shape.blend = blend;
    return shape;
  }
};

struct Shape2dItem {
  Shape2d shape;
  Transform transform;
};

struct Shape2dQueue {
  std::vector<Shape2dItem> items;

  void clear() {
    this->items.clear();
  }

  void line(glm::vec2 a, glm::vec2 b, float thickness, glm::vec4 color, float z_order = 0.f) {
    const glm::vec2 delta = b - a;
    Shape2d shape = Shape2d::capsule(a, b, thickness, color);
    shape.z_order = z_order;
    const glm::vec2 center = (a + b) * 0.5f;
    this->items.push_back(
      Shape2dItem {
        shape,
        Transform::from_xy(center.x, center.y).with_rotation_z(std::atan2(delta.y, delta.x)),
      }
    );
  }

  void circle(
    glm::vec2 center,
    float radius,
    glm::vec4 color,
    float z_order = 0.f,
    glm::vec4 stroke = glm::vec4(0.f),
    float stroke_width = 0.f
  ) {
    Shape2d shape = Shape2d::circle(radius, color, stroke, stroke_width);
    shape.z_order = z_order;
    this->items.push_back(Shape2dItem { shape, Transform::from_xy(center.x, center.y) });
  }

  void ring(glm::vec2 center, float radius, float thickness, glm::vec4 color, float z_order = 0.f) {
    Shape2d shape = Shape2d::ring(radius, thickness, color);
    shape.z_order = z_order;
    this->items.push_back(Shape2dItem { shape, Transform::from_xy(center.x, center.y) });
  }

  void glow(
    glm::vec2 center,
    float radius,
    glm::vec4 color,
    float z_order = 0.f,
    float falloff = 4.5f,
    BlendMode blend = BlendMode::eAlpha
  ) {
    Shape2d shape = Shape2d::glow(radius, color, falloff, blend);
    shape.z_order = z_order;
    this->items.push_back(Shape2dItem { shape, Transform::from_xy(center.x, center.y) });
  }

  void arc(
    glm::vec2 center,
    float radius,
    float thickness,
    float start_rad,
    float sweep_rad,
    glm::vec4 color,
    float z_order = 0.f
  ) {
    Shape2d shape = Shape2d::arc(radius, thickness, start_rad, sweep_rad, color);
    shape.z_order = z_order;
    this->items.push_back(Shape2dItem { shape, Transform::from_xy(center.x, center.y) });
  }
};

struct SpriteBatchStats {
  uint32_t sprite_count = 0;
  uint32_t particle_count = 0;
  uint32_t batch_count = 0;
  uint32_t draw_calls = 0;
};

} // namespace hierro

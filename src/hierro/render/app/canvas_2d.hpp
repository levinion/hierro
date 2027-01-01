#pragma once

#include "hierro/core/asset/handle.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/core/base/types.hpp"
#include "hierro/render/rhi/pipeline.hpp"
#include "hierro/render/rhi/texture.hpp"
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <span>

namespace hierro {

class Renderer;
class RenderContext;

// 8-way dihedral image orientation applied to sampled texture coordinates.
enum class ImageTransform : uint8_t {
  eNormal = 0,
  eRot90 = 1,
  eRot180 = 2,
  eRot270 = 3,
  eFlip = 4,
  eFlipRot90 = 5,
  eFlipRot180 = 6,
  eFlipRot270 = 7,
};

struct Draw2DOptions {
  float rotation = 0.f; // radians, clockwise in pixel space
  std::optional<glm::vec2> pivot {}; // defaults to rect center when unset
  BlendMode blend = BlendMode::ePremultipliedAlpha;
};

struct TextureDrawOptions {
  std::optional<Rect2DF> src {}; // source sub-rect in texels; full texture when unset
  // Normalized source UV rect {u0, v0, u1, v1}; takes precedence over src.
  std::optional<glm::vec4> uv_rect {};
  ImageTransform transform = ImageTransform::eNormal;
  glm::vec4 tint { 1.f, 1.f, 1.f, 1.f }; // premultiplied alpha applied via tint.a (and tint.rgb)
  float corner_radius = 0.f; // uniform corner radius in physical pixels
  glm::vec4 corner_radii { 0.f }; // per-corner (tl, tr, br, bl); overrides corner_radius when any > 0
  float rotation = 0.f; // radians, clockwise in pixel space
  std::optional<glm::vec2> pivot {}; // defaults to dst center when unset
  bool nearest = false; // snap UVs to texel centers
  bool opaque_alpha = false; // force sampled alpha = 1.0 (e.g. XRGB/XBGR)
  // When true the sampled texture is assumed premultiplied; false premultiplies
  // texel.rgb *= texel.a before tinting.
  bool premultiplied_source = true;
  // Treat texel.a as a glyph/mask alpha: out = vec4(tint.rgb * (tint.a * texel.a), tint.a * texel.a).
  bool alpha_mask = false;
  BlendMode blend = BlendMode::ePremultipliedAlpha;
};

// Immediate-mode pixel-space 2D canvas: zero ECS, zero custom shaders.
// Colors are straight RGBA and are premultiplied by the shader to match the
// default BlendMode::ePremultipliedAlpha.
class Canvas2D {
public:
  explicit Canvas2D(Renderer& renderer);
  ~Canvas2D();
  Canvas2D(const Canvas2D&) = delete;
  Canvas2D& operator=(const Canvas2D&) = delete;
  Canvas2D(Canvas2D&&) noexcept;
  Canvas2D& operator=(Canvas2D&&) noexcept;

  // Starts a new batch for a pixel-space viewport (clears queued draws/scissors).
  void begin(Extent2D viewport);
  void clear();

  // Scissor control (applies to subsequent draw_* calls until changed/cleared).
  void begin_scissor(Rect2D rect);
  void end_scissor();
  void set_scissors(std::span<const Rect2D> rects);
  void clear_scissors();

  // Pixel coordinates, top-left origin.
  void draw_rect(Rect2DF dst, glm::vec4 color, const Draw2DOptions& opts = {});
  void draw_rect_rounded(
    Rect2DF dst,
    float radius,
    glm::vec4 color,
    const Draw2DOptions& opts = {}
  );
  void draw_rect_rounded(
    Rect2DF dst,
    glm::vec4 radii,
    glm::vec4 color,
    const Draw2DOptions& opts = {}
  );
  void draw_rect_border(
    Rect2DF dst,
    float radius,
    float thickness,
    glm::vec4 color,
    const Draw2DOptions& opts = {}
  );
  void draw_rect_border(
    Rect2DF dst,
    glm::vec4 radii,
    float thickness,
    glm::vec4 color,
    const Draw2DOptions& opts = {}
  );
  // Soft drop shadow behind a rounded rect; softness is the blur radius and
  // the draw automatically expands the quad by softness + 1px.
  void draw_rect_shadow(
    Rect2DF dst,
    float radius,
    float softness,
    glm::vec4 color,
    const Draw2DOptions& opts = {}
  );
  void draw_rect_shadow(
    Rect2DF dst,
    glm::vec4 radii,
    float softness,
    glm::vec4 color,
    const Draw2DOptions& opts = {}
  );

  // ResourceManager-owned texture handle.
  void draw_texture(
    TextureHandle texture,
    Rect2DF dst,
    const TextureDrawOptions& opts = {}
  );
  // Pre-resolved bindless handles (for example an imported external image).
  void draw_texture(
    TextureHandles handles,
    Extent2D tex_size,
    Rect2DF dst,
    const TextureDrawOptions& opts = {}
  );

  // Uploads all queued instances once via context.upload_transient() and
  // records draw calls using pipelines cached per (target_format, BlendMode).
  hierro::Status flush(RenderContext& context);

  struct Impl;

private:
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro

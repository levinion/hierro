#include "hierro/render/app/canvas_2d.hpp"

#include "hierro/render/rhi/context.hpp"
#include "hierro/render/rhi/embedded_shaders.hpp"
#include "hierro/render/rhi/renderer.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace hierro {
namespace {

  constexpr uint8_t kCanvas2dSpv[] = {
#embed "../shaders/hierro_canvas_2d.spv"
  };


  constexpr uint32_t kFlagSolid = 1u << 0;
  constexpr uint32_t kFlagOpaqueAlpha = 1u << 1;
  constexpr uint32_t kFlagNearest = 1u << 2;
  constexpr uint32_t kFlagShadow = 1u << 3;
  constexpr uint32_t kFlagStraightSource = 1u << 4;
  constexpr uint32_t kFlagAlphaMask = 1u << 5;

  // Must stay in sync with Canvas2dInstance in hierro_canvas_2d.slang.
  struct Canvas2dInstance {
    glm::vec4 dst { 0.f, 0.f, 0.f, 0.f };
    glm::vec4 color { 1.f, 1.f, 1.f, 1.f };
    glm::vec4 transform { 0.f, 0.f, 1.f, 0.f }; // pivot x/y, cos, sin
    glm::vec4 corner_radii { 0.f, 0.f, 0.f, 0.f }; // tl, tr, br, bl
    glm::vec2 uv0 { 0.f, 0.f };
    glm::vec2 uvx { 1.f, 0.f };
    glm::vec2 uvy { 0.f, 1.f };
    glm::vec2 tex_size { 1.f, 1.f };
    float border_width = 0.f;
    uint32_t tex_index = UINT32_MAX;
    uint32_t samp_index = UINT32_MAX;
    uint32_t flags = 0;
  };

  static_assert(sizeof(Canvas2dInstance) == 112);
  static_assert(offsetof(Canvas2dInstance, dst) == 0);
  static_assert(offsetof(Canvas2dInstance, color) == 16);
  static_assert(offsetof(Canvas2dInstance, transform) == 32);
  static_assert(offsetof(Canvas2dInstance, corner_radii) == 48);
  static_assert(offsetof(Canvas2dInstance, uv0) == 64);
  static_assert(offsetof(Canvas2dInstance, uvx) == 72);
  static_assert(offsetof(Canvas2dInstance, uvy) == 80);
  static_assert(offsetof(Canvas2dInstance, tex_size) == 88);
  static_assert(offsetof(Canvas2dInstance, border_width) == 96);
  static_assert(offsetof(Canvas2dInstance, tex_index) == 100);
  static_assert(offsetof(Canvas2dInstance, samp_index) == 104);
  static_assert(offsetof(Canvas2dInstance, flags) == 108);

  // Must stay in sync with Push in hierro_canvas_2d.slang.
  struct Canvas2dPush {
    uint64_t instances = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t first = 0;
  };

  static_assert(sizeof(Canvas2dPush) == 24);
  static_assert(offsetof(Canvas2dPush, instances) == 0);
  static_assert(offsetof(Canvas2dPush, width) == 8);
  static_assert(offsetof(Canvas2dPush, height) == 12);
  static_assert(offsetof(Canvas2dPush, first) == 16);

  void ensure_canvas_shaders_registered() {
    static const bool registered = []() {
      register_embedded_shader(
        "shaders/hierro_canvas_2d.spv",
        std::span<const uint8_t>(kCanvas2dSpv, sizeof(kCanvas2dSpv))
      );
      return true;
    }();
    (void)registered;
  }

  glm::vec4 sanitize_radii(glm::vec4 radii) {
    return glm::vec4 {
      std::max(radii.x, 0.f),
      std::max(radii.y, 0.f),
      std::max(radii.z, 0.f),
      std::max(radii.w, 0.f),
    };
  }

  Canvas2dInstance make_quad_instance(
    Rect2DF dst,
    glm::vec4 color,
    float rotation,
    const std::optional<glm::vec2>& pivot
  ) {
    Canvas2dInstance instance;
    instance.dst = glm::vec4 { dst.x, dst.y, dst.width, dst.height };
    instance.color = color;
    const glm::vec2 center {
      dst.x + dst.width * 0.5f,
      dst.y + dst.height * 0.5f,
    };
    const glm::vec2 resolved_pivot = pivot.value_or(center);
    instance.transform = glm::vec4 {
      resolved_pivot.x,
      resolved_pivot.y,
      std::cos(rotation),
      std::sin(rotation),
    };
    return instance;
  }

  // Applies the 8-way dihedral image orientation to normalized local (u, v).
  void apply_image_transform(ImageTransform transform, float& u, float& v) {
    float ru = u;
    float rv = v;
    switch (transform) {
      case ImageTransform::eNormal:
      case ImageTransform::eFlip:
        ru = u;
        rv = v;
        break;
      case ImageTransform::eRot90:
      case ImageTransform::eFlipRot90:
        ru = v;
        rv = 1.f - u;
        break;
      case ImageTransform::eRot180:
      case ImageTransform::eFlipRot180:
        ru = 1.f - u;
        rv = 1.f - v;
        break;
      case ImageTransform::eRot270:
      case ImageTransform::eFlipRot270:
        ru = 1.f - v;
        rv = u;
        break;
    }
    switch (transform) {
      case ImageTransform::eFlip:
      case ImageTransform::eFlipRot90:
      case ImageTransform::eFlipRot180:
      case ImageTransform::eFlipRot270:
        ru = 1.f - ru;
        break;
      default:
        break;
    }
    u = ru;
    v = rv;
  }

  std::optional<Rect2D> clamp_scissor(Rect2D rect, Extent2D viewport) {
    const int64_t width = static_cast<int64_t>(viewport.width);
    const int64_t height = static_cast<int64_t>(viewport.height);
    const int64_t x0 = std::clamp<int64_t>(static_cast<int64_t>(rect.x), 0, width);
    const int64_t y0 = std::clamp<int64_t>(static_cast<int64_t>(rect.y), 0, height);
    const int64_t x1 = std::clamp<int64_t>(
      static_cast<int64_t>(rect.x) + static_cast<int64_t>(rect.width),
      0,
      width
    );
    const int64_t y1 = std::clamp<int64_t>(
      static_cast<int64_t>(rect.y) + static_cast<int64_t>(rect.height),
      0,
      height
    );
    if (x1 <= x0 || y1 <= y0) {
      return std::nullopt;
    }
    return Rect2D {
      static_cast<int32_t>(x0),
      static_cast<int32_t>(y0),
      static_cast<uint32_t>(x1 - x0),
      static_cast<uint32_t>(y1 - y0),
    };
  }

} // namespace

struct Canvas2D::Impl {
  struct DrawRecord {
    uint32_t instance = 0;
    uint32_t scissor_state = 0;
    BlendMode blend = BlendMode::ePremultipliedAlpha;
  };

  struct ScissorState {
    uint32_t offset = 0;
    uint32_t count = 0;
  };

  struct ScissorFrame {
    uint32_t saved_offset = 0;
    uint32_t saved_count = 0;
  };

  struct CachedPipeline {
    Format format = Format::eUndefined;
    BlendMode blend = BlendMode::ePremultipliedAlpha;
    SampleCount samples = SampleCount::e1;
    Pipeline* pipeline = nullptr;
  };

  Renderer* renderer = nullptr;
  Extent2D viewport { 0, 0 };
  std::vector<Canvas2dInstance> instances;
  std::vector<DrawRecord> draws;
  std::vector<ScissorState> scissor_states;
  std::vector<Rect2D> scissor_rects;
  std::vector<Rect2D> current_scissors;
  std::vector<Rect2D> saved_scissors;
  std::vector<ScissorFrame> scissor_stack;
  std::vector<CachedPipeline> pipeline_cache;
  uint32_t current_scissor_state = 0;
  bool scissor_state_dirty = false;

  void reset_frame_state() {
    this->instances.clear();
    this->draws.clear();
    this->scissor_states.clear();
    this->scissor_rects.clear();
    this->current_scissors.clear();
    this->saved_scissors.clear();
    this->scissor_stack.clear();
    this->scissor_states.push_back(ScissorState { 0, 0 });
    this->current_scissor_state = 0;
    this->scissor_state_dirty = false;
  }

  uint32_t materialize_scissor_state() {
    if (!this->scissor_state_dirty) {
      return this->current_scissor_state;
    }
    const uint32_t offset = static_cast<uint32_t>(this->scissor_rects.size());
    this->scissor_rects.insert(
      this->scissor_rects.end(),
      this->current_scissors.begin(),
      this->current_scissors.end()
    );
    const uint32_t count = static_cast<uint32_t>(this->current_scissors.size());
    this->scissor_states.push_back(ScissorState { offset, count });
    this->current_scissor_state =
      static_cast<uint32_t>(this->scissor_states.size() - 1);
    this->scissor_state_dirty = false;
    return this->current_scissor_state;
  }

  void push_instance(const Canvas2dInstance& instance, BlendMode blend) {
    const uint32_t scissor_state = this->materialize_scissor_state();
    const uint32_t instance_index = static_cast<uint32_t>(this->instances.size());
    this->instances.push_back(instance);
    this->draws.push_back(
      DrawRecord { instance_index, scissor_state, blend }
    );
  }

  void queue_solid(
    Rect2DF dst,
    glm::vec4 corner_radii,
    float border_width,
    glm::vec4 color,
    const Draw2DOptions& opts
  ) {
    if (dst.width <= 0.f || dst.height <= 0.f) {
      return;
    }
    Canvas2dInstance instance = make_quad_instance(dst, color, opts.rotation, opts.pivot);
    instance.corner_radii = sanitize_radii(corner_radii);
    instance.border_width = std::max(border_width, 0.f);
    instance.flags = kFlagSolid;
    this->push_instance(instance, opts.blend);
  }

  void queue_shadow(
    Rect2DF dst,
    glm::vec4 radii,
    float softness,
    glm::vec4 color,
    const Draw2DOptions& opts
  ) {
    if (dst.width <= 0.f || dst.height <= 0.f) {
      return;
    }
    const float margin = std::max(softness, 0.f) + 1.f;
    const Rect2DF expanded {
      dst.x - margin,
      dst.y - margin,
      dst.width + 2.f * margin,
      dst.height + 2.f * margin,
    };
    Canvas2dInstance instance =
      make_quad_instance(expanded, color, opts.rotation, opts.pivot);
    instance.corner_radii = sanitize_radii(radii);
    instance.border_width = std::max(softness, 0.f);
    instance.flags = kFlagSolid | kFlagShadow;
    this->push_instance(instance, opts.blend);
  }

  void queue_texture(
    TextureHandles handles,
    Extent2D tex_size,
    Rect2DF dst,
    const TextureDrawOptions& opts
  ) {
    const bool has_uv_rect = opts.uv_rect.has_value();
    if (
      dst.width <= 0.f || dst.height <= 0.f
      || (!has_uv_rect && (tex_size.width == 0 || tex_size.height == 0))
      || handles.texture == UINT32_MAX || handles.sampler == UINT32_MAX
    ) {
      return;
    }
    const float tex_width = static_cast<float>(tex_size.width > 0 ? tex_size.width : 1u);
    const float tex_height = static_cast<float>(tex_size.height > 0 ? tex_size.height : 1u);
    float su0 = 0.f;
    float sv0 = 0.f;
    float du = 1.f;
    float dv = 1.f;
    if (has_uv_rect) {
      const glm::vec4 uv = *opts.uv_rect;
      const float u0 = std::clamp(uv.x, 0.f, 1.f);
      const float v0 = std::clamp(uv.y, 0.f, 1.f);
      const float u1 = std::clamp(uv.z, 0.f, 1.f);
      const float v1 = std::clamp(uv.w, 0.f, 1.f);
      if (u1 <= u0 || v1 <= v0) {
        return;
      }
      su0 = u0;
      sv0 = v0;
      du = u1 - u0;
      dv = v1 - v0;
    } else {
      const Rect2DF src = opts.src.value_or(
        Rect2DF { 0.f, 0.f, tex_width, tex_height }
      );
      const float sx0 = std::clamp(src.x, 0.f, tex_width);
      const float sy0 = std::clamp(src.y, 0.f, tex_height);
      const float sx1 = std::clamp(src.x + src.width, 0.f, tex_width);
      const float sy1 = std::clamp(src.y + src.height, 0.f, tex_height);
      if (sx1 <= sx0 || sy1 <= sy0) {
        return;
      }
      su0 = sx0 / tex_width;
      sv0 = sy0 / tex_height;
      du = (sx1 - sx0) / tex_width;
      dv = (sy1 - sy0) / tex_height;
    }
    const auto map_uv = [&](float u, float v) -> glm::vec2 {
      apply_image_transform(opts.transform, u, v);
      return glm::vec2 { su0 + du * u, sv0 + dv * v };
    };
    const glm::vec2 uv0 = map_uv(0.f, 0.f);
    const glm::vec2 uv1 = map_uv(1.f, 0.f);
    const glm::vec2 uv2 = map_uv(0.f, 1.f);

    Canvas2dInstance instance = make_quad_instance(dst, opts.tint, opts.rotation, opts.pivot);
    instance.uv0 = glm::vec2 { uv0.x, uv0.y };
    instance.uvx = glm::vec2 { uv1.x - uv0.x, uv1.y - uv0.y };
    instance.uvy = glm::vec2 { uv2.x - uv0.x, uv2.y - uv0.y };
    instance.tex_size = glm::vec2 { tex_width, tex_height };
    glm::vec4 radii = sanitize_radii(opts.corner_radii);
    const bool per_corner =
      radii.x > 0.f || radii.y > 0.f || radii.z > 0.f || radii.w > 0.f;
    if (!per_corner) {
      const float radius = std::max(opts.corner_radius, 0.f);
      radii = glm::vec4 { radius, radius, radius, radius };
    }
    instance.corner_radii = radii;
    instance.border_width = 0.f;
    instance.tex_index = handles.texture;
    instance.samp_index = handles.sampler;
    instance.flags = 0;
    if (opts.opaque_alpha) {
      instance.flags |= kFlagOpaqueAlpha;
    }
    if (opts.nearest) {
      instance.flags |= kFlagNearest;
    }
    if (!opts.premultiplied_source) {
      instance.flags |= kFlagStraightSource;
    }
    if (opts.alpha_mask) {
      instance.flags |= kFlagAlphaMask;
    }
    this->push_instance(instance, opts.blend);
  }

  hierro::Status pipeline_for(
    Format format,
    BlendMode blend,
    SampleCount samples,
    Pipeline*& out
  ) {
    for (const auto& entry : this->pipeline_cache) {
      if (entry.format == format && entry.blend == blend && entry.samples == samples) {
        out = entry.pipeline;
        return hierro::Ok();
      }
    }
    PipelineDesc desc;
    desc.shader = "shaders/hierro_canvas_2d.spv";
    desc.color_formats = { format };
    desc.graphics.cull_mode = CullMode::eNone;
    desc.graphics.topology = PrimitiveTopology::eTriangleList;
    desc.graphics.depth_test = false;
    desc.graphics.depth_write = false;
    desc.graphics.blend = blend;
    desc.graphics.samples = samples;
    desc.graphics.vertex_entry = "vertMain";
    desc.graphics.fragment_entry = "fragMain";
    HIERRO_ASSIGN_OR_RETURN(
      auto* pipeline,
      this->renderer->create_pipeline(std::move(desc))
    );
    this->pipeline_cache.push_back(CachedPipeline { format, blend, samples, pipeline });
    out = pipeline;
    return hierro::Ok();
  }

  hierro::Status flush(RenderContext& context) {
    if (this->draws.empty() || this->instances.empty()) {
      return hierro::Ok();
    }
    HIERRO_ASSIGN_OR_RETURN(
      auto instances_address,
      context.upload_transient(
        this->instances.data(),
        this->instances.size() * sizeof(Canvas2dInstance),
        alignof(Canvas2dInstance)
      )
    );
    const Format target_format = context.target_format();
    const SampleCount target_samples = context.target_samples();
    Pipeline* bound_pipeline = nullptr;
    for (const auto& draw : this->draws) {
      const auto& scissor_state = this->scissor_states[draw.scissor_state];
      bool has_visible_rect = scissor_state.count == 0
        && this->viewport.width > 0 && this->viewport.height > 0;
      if (scissor_state.count != 0) {
        for (uint32_t i = 0; i < scissor_state.count; ++i) {
          const Rect2D& rect = this->scissor_rects[scissor_state.offset + i];
          if (clamp_scissor(rect, this->viewport)) {
            has_visible_rect = true;
            break;
          }
        }
      }
      if (!has_visible_rect) {
        continue;
      }
      Pipeline* pipeline = nullptr;
      HIERRO_RETURN_IF_ERROR(
        this->pipeline_for(target_format, draw.blend, target_samples, pipeline)
      );
      if (pipeline != bound_pipeline) {
        HIERRO_RETURN_IF_ERROR(context.bind_pipeline(pipeline));
        bound_pipeline = pipeline;
      }
      Canvas2dPush push;
      push.instances = instances_address;
      push.width = this->viewport.width;
      push.height = this->viewport.height;
      push.first = draw.instance;
      context.push_data(push);
      if (scissor_state.count == 0) {
        context.set_scissor(0, 0, this->viewport.width, this->viewport.height);
        context.draw(6, 1, 0, 0);
        continue;
      }
      for (uint32_t i = 0; i < scissor_state.count; ++i) {
        const Rect2D& rect = this->scissor_rects[scissor_state.offset + i];
        const auto clamped = clamp_scissor(rect, this->viewport);
        if (!clamped) {
          continue;
        }
        context.set_scissor(clamped->x, clamped->y, clamped->width, clamped->height);
        context.draw(6, 1, 0, 0);
      }
    }
    return hierro::Ok();
  }
};

Canvas2D::Canvas2D(Renderer& renderer) : impl_(std::make_unique<Impl>()) {
  ensure_canvas_shaders_registered();
  this->impl_->renderer = &renderer;
  this->impl_->reset_frame_state();
}

Canvas2D::~Canvas2D() = default;

Canvas2D::Canvas2D(Canvas2D&&) noexcept = default;

Canvas2D& Canvas2D::operator=(Canvas2D&&) noexcept = default;

void Canvas2D::begin(Extent2D viewport) {
  this->impl_->viewport = viewport;
  this->impl_->reset_frame_state();
}

void Canvas2D::clear() {
  this->impl_->reset_frame_state();
}

void Canvas2D::begin_scissor(Rect2D rect) {
  auto& impl = *this->impl_;
  const Impl::ScissorFrame frame {
    static_cast<uint32_t>(impl.saved_scissors.size()),
    static_cast<uint32_t>(impl.current_scissors.size()),
  };
  impl.saved_scissors.insert(
    impl.saved_scissors.end(),
    impl.current_scissors.begin(),
    impl.current_scissors.end()
  );
  impl.scissor_stack.push_back(frame);
  impl.current_scissors.clear();
  impl.current_scissors.push_back(rect);
  impl.scissor_state_dirty = true;
}

void Canvas2D::end_scissor() {
  auto& impl = *this->impl_;
  if (impl.scissor_stack.empty()) {
    impl.current_scissors.clear();
    impl.scissor_state_dirty = true;
    return;
  }
  const Impl::ScissorFrame frame = impl.scissor_stack.back();
  impl.scissor_stack.pop_back();
  impl.current_scissors.assign(
    impl.saved_scissors.begin() + frame.saved_offset,
    impl.saved_scissors.begin() + frame.saved_offset + frame.saved_count
  );
  impl.saved_scissors.resize(frame.saved_offset);
  impl.scissor_state_dirty = true;
}

void Canvas2D::set_scissors(std::span<const Rect2D> rects) {
  this->impl_->current_scissors.assign(rects.begin(), rects.end());
  this->impl_->scissor_state_dirty = true;
}

void Canvas2D::clear_scissors() {
  this->impl_->current_scissors.clear();
  this->impl_->scissor_state_dirty = true;
}

void Canvas2D::draw_rect(Rect2DF dst, glm::vec4 color, const Draw2DOptions& opts) {
  this->impl_->queue_solid(
    dst,
    glm::vec4 { 0.f, 0.f, 0.f, 0.f },
    0.f,
    color,
    opts
  );
}

void Canvas2D::draw_rect_rounded(
  Rect2DF dst,
  float radius,
  glm::vec4 color,
  const Draw2DOptions& opts
) {
  this->impl_->queue_solid(
    dst,
    glm::vec4 { radius, radius, radius, radius },
    0.f,
    color,
    opts
  );
}

void Canvas2D::draw_rect_rounded(
  Rect2DF dst,
  glm::vec4 radii,
  glm::vec4 color,
  const Draw2DOptions& opts
) {
  this->impl_->queue_solid(dst, radii, 0.f, color, opts);
}

void Canvas2D::draw_rect_border(
  Rect2DF dst,
  float radius,
  float thickness,
  glm::vec4 color,
  const Draw2DOptions& opts
) {
  if (thickness <= 0.f) {
    return;
  }
  this->impl_->queue_solid(
    dst,
    glm::vec4 { radius, radius, radius, radius },
    thickness,
    color,
    opts
  );
}

void Canvas2D::draw_rect_border(
  Rect2DF dst,
  glm::vec4 radii,
  float thickness,
  glm::vec4 color,
  const Draw2DOptions& opts
) {
  if (thickness <= 0.f) {
    return;
  }
  this->impl_->queue_solid(dst, radii, thickness, color, opts);
}

void Canvas2D::draw_rect_shadow(
  Rect2DF dst,
  float radius,
  float softness,
  glm::vec4 color,
  const Draw2DOptions& opts
) {
  this->impl_->queue_shadow(
    dst,
    glm::vec4 { radius, radius, radius, radius },
    softness,
    color,
    opts
  );
}

void Canvas2D::draw_rect_shadow(
  Rect2DF dst,
  glm::vec4 radii,
  float softness,
  glm::vec4 color,
  const Draw2DOptions& opts
) {
  this->impl_->queue_shadow(dst, radii, softness, color, opts);
}

void Canvas2D::draw_texture(
  TextureHandle texture,
  Rect2DF dst,
  const TextureDrawOptions& opts
) {
  Texture* found = this->impl_->renderer->resources().get(texture);
  if (!found) {
    return;
  }
  const TextureInfo info = found->info();
  if (info.width == 0 || info.height == 0 || info.is_cubemap) {
    return;
  }
  auto handles = found->handles();
  if (!handles) {
    return;
  }
  this->impl_->queue_texture(
    *handles,
    Extent2D { info.width, info.height },
    dst,
    opts
  );
}

void Canvas2D::draw_texture(
  TextureHandles handles,
  Extent2D tex_size,
  Rect2DF dst,
  const TextureDrawOptions& opts
) {
  this->impl_->queue_texture(handles, tex_size, dst, opts);
}

hierro::Status Canvas2D::flush(RenderContext& context) {
  return this->impl_->flush(context);
}

} // namespace hierro

#include "hierro/ui/ui_canvas.hpp"

#include "hierro/render/app/canvas_2d.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <vector>

namespace hierro {
namespace {

  float srgb_to_linear(float channel) {
    return channel <= 0.04045f ? channel / 12.92f : std::pow((channel + 0.055f) / 1.055f, 2.4f);
  }

  glm::vec4 unpack_linear_packed(uint32_t packed) {
    return glm::vec4 {
      srgb_to_linear(float(packed & 0xffu) / 255.f),
      srgb_to_linear(float((packed >> 8) & 0xffu) / 255.f),
      srgb_to_linear(float((packed >> 16) & 0xffu) / 255.f),
      float((packed >> 24) & 0xffu) / 255.f,
    };
  }

  glm::vec4 srgb_vec4_to_linear(glm::vec4 color) {
    return glm::vec4 {
      srgb_to_linear(color.r),
      srgb_to_linear(color.g),
      srgb_to_linear(color.b),
      color.a,
    };
  }

  void submit_command(Canvas2D& canvas, const UiDrawList& list, const UiDrawCmd& command) {
    if (command.index_count < 6 || command.vertex_offset < 0) {
      return;
    }
    const size_t vertex_base = static_cast<size_t>(command.vertex_offset);
    if (vertex_base + 4 > list.vertices.size()) {
      return;
    }
    if (command.graph_image != ImageId {}) {
      return;
    }
    const UiVertex& v0 = list.vertices[vertex_base];
    const UiVertex& v2 = list.vertices[vertex_base + 2];
    const Rect2DF quad_dst {
      v0.pos.x,
      v0.pos.y,
      v2.pos.x - v0.pos.x,
      v2.pos.y - v0.pos.y,
    };
    const glm::vec4 linear_color = unpack_linear_packed(v0.color);
    const uint32_t flags = command.flags;
    const bool text_alpha_mask = (flags & static_cast<uint32_t>(UiDrawFlags::TextAlphaMask)) != 0u;
    const bool sdf_shadow = (flags & static_cast<uint32_t>(UiDrawFlags::SdfShadow)) != 0u;
    const bool rounded = (flags & static_cast<uint32_t>(UiDrawFlags::SdfRoundedRect)) != 0u;
    const bool premultiplied =
      (flags & static_cast<uint32_t>(UiDrawFlags::PremultipliedAlpha)) != 0u;
    const bool has_texture =
      command.texture.image != UINT32_MAX && command.texture.sampler != UINT32_MAX;

    const bool clipped = command.scissor.width != 0 && command.scissor.height != 0;
    if (clipped) {
      canvas.begin_scissor(
        Rect2D {
          command.scissor.x,
          command.scissor.y,
          command.scissor.width,
          command.scissor.height,
        }
      );
    } else {
      canvas.clear_scissors();
    }

    if (text_alpha_mask) {
      if (has_texture) {
        TextureDrawOptions options;
        options.uv_rect = glm::vec4 { v0.uv.x, v0.uv.y, v2.uv.x, v2.uv.y };
        options.tint = linear_color;
        options.alpha_mask = true;
        canvas.draw_texture(
          TextureHandles { command.texture.image, command.texture.sampler },
          Extent2D { 1, 1 },
          quad_dst,
          options
        );
      } else {
        canvas.draw_rect(quad_dst, linear_color);
      }
    } else if (sdf_shadow) {
      canvas.draw_rect_shadow(
        Rect2DF {
          command.rect_bounds.x,
          command.rect_bounds.y,
          command.rect_bounds.z,
          command.rect_bounds.w,
        },
        command.corner_radii,
        command.shadow_softness,
        linear_color
      );
    } else if (has_texture) {
      TextureDrawOptions options;
      options.uv_rect = glm::vec4 { v0.uv.x, v0.uv.y, v2.uv.x, v2.uv.y };
      options.tint = linear_color;
      options.corner_radii = rounded ? command.corner_radii : glm::vec4 { 0.f };
      options.premultiplied_source = premultiplied;
      canvas.draw_texture(
        TextureHandles { command.texture.image, command.texture.sampler },
        Extent2D { 1, 1 },
        quad_dst,
        options
      );
    } else {
      if (linear_color.a > 0.f) {
        if (rounded) {
          canvas.draw_rect_rounded(quad_dst, command.corner_radii, linear_color);
        } else {
          canvas.draw_rect(quad_dst, linear_color);
        }
      }
      if (rounded && command.border_width > 0.f) {
        canvas.draw_rect_border(
          quad_dst,
          command.corner_radii,
          command.border_width,
          srgb_vec4_to_linear(command.border_color)
        );
      }
    }

    if (clipped) {
      canvas.end_scissor();
    }
  }

} // namespace

void submit_ui_to_canvas(const UiDrawQueue& queue, Canvas2D& canvas) {
  std::vector<size_t> order(queue.batches.size());
  std::iota(order.begin(), order.end(), size_t { 0 });
  std::stable_sort(order.begin(), order.end(), [&](size_t lhs, size_t rhs) {
    return queue.batches[lhs].z_layer < queue.batches[rhs].z_layer;
  });
  for (const size_t index : order) {
    const auto& list = queue.batches[index].list;
    if (list.vertices.empty() || list.indices.empty()) {
      continue;
    }
    for (const auto& command : list.commands) {
      submit_command(canvas, list, command);
    }
  }
}

void submit_ui_to_canvas(const UiDrawQueue& queue, Canvas2D& canvas, Extent2D viewport) {
  canvas.begin(viewport);
  submit_ui_to_canvas(queue, canvas);
}

} // namespace hierro

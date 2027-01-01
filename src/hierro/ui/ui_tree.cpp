#include "hierro/ui/ui_tree.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/asset/assets.hpp"
#include "hierro/core/spatial/hierarchy.hpp"
#include "hierro/core/input/input.hpp"
#include "hierro/core/input/surface_provider.hpp"
#include "hierro/core/spatial/time.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/render/rhi/render_graph.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include "hierro/render/rhi/texture.hpp"
#include "hierro/render/app/texture_asset.hpp"
#include "hierro/ui/ui_builder.hpp"
#include "hierro/ui/ui_hit_test.hpp"
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hierro {
namespace {
  struct LogicalRect {
    float x = 0.f;
    float y = 0.f;
    float width = 0.f;
    float height = 0.f;
  };

  struct LayoutData {
    glm::vec2 measured { 0.f };
    UiRect physical {};
  };

  struct Tree {
    std::unordered_map<entt::entity, std::vector<entt::entity>> children;
    std::vector<entt::entity> roots;
  };

  bool has_ui_node(const entt::registry& registry, entt::entity entity) {
    return entity != entt::null && registry.valid(entity) && registry.all_of<UiNode>(entity);
  }

  Tree build_tree(entt::registry& registry) {
    Tree tree;
    std::unordered_set<entt::entity> included;
    const auto nodes = registry.view<UiNode>();
    for (const auto entity : nodes) {
      auto* children = registry.try_get<Children>(entity);
      if (!children) {
        continue;
      }
      for (const auto child : children->entities) {
        if (!has_ui_node(registry, child)) {
          continue;
        }
        const auto* parent = registry.try_get<Parent>(child);
        if (!parent || parent->entity != entity) {
          continue;
        }
        tree.children[entity].push_back(child);
        included.insert(child);
      }
    }
    // Legacy hierarchies can have Parent links without a populated Children
    // cache. Preserve those nodes after the ordered cache entries.
    for (const auto entity : nodes) {
      const auto* parent = registry.try_get<Parent>(entity);
      if (!has_ui_node(registry, parent ? parent->entity : entt::null)) {
        tree.roots.push_back(entity);
        continue;
      }
      if (included.insert(entity).second) {
        tree.children[parent->entity].push_back(entity);
      }
    }
    std::stable_sort(tree.roots.begin(), tree.roots.end(), [&](entt::entity a, entt::entity b) {
      return registry.get<UiNode>(a).z_layer < registry.get<UiNode>(b).z_layer;
    });
    return tree;
  }

  const FontAtlas* resolve_font(World& world, const UiText& text) {
    if (text.font_handle.valid()) {
      if (const auto* assets = world.try_resource<Assets<FontAtlas>>(); assets) {
        if (const auto* asset = assets->get(text.font_handle); asset && asset->valid()) {
          return asset;
        }
      }
    }
    if (text.font) {
      return text.font;
    }
    auto* fallback = world.try_resource<UiDefaultFont>();
    return fallback ? &fallback->font : nullptr;
  }

  glm::vec2 measure_text(
    const FontAtlas* font,
    const UiText& text,
    float max_width,
    float extra_scale = 1.f
  ) {
    if (!font || !font->valid() || text.text.empty() || text.scale <= 0.f || extra_scale <= 0.f) {
      return {};
    }
    const float scale = text.scale * extra_scale;
    const float font_max_width = max_width > 0.f ? max_width / scale : 0.f;
    const auto measured = font->measure_text(text.text, font_max_width);
    return glm::vec2(measured.x * scale, std::max(measured.y, font->line_height()) * scale);
  }

  const FontAtlas* default_font(World& world) {
    auto* fallback = world.try_resource<UiDefaultFont>();
    return fallback ? &fallback->font : nullptr;
  }

  std::string_view text_input_display(const UiTextInput& input) {
    return input.value.empty() ? std::string_view(input.placeholder)
                               : std::string_view(input.value);
  }

  glm::vec2 measure_text_input(World& world, const UiTextInput& input, float max_width) {
    const auto* font = default_font(world);
    if (!font || !font->valid()) {
      return {};
    }
    const auto measured = font->measure_text(text_input_display(input), max_width);
    return glm::vec2(measured.x, std::max(measured.y, font->line_height()));
  }

  glm::vec2 image_intrinsic(
    World& world,
    const entt::registry& registry,
    entt::entity entity,
    float content_scale
  ) {
    glm::vec2 result { 0.f };
    if (const auto* image = registry.try_get<UiImage>(entity); image && image->texture.valid()) {
      const auto texture_handle = resolve_texture_handle(world, image->texture);
      auto* render = world.try_resource<RenderDevice>();
      if (render && texture_handle.valid()) {
        if (auto* texture = render->resources().get(texture_handle); texture) {
          result = glm::vec2(float(texture->info().width), float(texture->info().height));
        }
      }
    }
    if (
      const auto* graph_image = registry.try_get<UiGraphImage>(entity);
      graph_image && graph_image->image != ImageId{}
    ) {
      auto* render = world.try_resource<RenderDevice>();
      if (render) {
        if (const auto extent = render->graph().image_extent(graph_image->image); extent) {
          result = glm::max(result, glm::vec2(float(extent->width), float(extent->height)));
        }
      }
    }
    return result / std::max(content_scale, 0.0001f);
  }

  float cross_extent(UiSize size, float intrinsic, float available, UiAlign align) {
    if (align == UiAlign::Stretch) {
      return available;
    }
    if (size.px > 0.f) {
      return size.px;
    }
    if (size.flex > 0.f) {
      return available;
    }
    return intrinsic;
  }

  float cross_position(UiAlign align, float start, float available, float size) {
    switch (align) {
      case UiAlign::Center:
        return start + (available - size) * 0.5f;
      case UiAlign::End:
        return start + available - size;
      case UiAlign::Stretch:
      case UiAlign::Start:
      default:
        return start;
    }
  }

  float resolve_extent(const UiSize& size, float intrinsic) {
    return size.px > 0.f ? size.px : intrinsic;
  }

  glm::vec2 measure_node(
    World& world,
    entt::registry& registry,
    entt::entity entity,
    const Tree& tree,
    std::unordered_map<entt::entity, LayoutData>& layout,
    std::unordered_set<entt::entity>& visiting,
    float content_scale
  ) {
    if (const auto found = layout.find(entity); found != layout.end()) {
      return found->second.measured;
    }
    if (!visiting.insert(entity).second) {
      return {};
    }
    const auto& node = registry.get<UiNode>(entity);
    const float content_width_limit = node.width.px > 0.f
      ? std::max(0.f, node.width.px - node.padding.left - node.padding.right)
      : 0.f;

    glm::vec2 text_size { 0.f };
    if (const auto* text = registry.try_get<UiText>(entity); text) {
      text_size = measure_text(resolve_font(world, *text), *text, content_width_limit);
    }
    if (const auto* input = registry.try_get<UiTextInput>(entity); input) {
      const auto input_size = measure_text_input(world, *input, content_width_limit);
      text_size = glm::max(text_size, input_size);
    }
    const glm::vec2 image_size = image_intrinsic(world, registry, entity, content_scale);
    float own_width = std::max(text_size.x, image_size.x);
    float own_height = std::max(text_size.y, image_size.y);

    float content_width = own_width;
    float content_height = own_height;
    const auto child_it = tree.children.find(entity);
    if (child_it != tree.children.end()) {
      const auto& children = child_it->second;
      if (node.dir == UiLayoutDir::Row) {
        float row_width = 0.f;
        float row_height = 0.f;
        for (const auto child : children) {
          const auto child_size =
            measure_node(world, registry, child, tree, layout, visiting, content_scale);
          row_width += child_size.x;
          row_height = std::max(row_height, child_size.y);
        }
        if (!children.empty()) {
          row_width += node.gap * float(children.size() - 1);
        }
        content_width = std::max(content_width, row_width);
        content_height = std::max(content_height, row_height);
      } else if (node.dir == UiLayoutDir::Column) {
        float column_width = 0.f;
        float column_height = 0.f;
        for (const auto child : children) {
          const auto child_size =
            measure_node(world, registry, child, tree, layout, visiting, content_scale);
          column_width = std::max(column_width, child_size.x);
          column_height += child_size.y;
        }
        if (!children.empty()) {
          column_height += node.gap * float(children.size() - 1);
        }
        content_width = std::max(content_width, column_width);
        content_height = std::max(content_height, column_height);
      } else {
        for (const auto child : children) {
          const auto child_size =
            measure_node(world, registry, child, tree, layout, visiting, content_scale);
          content_width = std::max(content_width, child_size.x);
          content_height = std::max(content_height, child_size.y);
        }
      }
    }
    content_width += node.padding.left + node.padding.right;
    content_height += node.padding.top + node.padding.bottom;
    const glm::vec2 measured {
      resolve_extent(node.width, content_width),
      resolve_extent(node.height, content_height),
    };
    layout[entity].measured = measured;
    visiting.erase(entity);
    return measured;
  }

  UiRect physical_rect(const LogicalRect& rect, float content_scale) {
    const auto pixel = [content_scale](float value) {
      return static_cast<int32_t>(std::lround(value * content_scale));
    };
    return UiRect {
      pixel(rect.x),
      pixel(rect.y),
      static_cast<uint32_t>(std::max(0, pixel(rect.width))),
      static_cast<uint32_t>(std::max(0, pixel(rect.height))),
    };
  }

  void arrange_node(
    entt::registry& registry,
    entt::entity entity,
    LogicalRect rect,
    const Tree& tree,
    std::unordered_map<entt::entity, LayoutData>& layout,
    float content_scale,
    std::unordered_set<entt::entity>& visiting
  );

  float update_scroll_bounds(
    entt::registry& registry,
    entt::entity entity,
    const UiNode& node,
    const std::vector<entt::entity>& children,
    std::unordered_map<entt::entity, LayoutData>& layout,
    float content_height
  ) {
    float scroll_offset = 0.f;
    if (auto* scroll = registry.try_get<UiScroll>(entity); scroll) {
      float total = 0.f;
      if (node.dir == UiLayoutDir::Column) {
        for (const auto child : children) {
          total += layout[child].measured.y;
        }
        total += node.gap * float(children.size() - 1);
      } else {
        for (const auto child : children) {
          total = std::max(total, layout[child].measured.y);
        }
      }
      scroll->content_height = total;
      const float max_offset = std::max(0.f, total - content_height);
      scroll->offset_y = std::clamp(scroll->offset_y, 0.f, max_offset);
      scroll_offset = scroll->offset_y;
    }
    return scroll_offset;
  }

  void arrange_stack_children(
    entt::registry& registry,
    const UiNode& node,
    const std::vector<entt::entity>& children,
    float content_x,
    float child_y,
    float content_width,
    float content_height,
    const Tree& tree,
    std::unordered_map<entt::entity, LayoutData>& layout,
    float content_scale,
    std::unordered_set<entt::entity>& visiting
  ) {
    for (const auto child : children) {
      const auto child_measured = layout[child].measured;
      const auto& child_node = registry.get<UiNode>(child);
      const float width = child_node.width.px > 0.f
        ? child_node.width.px
        : (child_node.width.flex > 0.f || child_node.width.auto_size ? content_width
                                                                     : child_measured.x);
      const float height = child_node.height.px > 0.f
        ? child_node.height.px
        : (child_node.height.flex > 0.f || child_node.height.auto_size ? content_height
                                                                       : child_measured.y);
      const float x = node.align == UiAlign::Stretch
        ? content_x
        : cross_position(node.align, content_x, content_width, width);
      const float y = node.align == UiAlign::Stretch
        ? child_y
        : cross_position(node.align, child_y, content_height, height);
      arrange_node(
        registry,
        child,
        LogicalRect { x, y, width, height },
        tree,
        layout,
        content_scale,
        visiting
      );
    }
  }

  void arrange_linear_children(
    entt::registry& registry,
    const UiNode& node,
    const std::vector<entt::entity>& children,
    float content_x,
    float child_y,
    float content_width,
    float content_height,
    const Tree& tree,
    std::unordered_map<entt::entity, LayoutData>& layout,
    float content_scale,
    std::unordered_set<entt::entity>& visiting
  ) {
    const bool row = node.dir == UiLayoutDir::Row;
    const float main_extent = row ? content_width : content_height;
    const float cross_available = row ? content_height : content_width;
    float fixed_main = 0.f;
    float flex_total = 0.f;
    for (const auto child : children) {
      const auto& child_node = registry.get<UiNode>(child);
      const auto& main_size = row ? child_node.width : child_node.height;
      if (main_size.flex > 0.f) {
        flex_total += main_size.flex;
      } else {
        fixed_main += main_size.px > 0.f
          ? main_size.px
          : (row ? layout[child].measured.x : layout[child].measured.y);
      }
    }
    if (!children.empty()) {
      fixed_main += node.gap * float(children.size() - 1);
    }
    const float flex_space = std::max(0.f, main_extent - fixed_main);
    float cursor = row ? content_x : child_y;
    for (const auto child : children) {
      const auto& child_node = registry.get<UiNode>(child);
      const auto& main_size = row ? child_node.width : child_node.height;
      const auto& cross_size = row ? child_node.height : child_node.width;
      const auto measured = layout[child].measured;
      float main = main_size.px;
      if (main_size.flex > 0.f) {
        main = flex_total > 0.f ? flex_space * main_size.flex / flex_total : 0.f;
      } else if (main <= 0.f) {
        main = row ? measured.x : measured.y;
      }
      const float cross =
        cross_extent(cross_size, row ? measured.y : measured.x, cross_available, node.align);
      const float cross_start = row ? child_y : content_x;
      const float cross_offset = cross_position(node.align, 0.f, cross_available, cross);
      const LogicalRect child_rect = row
        ? LogicalRect { cursor, cross_start + cross_offset, main, cross }
        : LogicalRect { cross_start + cross_offset, cursor, cross, main };
      arrange_node(registry, child, child_rect, tree, layout, content_scale, visiting);
      cursor += main + node.gap;
    }
  }

  void arrange_node(
    entt::registry& registry,
    entt::entity entity,
    LogicalRect rect,
    const Tree& tree,
    std::unordered_map<entt::entity, LayoutData>& layout,
    float content_scale,
    std::unordered_set<entt::entity>& visiting
  ) {
    if (!visiting.insert(entity).second) {
      return;
    }
    auto& data = layout[entity];
    data.physical = physical_rect(rect, content_scale);
    const auto& node = registry.get<UiNode>(entity);
    const float content_x = rect.x + node.padding.left;
    const float content_y = rect.y + node.padding.top;
    const float content_width = std::max(0.f, rect.width - node.padding.left - node.padding.right);
    const float content_height =
      std::max(0.f, rect.height - node.padding.top - node.padding.bottom);
    const auto child_it = tree.children.find(entity);
    if (child_it == tree.children.end() || child_it->second.empty()) {
      if (auto* scroll = registry.try_get<UiScroll>(entity); scroll) {
        scroll->content_height = 0.f;
        scroll->offset_y = 0.f;
      }
      return;
    }
    const auto& children = child_it->second;
    const float scroll_offset =
      update_scroll_bounds(registry, entity, node, children, layout, content_height);
    const float child_y = content_y - scroll_offset;
    if (node.dir == UiLayoutDir::Stack) {
      arrange_stack_children(
        registry,
        node,
        children,
        content_x,
        child_y,
        content_width,
        content_height,
        tree,
        layout,
        content_scale,
        visiting
      );
      return;
    }
    arrange_linear_children(
      registry,
      node,
      children,
      content_x,
      child_y,
      content_width,
      content_height,
      tree,
      layout,
      content_scale,
      visiting
    );
  }

  LogicalRect compute_root_rect(
    const UiNode& node,
    glm::vec2 measured,
    float viewport_width,
    float viewport_height
  ) {
    const bool stretch = node.anchor == UiAnchor::Stretch;
    const float width =
      stretch ? std::max(0.f, viewport_width - node.offset.x * 2.f) : measured.x;
    const float height =
      stretch ? std::max(0.f, viewport_height - node.offset.y * 2.f) : measured.y;
    float x = node.offset.x;
    float y = node.offset.y;
    switch (node.anchor) {
      case UiAnchor::TopRight:
        x = viewport_width - width - node.offset.x;
        break;
      case UiAnchor::BottomLeft:
        y = viewport_height - height - node.offset.y;
        break;
      case UiAnchor::BottomRight:
        x = viewport_width - width - node.offset.x;
        y = viewport_height - height - node.offset.y;
        break;
      case UiAnchor::Center:
        x = (viewport_width - width) * 0.5f + node.offset.x;
        y = (viewport_height - height) * 0.5f + node.offset.y;
        break;
      case UiAnchor::TopLeft:
      case UiAnchor::Stretch:
      default:
        break;
    }
    return LogicalRect { x, y, width, height };
  }

  UiRect intersect_rect(UiRect a, UiRect b) {
    const int32_t right = std::min(a.x + int32_t(a.width), b.x + int32_t(b.width));
    const int32_t bottom = std::min(a.y + int32_t(a.height), b.y + int32_t(b.height));
    const int32_t left = std::max(a.x, b.x);
    const int32_t top = std::max(a.y, b.y);
    if (right <= left || bottom <= top) {
      return {};
    }
    return UiRect { left, top, uint32_t(right - left), uint32_t(bottom - top) };
  }

  struct EmitContext {
    World& world;
    entt::registry& registry;
    const Tree& tree;
    const std::unordered_map<entt::entity, LayoutData>& layout;
    float content_scale = 1.f;
    UiDrawQueue& queue;
    UiHitTestQueue& hits;
  };

  void emit_node_style(
    UiBuilder& builder,
    const UiStyle& style,
    const UiRect& rect,
    glm::vec4 radii,
    float content_scale
  ) {
    if (style.backdrop_blur) {
      builder.add_backdrop_blur(
        rect,
        radii,
        style.backdrop_blur->radius * content_scale,
        style.backdrop_blur->tint,
        0.f,
        0u
      );
    }
    if (style.shadow) {
      builder.add_shadow(
        rect,
        radii,
        style.shadow->offset * content_scale,
        style.shadow->softness * content_scale,
        style.shadow->color
      );
    }
    if (style.fill != 0u || style.border_width > 0.f) {
      builder.add_rounded_rect(
        rect,
        radii,
        style.fill,
        style.border_width * content_scale,
        style.border_color
      );
    }
  }

  void emit_node_images(
    UiBuilder& builder,
    entt::entity entity,
    const UiRect& rect,
    glm::vec4 radii,
    EmitContext& context
  ) {
    if (
      const auto* image = context.registry.try_get<UiImage>(entity);
      image && image->texture.valid()
    ) {
      const auto texture_handle = resolve_texture_handle(context.world, image->texture);
      auto* render = context.world.try_resource<RenderDevice>();
      if (render && texture_handle.valid()) {
        if (auto* texture = render->resources().get(texture_handle); texture) {
          if (auto handles = texture->handles(); handles) {
            builder.add_image(
              rect,
              SampledImage { handles->texture, handles->sampler },
              radii,
              image->tint
            );
          }
        }
      }
    }
    if (
      const auto* graph_image = context.registry.try_get<UiGraphImage>(entity);
      graph_image && graph_image->image != ImageId{}
    ) {
      builder.add_graph_image(rect, graph_image->image, radii, graph_image->tint);
    }
  }

  void emit_node_text(
    UiBuilder& builder,
    const UiNode& node,
    const UiText& text,
    const UiRect& rect,
    EmitContext& context
  ) {
    const auto* font = resolve_font(context.world, text);
    if (!font || !font->valid() || text.text.empty() || text.scale <= 0.f) {
      return;
    }
    const float left = float(rect.x) + node.padding.left * context.content_scale;
    const float top = float(rect.y) + node.padding.top * context.content_scale;
    const float width = std::max(
      0.f,
      float(rect.width) - (node.padding.left + node.padding.right) * context.content_scale
    );
    const float height = std::max(
      0.f,
      float(rect.height) - (node.padding.top + node.padding.bottom) * context.content_scale
    );
    const float text_scale = text.scale * context.content_scale;
    const auto text_size = measure_text(font, text, width, context.content_scale);
    builder.add_text_scaled(
      *font,
      glm::vec2(left, top + (height - text_size.y) * 0.5f),
      text.text,
      text.color,
      width,
      text_scale
    );
  }

  void emit_node_text_input(
    UiBuilder& builder,
    entt::entity entity,
    UiTextInput& input,
    const UiRect& rect,
    EmitContext& context
  ) {
    const auto* focus = context.world.try_resource<UiFocusState>();
    const bool focused = focus && focus->focused == entity;
    input.focused = focused;
    const auto* font = default_font(context.world);
    const float inset = 8.f * context.content_scale;
    const float left = float(rect.x) + inset;
    const float top = float(rect.y) + 4.f * context.content_scale;
    const float width = std::max(0.f, float(rect.width) - inset * 2.f);
    const float height = std::max(0.f, float(rect.height) - 8.f * context.content_scale);
    builder.add_rounded_rect(
      rect,
      glm::vec4(6.f * context.content_scale),
      0x111822ccu,
      (focused ? 2.f : 1.f) * context.content_scale,
      focused ? 0x4c8bf5ddu : 0xffffff30u
    );
    if (font && font->valid()) {
      const auto display = text_input_display(input);
      const float text_scale = context.content_scale;
      const auto measured = font->measure_text(display, width / text_scale);
      const float text_y = top + (height - std::max(measured.y, font->line_height())) * 0.5f;
      builder.add_text_scaled(
        *font,
        glm::vec2(left, text_y),
        display,
        input.value.empty() ? 0x7f8a9au : 0xffffffffu,
        width,
        text_scale
      );
      if (focused) {
        const size_t cursor = std::min(input.cursor, input.value.size());
        const auto prefix =
          font->measure_text(input.value.substr(0, cursor), width / text_scale);
        const int32_t cursor_x =
          int32_t(std::lround(left + std::min(prefix.x * text_scale, width)));
        const int32_t cursor_top = int32_t(std::lround(text_y));
        const int32_t cursor_height =
          int32_t(std::lround(std::max(1.f, font->line_height() * text_scale)));
        double seconds = 0.0;
        if (const auto* time = context.world.try_resource<Time>(); time) {
          seconds = time->elapsed_seconds;
        }
        if (std::fmod(seconds, 1.0) < 0.55) {
          builder.add_rect(
            UiRect {
              cursor_x,
              cursor_top,
              std::max(1u, uint32_t(std::lround(context.content_scale))),
              uint32_t(std::max(1, cursor_height)),
            },
            0xffffffddu
          );
        }
      }
    }
  }

  void emit_node_scrollbar(
    const UiNode& node,
    const UiScroll& scroll,
    const UiRect& rect,
    std::optional<UiRect> clip,
    EmitContext& context
  ) {
    if (!scroll.show_scrollbar) {
      return;
    }
    const float viewport = std::max(
      0.f,
      float(rect.height) / context.content_scale - node.padding.top - node.padding.bottom
    );
    const float content = scroll.content_height;
    if (content > viewport && viewport > 0.f) {
      UiBuilder bar(node.z_layer);
      if (clip) {
        bar.push_clip(*clip);
      }
      const int32_t track_width = std::max(2, int32_t(4.f * context.content_scale));
      const int32_t track_x =
        rect.x + int32_t(rect.width) - track_width - int32_t(5.f * context.content_scale);
      const int32_t track_y = rect.y + int32_t(node.padding.top * context.content_scale);
      const int32_t track_height = std::max(1, int32_t(viewport * context.content_scale));
      const float thumb_height =
        std::max(20.f * context.content_scale, float(track_height) * viewport / content);
      const float max_offset = std::max(0.0001f, content - viewport);
      const int32_t thumb_y =
        track_y + int32_t((float(track_height) - thumb_height) * (scroll.offset_y / max_offset));
      bar.add_rounded_rect(
        UiRect { track_x, track_y, uint32_t(track_width), uint32_t(track_height) },
        glm::vec4(float(track_width) * 0.5f),
        0xffffff18u
      );
      bar.add_rounded_rect(
        UiRect { track_x, thumb_y, uint32_t(track_width), uint32_t(std::max(1.f, thumb_height)) },
        glm::vec4(float(track_width) * 0.5f),
        0xffffff66u
      );
      bar.submit(context.queue);
    }
  }

  void emit_node(entt::entity entity, std::optional<UiRect> clip, EmitContext& context) {
    const auto& node = context.registry.get<UiNode>(entity);
    if (!node.visible) {
      return;
    }
    const auto found = context.layout.find(entity);
    if (found == context.layout.end()) {
      return;
    }
    const auto& rect = found->second.physical;
    if (clip && (clip->width == 0 || clip->height == 0)) {
      return;
    }
    UiBuilder builder(node.z_layer);
    if (clip) {
      builder.push_clip(*clip);
    }
    const auto* style = context.registry.try_get<UiStyle>(entity);
    const glm::vec4 radii = style ? style->corner_radii * context.content_scale : glm::vec4(0.f);
    if (style) {
      emit_node_style(builder, *style, rect, radii, context.content_scale);
    }
    emit_node_images(builder, entity, rect, radii, context);
    if (const auto* text = context.registry.try_get<UiText>(entity); text) {
      emit_node_text(builder, node, *text, rect, context);
    }
    if (auto* input = context.registry.try_get<UiTextInput>(entity); input) {
      emit_node_text_input(builder, entity, *input, rect, context);
    }
    builder.submit(context.queue);

    const auto* interaction = context.registry.try_get<UiInteraction>(entity);
    const auto* text_input = context.registry.try_get<UiTextInput>(entity);
    if ((interaction || text_input) && rect.width > 0 && rect.height > 0) {
      context.hits.submit(
        UiHitRegion {
          .id = static_cast<uint64_t>(entt::to_integral(entity)),
          .z_layer = node.z_layer,
          .bounds = rect,
          .corner_radii = radii,
          .clip = clip.value_or(UiRect {}),
          .opaque_to_pointer = interaction ? interaction->block_pointer : true,
        }
      );
    }

    std::optional<UiRect> child_clip = clip;
    if (node.clip_children || context.registry.try_get<UiScroll>(entity)) {
      UiRect node_clip = rect;
      if (clip) {
        node_clip = intersect_rect(*clip, rect);
      }
      if (node_clip.width == 0 || node_clip.height == 0) {
        return;
      }
      child_clip = node_clip;
    }
    const auto child_it = context.tree.children.find(entity);
    if (child_it == context.tree.children.end()) {
      return;
    }
    for (const auto child : child_it->second) {
      emit_node(child, child_clip, context);
    }

    if (const auto* scroll = context.registry.try_get<UiScroll>(entity); scroll) {
      emit_node_scrollbar(node, *scroll, rect, clip, context);
    }
  }

  bool node_is_visible(const entt::registry& registry, entt::entity entity) {
    while (entity != entt::null && registry.valid(entity)) {
      if (const auto* node = registry.try_get<UiNode>(entity); node && !node->visible) {
        return false;
      }
      const auto* parent = registry.try_get<Parent>(entity);
      entity = parent ? parent->entity : entt::null;
    }
    return true;
  }

  bool process_scroll(
    World& world,
    entt::registry& registry,
    const std::unordered_map<entt::entity, LayoutData>& layout,
    float content_scale
  ) {
    const auto* input = world.try_resource<Input>();
    if (!input) {
      return false;
    }
    const auto pointer = input->mouse_position() * content_scale;
    bool changed = false;
    for (auto [entity, scroll] : registry.view<UiScroll>().each()) {
      const auto found = layout.find(entity);
      if (found == layout.end() || !node_is_visible(registry, entity)) {
        continue;
      }
      const auto& node = registry.get<UiNode>(entity);
      const auto& rect = found->second.physical;
      if (
        pointer.x < float(rect.x) || pointer.y < float(rect.y)
        || pointer.x > float(rect.x + int32_t(rect.width))
        || pointer.y > float(rect.y + int32_t(rect.height))
      ) {
        continue;
      }
      if (auto* capture = world.try_resource<UiInputCapture>(); capture) {
        capture->want_mouse = true;
      }
      const float viewport =
        std::max(0.f, float(rect.height) / content_scale - node.padding.top - node.padding.bottom);
      const float max_offset = std::max(0.f, scroll.content_height - viewport);
      const float next =
        std::clamp(scroll.offset_y - input->scroll_delta().y * scroll.step, 0.f, max_offset);
      if (next != scroll.offset_y) {
        scroll.offset_y = next;
        changed = true;
      }
    }
    return changed;
  }

  float surface_content_scale(World& world) {
    if (auto* viewport = world.try_resource<UiViewport>(); viewport) {
      if (viewport->content_scale > 0.f) {
        return viewport->content_scale;
      }
    }
    auto* surface = world.try_resource<std::shared_ptr<SurfaceProvider>>();
    if (!surface || !*surface) {
      return 1.f;
    }
    const float scale = (*surface)->content_scale();
    return scale > 0.f ? scale : 1.f;
  }

  Extent2D viewport_extent(World& world) {
    if (auto* viewport = world.try_resource<UiViewport>(); viewport) {
      if (viewport->physical_extent.width > 0 && viewport->physical_extent.height > 0) {
        return viewport->physical_extent;
      }
    }
    if (auto* render = world.try_resource<RenderDevice>(); render) {
      const auto extent = render->get_renderer().get_extent();
      if (extent.width > 0 && extent.height > 0) {
        return extent;
      }
    }
    return Extent2D { 800, 600 };
  }

  void evaluate_text_bindings(World& world, entt::registry& registry) {
    std::vector<std::pair<entt::entity, std::string>> updates;
    for (auto [entity, binding] : registry.view<UiTextBind>().each()) {
      std::string value;
      if (binding.eval) {
        value = binding.eval(static_cast<const World&>(world));
      }
      updates.emplace_back(entity, std::move(value));
    }
    for (auto& [entity, value] : updates) {
      if (!registry.valid(entity)) {
        continue;
      }
      if (auto* text = registry.try_get<UiText>(entity); text) {
        if (text->text != value) {
          text->text = std::move(value);
        }
      } else {
        UiText created;
        created.text = std::move(value);
        registry.emplace<UiText>(entity, std::move(created));
      }
    }
  }

  void update_hit_test_capture(World& world) {
    auto* input = world.try_resource<Input>();
    auto* hits = world.try_resource<UiHitTestQueue>();
    auto* capture = world.try_resource<UiInputCapture>();
    if (!input || !hits || !capture) {
      return;
    }
    const float content_scale = surface_content_scale(world);
    if (hits->hit_test(input->mouse_position() * content_scale).has_value()) {
      capture->want_mouse = true;
    }
  }

  void ensure_font_text(World& world, FontAtlas& font, std::string_view text) {
    if (text.empty()) {
      return;
    }
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return;
    }
    const auto codepoints = decode_utf8(text);
    (void)font.ensure_codepoints(render->resources(), codepoints);
  }

  void ensure_ui_text_codepoints(World& world, entt::registry& registry) {
    auto* default_font = world.try_resource<UiDefaultFont>();
    auto* font_assets = world.try_resource<Assets<FontAtlas>>();
    for (auto [entity, text] : registry.view<UiText>().each()) {
      (void)entity;
      FontAtlas* font = nullptr;
      if (font_assets && text.font_handle.valid()) {
        font = font_assets->get(text.font_handle);
      }
      if (!font && text.font) {
        font = text.font;
      }
      if (!font && default_font) {
        font = &default_font->font;
      }
      if (font) {
        ensure_font_text(world, *font, text.text);
      }
    }
    if (!default_font) {
      return;
    }
    for (auto [entity, input] : registry.view<UiTextInput>().each()) {
      (void)entity;
      ensure_font_text(world, default_font->font, input.value);
      ensure_font_text(world, default_font->font, input.placeholder);
    }
  }

  void append_clipboard_text(
    std::string& value,
    size_t& cursor,
    std::string_view clipboard,
    size_t max_length
  ) {
    for (const uint32_t codepoint : decode_utf8(clipboard)) {
      if (codepoint < 0x20u || codepoint == 0x7Fu) {
        continue;
      }
      const auto encoded = encode_utf8(codepoint);
      if (value.size() + encoded.size() > max_length) {
        continue;
      }
      value.insert(cursor, encoded);
      cursor += encoded.size();
    }
  }

  void process_text_input(
    World& world,
    entt::registry& registry,
    UiHitTestQueue& hits,
    float content_scale
  ) {
    auto* input = world.try_resource<Input>();
    auto* focus = world.try_resource<UiFocusState>();
    if (!input || !focus) {
      return;
    }
    for (auto [entity, text_input] : registry.view<UiTextInput>().each()) {
      (void)entity;
      text_input.focused = false;
      text_input.submitted = false;
    }

    const auto hit = hits.hit_test(input->mouse_position() * content_scale);
    const auto hit_entity =
      hit ? static_cast<entt::entity>(static_cast<uint32_t>(*hit)) : entt::null;
    if (input->just_pressed(MouseButton::Left)) {
      if (hit_entity != entt::null && registry.all_of<UiTextInput>(hit_entity)) {
        focus->focused = hit_entity;
        auto& text_input = registry.get<UiTextInput>(hit_entity);
        text_input.cursor = text_input.value.size();
      } else {
        focus->focused = entt::null;
      }
    }
    if (
      focus->focused != entt::null
      && (!registry.valid(focus->focused) || !node_is_visible(registry, focus->focused))
    ) {
      focus->focused = entt::null;
    }
    if (focus->focused == entt::null || !registry.all_of<UiTextInput>(focus->focused)) {
      focus->focused = entt::null;
      return;
    }

    auto& focused = registry.get<UiTextInput>(focus->focused);
    focused.focused = true;
    focused.cursor = std::min(focused.cursor, focused.value.size());
    if (auto* capture = world.try_resource<UiInputCapture>(); capture) {
      capture->want_keyboard = true;
    }
    const auto modifiers = input->modifiers();
    const bool command = has_modifier(modifiers, KeyModifiers::Ctrl)
      || has_modifier(modifiers, KeyModifiers::Super);
    auto* clipboard = world.try_resource<Clipboard>();
    if (command && input->just_pressed(Key::C)) {
      if (clipboard) {
        clipboard->write(focused.value);
      }
    }
    if (command && input->just_pressed(Key::V)) {
      if (clipboard) {
        append_clipboard_text(focused.value, focused.cursor, clipboard->read(), focused.max_length);
      }
      return;
    }
    if (input->just_pressed(Key::Escape)) {
      focused.focused = false;
      focus->focused = entt::null;
      return;
    }
    if (input->just_pressed(Key::Home)) {
      focused.cursor = 0;
    }
    if (input->just_pressed(Key::End)) {
      focused.cursor = focused.value.size();
    }
    if (input->just_pressed(Key::Left) && focused.cursor > 0) {
      focused.cursor = utf8_prev_boundary(focused.value, focused.cursor);
    }
    if (input->just_pressed(Key::Right) && focused.cursor < focused.value.size()) {
      focused.cursor = utf8_next_boundary(focused.value, focused.cursor);
    }
    if (input->just_pressed(Key::Backspace) && focused.cursor > 0) {
      const size_t previous = utf8_prev_boundary(focused.value, focused.cursor);
      focused.value.erase(previous, focused.cursor - previous);
      focused.cursor = previous;
    }
    if (input->just_pressed(Key::Delete) && focused.cursor < focused.value.size()) {
      const size_t next = utf8_next_boundary(focused.value, focused.cursor);
      focused.value.erase(focused.cursor, next - focused.cursor);
    }
    if (input->just_pressed(Key::Enter)) {
      focused.submitted = true;
    }
    if (!command) {
      for (const uint32_t codepoint : input->text_inputs()) {
        if (codepoint < 0x20u || codepoint == 0x7Fu) {
          continue;
        }
        const auto encoded = encode_utf8(codepoint);
        if (focused.value.size() + encoded.size() > focused.max_length) {
          continue;
        }
        focused.value.insert(focused.cursor, encoded);
        focused.cursor += encoded.size();
      }
    }
  }

  struct PreviousInteraction {
    entt::entity entity = entt::null;
    bool hovered = false;
    bool pressed = false;
  };

  struct PendingUiPointerEvents {
    glm::vec2 position { 0.f };
    std::vector<entt::entity> leaves;
    std::vector<entt::entity> enters;
    std::vector<entt::entity> downs;
    std::vector<entt::entity> ups;
    std::vector<entt::entity> clicks;
  };

  void reset_interactions(
    entt::registry& registry,
    std::vector<PreviousInteraction>& previous
  ) {
    previous.clear();
    for (auto [entity, interaction] : registry.view<UiInteraction>().each()) {
      previous.push_back(
        PreviousInteraction { entity, interaction.hovered, interaction.pressed }
      );
      interaction.hovered = false;
      interaction.pressed = false;
      interaction.just_clicked = false;
    }
  }

  void collect_pointer_events(
    entt::registry& registry,
    const std::vector<PreviousInteraction>& previous,
    glm::vec2 position,
    PendingUiPointerEvents& events
  ) {
    events.position = position;
    for (const auto& old : previous) {
      const auto* current = registry.try_get<UiInteraction>(old.entity);
      if (!current) {
        continue;
      }
      if (old.hovered && !current->hovered) {
        events.leaves.push_back(old.entity);
      }
      if (!old.hovered && current->hovered) {
        events.enters.push_back(old.entity);
      }
      if (!old.pressed && current->pressed) {
        events.downs.push_back(old.entity);
      }
      if (old.pressed && !current->pressed) {
        events.ups.push_back(old.entity);
      }
      if (current->just_clicked) {
        events.clicks.push_back(old.entity);
      }
    }
  }

  void update_interactions(
    World& world,
    entt::registry& registry,
    UiHitTestQueue& hits,
    float content_scale,
    PendingUiPointerEvents& events
  ) {
    std::vector<PreviousInteraction> previous;
    reset_interactions(registry, previous);
    const auto* input = world.try_resource<Input>();
    const glm::vec2 pointer_position = input ? input->mouse_position() : glm::vec2(0.f);
    if (input) {
      const auto hit = hits.hit_test(pointer_position * content_scale);
      if (hit) {
        const auto entity = static_cast<entt::entity>(static_cast<uint32_t>(*hit));
        if (registry.valid(entity)) {
          if (auto* interaction = registry.try_get<UiInteraction>(entity); interaction) {
            interaction->hovered = true;
            interaction->pressed = input->pressed(MouseButton::Left);
            interaction->just_clicked =
              input->just_pressed(MouseButton::Left) || input->just_released(MouseButton::Left);
            if (interaction->block_pointer) {
              if (auto* capture = world.try_resource<UiInputCapture>(); capture) {
                capture->want_mouse = true;
              }
            }
          }
        }
      }
    }
    collect_pointer_events(registry, previous, pointer_position, events);
  }

  void dispatch_ui_pointer_events(World& world, const PendingUiPointerEvents& events) {
    const PointerHit hit { .screen_position = events.position };
    const auto dispatch = [&](const std::vector<entt::entity>& entities, auto make_event) {
      for (const auto entity : entities) {
        if (world.valid(entity)) {
          world.trigger_bubbling(entity, make_event(hit));
        }
      }
    };
    dispatch(events.leaves, [](const PointerHit& value) { return PointerLeave { value }; });
    dispatch(events.enters, [](const PointerHit& value) { return PointerEnter { value }; });
    dispatch(events.downs, [](const PointerHit& value) {
      return PointerDown { MouseButton::Left, value };
    });
    dispatch(events.ups, [](const PointerHit& value) {
      return PointerUp { MouseButton::Left, value };
    });
    dispatch(events.clicks, [](const PointerHit& value) {
      return PointerClick { MouseButton::Left, value };
    });
  }
} // namespace

void update_ui_tree(World& world) {
  auto& registry = world.registry();
  evaluate_text_bindings(world, registry);
  if (registry.view<UiNode>().empty()) {
    PendingUiPointerEvents events;
    std::vector<PreviousInteraction> previous;
    reset_interactions(registry, previous);
    const auto* input = world.try_resource<Input>();
    const glm::vec2 pointer_position = input ? input->mouse_position() : glm::vec2(0.f);
    collect_pointer_events(registry, previous, pointer_position, events);
    dispatch_ui_pointer_events(world, events);
    world.ensure_resource<UiFocusState>().focused = entt::null;
    return;
  }
  if (!world.has_resource<UiDefaultFont>()) {
    if (auto* render = world.try_resource<RenderDevice>(); render) {
      if (auto font = FontAtlas::create_builtin_bitmap(render->resources(), 1); font) {
        world.insert_resource<UiDefaultFont>(UiDefaultFont { std::move(*font) });
      }
    }
  }
  world.ensure_resource<UiFocusState>();
  world.ensure_resource<Clipboard>();
  ensure_ui_text_codepoints(world, registry);
  auto& queue = world.ensure_resource<UiDrawQueue>();
  auto& hits = world.ensure_resource<UiHitTestQueue>();
  auto& capture = world.ensure_resource<UiInputCapture>();
  (void)capture;

  const float content_scale = surface_content_scale(world);
  const auto extent = viewport_extent(world);
  const float viewport_width = float(extent.width) / content_scale;
  const float viewport_height = float(extent.height) / content_scale;
  const auto tree = build_tree(registry);
  std::unordered_map<entt::entity, LayoutData> layout;
  std::unordered_set<entt::entity> visiting;
  for (const auto root : tree.roots) {
    measure_node(world, registry, root, tree, layout, visiting, content_scale);
  }
  const auto arrange_roots = [&] {
    visiting.clear();
    for (const auto root : tree.roots) {
      const auto& node = registry.get<UiNode>(root);
      const auto measured = layout[root].measured;
      arrange_node(
        registry,
        root,
        compute_root_rect(node, measured, viewport_width, viewport_height),
        tree,
        layout,
        content_scale,
        visiting
      );
    }
  };
  arrange_roots();
  if (process_scroll(world, registry, layout, content_scale)) {
    arrange_roots();
  }
  // Hidden nodes still receive a computed rect for debugging/readback, but do
  // not emit draws or hit regions. Their children are arranged by arrange_node.
  for (auto [entity, node] : registry.view<UiNode>().each()) {
    (void)node;
    if (const auto found = layout.find(entity); found != layout.end()) {
      registry.emplace_or_replace<UiComputedRect>(
        entity,
        UiComputedRect { found->second.physical }
      );
    }
  }

  EmitContext context { world, registry, tree, layout, content_scale, queue, hits };
  for (const auto root : tree.roots) {
    emit_node(root, std::nullopt, context);
  }
  process_text_input(world, registry, hits, content_scale);
  PendingUiPointerEvents events;
  update_interactions(world, registry, hits, content_scale, events);
  dispatch_ui_pointer_events(world, events);
}


namespace detail {
  void install_ui_tree_systems(App& app) {
    World& world = app.world();
    world.ensure_resource<UiViewport>();
    world.ensure_resource<UiDrawQueue>();
    world.ensure_resource<UiHitTestQueue>();
    world.ensure_resource<UiInputCapture>();
    world.ensure_resource<UiFocusState>();

    app.add_system(Stage::First, [](World& target) {
      target.resource<UiDrawQueue>().clear();
      target.resource<UiHitTestQueue>().clear();
      if (auto* capture = target.try_resource<UiInputCapture>(); capture) {
        capture->want_mouse = false;
        const auto* focus = target.try_resource<UiFocusState>();
        capture->want_keyboard = focus && focus->focused != entt::null;
      }
    });
    app.add_system(Stage::PostUpdate, [](World& target) {
      update_ui_tree(target);
      update_hit_test_capture(target);
    });
  }
} // namespace detail

std::string_view UiTreePlugin::name() const {
  return "ui_tree";
}

std::vector<PluginId> UiTreePlugin::requires_plugins() const {
  return { plugin_id<InputPlugin>() };
}

hierro::Status UiTreePlugin::build(App& app) {
  detail::install_ui_tree_systems(app);
  return hierro::Ok();
}

} // namespace hierro

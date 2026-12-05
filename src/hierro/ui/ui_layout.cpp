#include "hierro/ui/ui_layout.hpp"
#include <algorithm>
#include <cmath>

namespace hierro {
namespace {
  struct Extent {
    float width = 0.f;
    float height = 0.f;
  };

  Extent measure(const UiLayoutNode& node) {
    Extent content;
    if (node.dir == UiLayoutDir::Row) {
      float width = 0.f;
      float height = 0.f;
      for (const auto& child : node.children) {
        const auto child_extent = measure(child);
        width += child_extent.width;
        height = std::max(height, child_extent.height);
      }
      content.width =
        width + node.gap * float(node.children.size() > 0 ? node.children.size() - 1 : 0);
      content.height = height;
    } else if (node.dir == UiLayoutDir::Column) {
      float width = 0.f;
      float height = 0.f;
      for (const auto& child : node.children) {
        const auto child_extent = measure(child);
        width = std::max(width, child_extent.width);
        height += child_extent.height;
      }
      content.width = width;
      content.height =
        height + node.gap * float(node.children.size() > 0 ? node.children.size() - 1 : 0);
    } else {
      for (const auto& child : node.children) {
        const auto child_extent = measure(child);
        content.width = std::max(content.width, child_extent.width);
        content.height = std::max(content.height, child_extent.height);
      }
    }
    content.width += node.padding.left + node.padding.right;
    content.height += node.padding.top + node.padding.bottom;

    const auto resolved = [](const UiSize& size, float intrinsic) {
      if (size.px > 0.f) {
        return size.px;
      }
      if (size.flex > 0.f) {
        return 0.f;
      }
      return intrinsic;
    };
    return Extent {
      resolved(node.width, content.width),
      resolved(node.height, content.height),
    };
  }

  int32_t pixel(float value) {
    return static_cast<int32_t>(std::lround(value));
  }

  UiRect rect_from(float x, float y, float width, float height) {
    return UiRect {
      pixel(x),
      pixel(y),
      static_cast<uint32_t>(std::max(0, pixel(width))),
      static_cast<uint32_t>(std::max(0, pixel(height))),
    };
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

  void
  layout_node(const UiLayoutNode& node, UiRect rect, std::unordered_map<uint64_t, UiRect>& out) {
    if (node.id != 0) {
      out[node.id] = rect;
    }
    const float content_x = float(rect.x) + node.padding.left;
    const float content_y = float(rect.y) + node.padding.top;
    const float content_width =
      std::max(0.f, float(rect.width) - node.padding.left - node.padding.right);
    const float content_height =
      std::max(0.f, float(rect.height) - node.padding.top - node.padding.bottom);

    if (node.dir == UiLayoutDir::Stack) {
      for (const auto& child : node.children) {
        const auto intrinsic = measure(child);
        const float width = child.width.px > 0.f
          ? child.width.px
          : (child.width.flex > 0.f || child.width.auto_size ? content_width : intrinsic.width);
        const float height = child.height.px > 0.f
          ? child.height.px
          : (child.height.flex > 0.f || child.height.auto_size ? content_height : intrinsic.height);
        const float x = cross_position(node.align, content_x, content_width, width);
        const float y = cross_position(node.align, content_y, content_height, height);
        layout_node(child, rect_from(x, y, width, height), out);
      }
      return;
    }

    const bool row = node.dir == UiLayoutDir::Row;
    const float main_extent = row ? content_width : content_height;
    const float cross_extent = row ? content_height : content_width;
    const float gap = node.gap;
    float fixed_main = 0.f;
    float flex_total = 0.f;
    for (const auto& child : node.children) {
      const auto intrinsic = measure(child);
      const auto& main_size = row ? child.width : child.height;
      if (main_size.flex > 0.f) {
        flex_total += main_size.flex;
      } else {
        fixed_main +=
          main_size.px > 0.f ? main_size.px : (row ? intrinsic.width : intrinsic.height);
      }
    }
    fixed_main += gap * float(node.children.size() > 0 ? node.children.size() - 1 : 0);
    const float flex_space = std::max(0.f, main_extent - fixed_main);

    float cursor = row ? content_x : content_y;
    for (const auto& child : node.children) {
      const auto intrinsic = measure(child);
      const auto& main_size = row ? child.width : child.height;
      float main = main_size.px;
      if (main_size.flex > 0.f) {
        main = flex_total > 0.f ? flex_space * main_size.flex / flex_total : 0.f;
      } else if (main <= 0.f) {
        main = row ? intrinsic.width : intrinsic.height;
      }
      const auto& cross_size = row ? child.height : child.width;
      float cross = cross_size.px;
      if (cross <= 0.f) {
        cross = node.align == UiAlign::Stretch ? cross_extent
                                               : (row ? intrinsic.height : intrinsic.width);
      }
      if (node.align == UiAlign::Stretch) {
        cross = cross_extent;
      }
      const float cross_start = row ? content_y : content_x;
      const float cross_offset = cross_position(node.align, 0.f, cross_extent, cross);
      const UiRect child_rect = row ? rect_from(cursor, cross_start + cross_offset, main, cross)
                                    : rect_from(cross_start + cross_offset, cursor, cross, main);
      layout_node(child, child_rect, out);
      cursor += main + gap;
    }
  }
} // namespace

std::unordered_map<uint64_t, UiRect> solve_ui_layout(const UiLayoutNode& root, UiRect viewport) {
  std::unordered_map<uint64_t, UiRect> result;
  const float root_width = root.width.px > 0.f ? root.width.px : float(viewport.width);
  const float root_height = root.height.px > 0.f ? root.height.px : float(viewport.height);
  layout_node(
    root,
    rect_from(float(viewport.x), float(viewport.y), root_width, root_height),
    result
  );
  return result;
}

} // namespace hierro

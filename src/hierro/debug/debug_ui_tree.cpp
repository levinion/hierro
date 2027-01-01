#include "hierro/debug/debug_ui_tree.hpp"
#include "hierro/core/spatial/hierarchy.hpp"
#include "hierro/core/input/input.hpp"
#include "hierro/core/input/surface_provider.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/render/rhi/render_graph.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/ui/ui_components.hpp"
#include "hierro/ui/ui_draw_list.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hierro {
namespace {
  constexpr float kPanelWidth = 400.f;
  constexpr float kPanelHeight = 540.f;
  constexpr float kPanelHeaderHeight = 34.f;
  constexpr float kPanelPadding = 12.f;
  constexpr float kPanelContentGap = 6.f;
  constexpr float kPanelButtonSize = 26.f;
  constexpr float kRowHeight = 24.f;
  constexpr float kButtonHeight = 26.f;
  constexpr float kComboHeight = 26.f;
  constexpr float kCompactRowHeight = 20.f;
  constexpr float kTrackHeight = 10.f;
  constexpr float kSectionIndent = 12.f;
  constexpr float kPopupItemHeight = 24.f;
  constexpr float kPopupPadding = 4.f;
  constexpr float kPopupMaxHeight = 240.f;
  constexpr int32_t kPopupZLift = 20;

  enum class NodeRole : uint64_t {
    Panel = 1,
    Header,
    Title,
    CollapseButton,
    CloseButton,
    Content,
    Text,
    MutedText,
    Separator,
    Checkbox,
    CheckboxBox,
    CheckboxMark,
    CheckboxLabel,
    Button,
    SliderFloat,
    SliderInt,
    SliderHeader,
    SliderLabel,
    SliderValue,
    SliderTrack,
    SliderFill,
    DragFloat,
    DragHeader,
    DragLabel,
    DragValue,
    DragTrack,
    DragFill,
    Combo,
    ComboLabel,
    ComboValue,
    ComboArrow,
    PopupRoot,
    PopupItem,
    CollapseHeader,
    SectionArrow,
    SectionLabel,
    SectionBody,
    ProgressBar,
    ProgressLabel,
    ProgressTrack,
    ProgressFill,
    GraphImage,
  };

  uint64_t role_tag(NodeRole role) {
    return static_cast<uint64_t>(role);
  }

  uint64_t hash_text(std::string_view text, uint64_t seed) {
    for (const unsigned char byte : text) {
      seed ^= uint64_t(byte);
      seed *= 1099511628211ull;
    }
    return seed;
  }

  uint64_t mix_bits(uint64_t value) {
    value ^= value >> 30;
    value *= 0xbf58476d1ce4e5b9ull;
    value ^= value >> 27;
    value *= 0x94d049bb133111ebull;
    value ^= value >> 31;
    return value;
  }

  uint64_t derive_key(uint64_t base, uint64_t tag) {
    return mix_bits(base ^ (tag + 0x9e3779b97f4a7c15ull + (base << 6) + (base >> 2)));
  }

  uint64_t derive_key(uint64_t base, NodeRole role) {
    return derive_key(base, role_tag(role));
  }

  bool rect_contains(const UiRect& rect, glm::vec2 point) {
    if (rect.width == 0 || rect.height == 0) {
      return false;
    }
    const float left = float(rect.x);
    const float top = float(rect.y);
    const float right = left + float(rect.width);
    const float bottom = top + float(rect.height);
    return point.x >= left && point.x <= right && point.y >= top && point.y <= bottom;
  }

  UiRect physical_rect(float x, float y, float width, float height, float scale) {
    const auto pixel = [scale](float value) {
      return static_cast<int32_t>(std::lround(value * scale));
    };
    return UiRect {
      pixel(x),
      pixel(y),
      static_cast<uint32_t>(std::max(0, pixel(width))),
      static_cast<uint32_t>(std::max(0, pixel(height))),
    };
  }

  float surface_content_scale(World& world) {
    auto* surface = world.try_resource<std::shared_ptr<SurfaceProvider>>();
    if (!surface || !*surface) {
      return 1.f;
    }
    const float scale = (*surface)->content_scale();
    return scale > 0.f ? scale : 1.f;
  }

  glm::vec2 viewport_logical(World& world, float content_scale) {
    if (auto* render = world.try_resource<RenderDevice>(); render) {
      const auto extent = render->get_renderer().get_extent();
      if (extent.width > 0 && extent.height > 0) {
        return glm::vec2(float(extent.width), float(extent.height)) / content_scale;
      }
    }
    return glm::vec2(800.f, 600.f);
  }

  struct PreviousState {
    bool has_rect = false;
    UiRect rect {};
    bool has_interaction = false;
    UiInteraction interaction {};
  };

  struct PopupGeometry {
    bool valid = false;
    uint64_t combo_id = 0;
    glm::vec2 position { 0.f };
    glm::vec2 size { 0.f };
    UiRect physical {};

    bool contains(glm::vec2 point) const {
      return this->valid && rect_contains(this->physical, point);
    }
  };

  struct NodeRef {
    entt::entity entity = entt::null;
    uint64_t generation = 0;
  };

  struct Scope {
    uint64_t path = 0;
    entt::entity restore_container = entt::null;
    float restore_width = 0.f;
    entt::entity section_parent = entt::null;
    float section_parent_width = 0.f;
    entt::entity section_body = entt::null;
  };
} // namespace

struct DebugUiTree::Impl {
  DebugUiTree* owner_ = nullptr;
  World* world_ = nullptr;
  Input* input_ = nullptr;
  float content_scale_ = 1.f;
  glm::vec2 pointer_logical_ { 0.f };
  glm::vec2 pointer_physical_ { 0.f };
  glm::vec2 viewport_ { 800.f, 600.f };

  uint64_t generation_ = 0;
  int32_t node_layer_ = ui_layer::kDebug;
  entt::entity current_container_ = entt::null;
  float current_available_width_ = 0.f;
  std::vector<Scope> scopes_;
  std::unordered_map<uint64_t, uint64_t> key_occurrences_;
  std::unordered_map<uint64_t, NodeRef> nodes_;
  std::unordered_map<uint64_t, bool> section_open_;

  glm::vec2 panel_pos_ { 16.f, 16.f };
  bool panel_collapsed_ = false;
  bool dragging_panel_ = false;
  glm::vec2 drag_offset_ { 0.f };
  float content_scroll_y_ = 0.f;

  uint64_t active_drag_id_ = 0;
  bool active_drag_seen_ = false;

  uint64_t open_combo_id_ = 0;
  bool open_combo_seen_ = false;
  float popup_scroll_ = 0.f;
  PopupGeometry previous_popup_;
  PopupGeometry active_popup_;
  bool popup_consumed_ = false;

  uint64_t panel_key() const {
    return hash_text("Hierro Debug", 1469598103934665603ull);
  }

  uint64_t current_path() const {
    return this->scopes_.empty() ? this->panel_key() : this->scopes_.back().path;
  }

  uint64_t make_id(std::string_view label, NodeRole role) {
    uint64_t base = hash_text(label, this->current_path());
    base = derive_key(base, role);
    const uint64_t occurrence = this->key_occurrences_[base]++;
    if (occurrence == 0) {
      return base;
    }
    return derive_key(base, occurrence + 1000003ull);
  }

  entt::entity existing_entity(uint64_t key) const {
    const auto found = this->nodes_.find(key);
    if (found == this->nodes_.end() || !this->world_->valid(found->second.entity)) {
      return entt::null;
    }
    return found->second.entity;
  }

  PreviousState previous_state(uint64_t key) const {
    PreviousState state;
    const auto entity = this->existing_entity(key);
    if (entity == entt::null) {
      return state;
    }
    const auto& registry = this->world_->registry();
    if (const auto* rect = registry.try_get<UiComputedRect>(entity); rect) {
      state.has_rect = true;
      state.rect = rect->physical;
    }
    if (const auto* interaction = registry.try_get<UiInteraction>(entity); interaction) {
      state.has_interaction = true;
      state.interaction = *interaction;
    }
    return state;
  }

  bool pointer_inside(const UiRect& rect) const {
    return rect_contains(rect, this->pointer_physical_);
  }

  bool popup_blocks_pointer() const {
    if (this->popup_consumed_) {
      return true;
    }
    return this->open_combo_id_ != 0 && this->previous_popup_.valid
      && this->previous_popup_.combo_id == this->open_combo_id_
      && this->previous_popup_.contains(this->pointer_physical_);
  }

  bool hovered(const PreviousState& previous) const {
    if (!previous.has_rect || this->popup_blocks_pointer()) {
      return false;
    }
    return this->pointer_inside(previous.rect);
  }

  bool released_over(const PreviousState& previous) const {
    if (!this->input_ || !previous.has_rect || this->popup_blocks_pointer()) {
      return false;
    }
    return this->input_->just_released(MouseButton::Left) && this->pointer_inside(previous.rect);
  }

  entt::entity add_node(uint64_t key, entt::entity parent, UiNode node) {
    auto& registry = this->world_->registry();
    entt::entity entity = entt::null;
    auto found = this->nodes_.find(key);
    if (found == this->nodes_.end() || !this->world_->valid(found->second.entity)) {
      entity = this->world_->spawn();
      this->nodes_[key] = NodeRef { entity, this->generation_ };
    } else {
      entity = found->second.entity;
      found->second.generation = this->generation_;
    }
    registry.remove<UiNode>(entity);
    registry.remove<UiStyle>(entity);
    registry.remove<UiText>(entity);
    registry.remove<UiGraphImage>(entity);
    registry.remove<UiInteraction>(entity);
    registry.remove<UiScroll>(entity);
    node.z_layer = this->node_layer_;
    registry.emplace_or_replace<UiNode>(entity, node);
    this->world_->set_parent(entity, parent);
    return entity;
  }

  void add_style(entt::entity entity, UiStyle style) {
    this->world_->registry().emplace_or_replace<UiStyle>(entity, std::move(style));
  }

  void add_text(
    entt::entity entity,
    std::string_view text,
    uint32_t color = 0xffffffffu,
    float scale = 1.f
  ) {
    UiText component;
    component.text = std::string(text);
    component.color = color;
    component.scale = scale;
    this->world_->registry().emplace_or_replace<UiText>(entity, std::move(component));
  }

  void add_interaction(entt::entity entity, bool block_pointer = true) {
    UiInteraction interaction;
    interaction.block_pointer = block_pointer;
    this->world_->registry().emplace_or_replace<UiInteraction>(entity, interaction);
  }

  void add_scroll(entt::entity entity, UiScroll scroll) {
    this->world_->registry().emplace_or_replace<UiScroll>(entity, scroll);
  }

  void capture_mouse() const {
    if (auto* capture = this->world_->try_resource<UiInputCapture>(); capture) {
      capture->want_mouse = true;
    }
  }

  void begin_frame(DebugUiTree& owner, World& world) {
    this->owner_ = &owner;
    this->world_ = &world;
    this->input_ = world.try_resource<Input>();
    this->content_scale_ = surface_content_scale(world);
    this->pointer_logical_ = this->input_ ? this->input_->mouse_position() : glm::vec2 { 0.f };
    this->pointer_physical_ = this->pointer_logical_ * this->content_scale_;
    this->viewport_ = viewport_logical(world, this->content_scale_);
    ++this->generation_;
    this->node_layer_ = ui_layer::kDebug;
    this->scopes_.clear();
    this->key_occurrences_.clear();
    this->previous_popup_ = this->active_popup_;
    this->active_popup_ = {};
    this->open_combo_seen_ = false;
    this->active_drag_seen_ = false;
    this->popup_consumed_ = this->open_combo_id_ != 0 && this->previous_popup_.valid
      && this->previous_popup_.combo_id == this->open_combo_id_
      && this->previous_popup_.contains(this->pointer_physical_);
  }

  void end_frame() {
    if (this->open_combo_id_ != 0 && !this->open_combo_seen_) {
      this->open_combo_id_ = 0;
      this->popup_scroll_ = 0.f;
      this->active_popup_ = {};
    }
    if (this->active_drag_id_ != 0 && !this->active_drag_seen_) {
      this->active_drag_id_ = 0;
    }
    for (auto it = this->nodes_.begin(); it != this->nodes_.end();) {
      if (it->second.generation != this->generation_) {
        if (this->world_->valid(it->second.entity)) {
          this->world_->set_parent(it->second.entity, entt::null);
          this->world_->despawn(it->second.entity);
        }
        it = this->nodes_.erase(it);
      } else {
        ++it;
      }
    }
    this->scopes_.clear();
    this->current_container_ = entt::null;
  }

  void clear(World& world) {
    for (const auto& entry : this->nodes_) {
      if (world.valid(entry.second.entity)) {
        world.set_parent(entry.second.entity, entt::null);
        world.despawn(entry.second.entity);
      }
    }
    this->nodes_.clear();
    this->key_occurrences_.clear();
    this->scopes_.clear();
    this->current_container_ = entt::null;
    this->current_available_width_ = 0.f;
    this->content_scroll_y_ = 0.f;
    this->active_drag_id_ = 0;
    this->active_drag_seen_ = false;
    this->open_combo_id_ = 0;
    this->open_combo_seen_ = false;
    this->popup_scroll_ = 0.f;
    this->previous_popup_ = {};
    this->active_popup_ = {};
    this->popup_consumed_ = false;
    this->dragging_panel_ = false;
  }

  void push_id(std::string_view id) {
    Scope scope;
    scope.path = hash_text(id, this->current_path());
    scope.restore_container = this->current_container_;
    scope.restore_width = this->current_available_width_;
    this->scopes_.push_back(scope);
  }

  void pop_id() {
    if (this->scopes_.size() <= 1) {
      return;
    }
    const Scope scope = this->scopes_.back();
    this->scopes_.pop_back();
    this->current_container_ = scope.restore_container;
    this->current_available_width_ = scope.restore_width;
  }

  void text(std::string_view str) {
    if (this->current_container_ == entt::null) {
      return;
    }
    const uint64_t key = this->make_id({}, NodeRole::Text);
    UiNode node;
    node.width = UiSize::fixed(this->current_available_width_);
    node.height = UiSize::fit();
    const auto entity = this->add_node(key, this->current_container_, node);
    this->add_text(entity, str, 0xffffffffu);
  }

  void text_muted(std::string_view str) {
    if (this->current_container_ == entt::null) {
      return;
    }
    const uint64_t key = this->make_id({}, NodeRole::MutedText);
    UiNode node;
    node.width = UiSize::fixed(this->current_available_width_);
    node.height = UiSize::fit();
    const auto entity = this->add_node(key, this->current_container_, node);
    this->add_text(entity, str, 0x9aa7b8ffu);
  }

  void separator() {
    if (this->current_container_ == entt::null) {
      return;
    }
    const uint64_t key = this->make_id({}, NodeRole::Separator);
    UiNode node;
    node.width = UiSize::fixed(this->current_available_width_);
    node.height = UiSize::fixed(1.f);
    const auto entity = this->add_node(key, this->current_container_, node);
    this->add_style(entity, UiStyle::solid(0xffffff22u, 0.f));
  }

  bool checkbox(std::string_view label, bool& value) {
    if (this->current_container_ == entt::null) {
      return false;
    }
    const uint64_t key = this->make_id(label, NodeRole::Checkbox);
    const auto previous = this->previous_state(key);
    bool changed = false;
    if (this->released_over(previous)) {
      value = !value;
      changed = true;
    }
    const bool is_hovered = this->hovered(previous);
    UiNode row;
    row.dir = UiLayoutDir::Row;
    row.align = UiAlign::Center;
    row.gap = 8.f;
    row.width = UiSize::fixed(this->current_available_width_);
    row.height = UiSize::fixed(kRowHeight);
    const auto row_entity = this->add_node(key, this->current_container_, row);
    this->add_style(row_entity, UiStyle::solid(is_hovered ? 0xffffff0au : 0u, 4.f));
    this->add_interaction(row_entity);

    UiNode box;
    box.dir = UiLayoutDir::Stack;
    box.align = UiAlign::Center;
    box.width = UiSize::fixed(18.f);
    box.height = UiSize::fixed(18.f);
    const auto box_entity = this->add_node(
      derive_key(key, NodeRole::CheckboxBox),
      row_entity,
      box
    );
    UiStyle box_style = UiStyle::solid(value ? 0x4c8bf5ffu : 0x24303fccu, 4.f);
    box_style.border_width = 1.f;
    box_style.border_color = 0xffffff44u;
    this->add_style(box_entity, box_style);
    if (value) {
      UiNode mark;
      mark.width = UiSize::fixed(8.f);
      mark.height = UiSize::fixed(8.f);
      const auto mark_entity = this->add_node(
        derive_key(key, NodeRole::CheckboxMark),
        box_entity,
        mark
      );
      this->add_style(mark_entity, UiStyle::solid(0xffffffffu, 2.f));
    }

    UiNode label_node;
    label_node.width = UiSize::fixed(std::max(0.f, this->current_available_width_ - 26.f));
    label_node.height = UiSize::fixed(kRowHeight);
    const auto label_entity = this->add_node(
      derive_key(key, NodeRole::CheckboxLabel),
      row_entity,
      label_node
    );
    this->add_text(label_entity, label, 0xffffffffu);
    return changed;
  }

  bool button(std::string_view label) {
    if (this->current_container_ == entt::null) {
      return false;
    }
    const uint64_t key = this->make_id(label, NodeRole::Button);
    const auto previous = this->previous_state(key);
    const bool clicked = this->released_over(previous);
    const bool is_hovered = this->hovered(previous);
    UiNode node;
    node.width = UiSize::fixed(this->current_available_width_);
    node.height = UiSize::fixed(kButtonHeight);
    node.padding = UiEdges { 10.f, 0.f, 10.f, 0.f };
    const auto entity = this->add_node(key, this->current_container_, node);
    UiStyle style = UiStyle::solid(is_hovered ? 0x3b5f8affu : 0x2a3b50eeu, 6.f);
    style.border_width = 1.f;
    style.border_color = 0xffffff44u;
    this->add_style(entity, style);
    this->add_text(entity, label, 0xffffffffu);
    this->add_interaction(entity);
    return clicked;
  }

  void draw_track_widget(
    uint64_t key,
    std::string_view label,
    const std::string& value_text,
    float fraction,
    bool is_hovered,
    bool active,
    NodeRole header_role,
    NodeRole label_role,
    NodeRole value_role,
    NodeRole track_role,
    NodeRole fill_role
  ) {
    UiNode container;
    container.dir = UiLayoutDir::Column;
    container.align = UiAlign::Stretch;
    container.gap = 3.f;
    container.width = UiSize::fixed(this->current_available_width_);
    container.height = UiSize::fit();
    const auto entity = this->add_node(key, this->current_container_, container);
    this->add_interaction(entity);

    UiNode header;
    header.dir = UiLayoutDir::Row;
    header.align = UiAlign::Center;
    header.gap = 6.f;
    header.width = UiSize::fixed(this->current_available_width_);
    header.height = UiSize::fixed(kCompactRowHeight);
    const auto header_entity = this->add_node(derive_key(key, header_role), entity, header);

    UiNode label_node;
    label_node.width = UiSize::grow(1.f);
    label_node.height = UiSize::fixed(kCompactRowHeight);
    const auto label_entity = this->add_node(derive_key(key, label_role), header_entity, label_node);
    this->add_text(label_entity, label, 0xdce7f5ffu);

    UiNode value_node;
    value_node.width = UiSize::fixed(90.f);
    value_node.height = UiSize::fixed(kCompactRowHeight);
    const auto value_entity = this->add_node(derive_key(key, value_role), header_entity, value_node);
    this->add_text(value_entity, value_text, 0xffffffffu);

    UiNode track;
    track.dir = UiLayoutDir::Row;
    track.align = UiAlign::Center;
    track.width = UiSize::fixed(this->current_available_width_);
    track.height = UiSize::fixed(kTrackHeight);
    const auto track_entity = this->add_node(derive_key(key, track_role), entity, track);
    this->add_style(
      track_entity,
      UiStyle::solid((is_hovered || active) ? 0xffffff30u : 0xffffff20u, kTrackHeight * 0.5f)
    );
    if (fraction > 0.0001f) {
      UiNode fill;
      fill.width = UiSize::fixed(this->current_available_width_ * fraction);
      fill.height = UiSize::fixed(kTrackHeight);
      const auto fill_entity = this->add_node(derive_key(key, fill_role), track_entity, fill);
      this->add_style(fill_entity, UiStyle::solid(0x4c8bf5ffu, kTrackHeight * 0.5f));
    }
  }

  bool slider_float_impl(
    uint64_t key,
    std::string_view label,
    float& value,
    float min_v,
    float max_v,
    std::string_view fmt
  ) {
    if (this->current_container_ == entt::null) {
      return false;
    }
    const auto previous = this->previous_state(key);
    bool changed = false;
    if (this->input_) {
      const bool over = previous.has_rect && !this->popup_blocks_pointer()
        && this->pointer_inside(previous.rect);
      if (over && this->input_->just_pressed(MouseButton::Left)) {
        this->active_drag_id_ = key;
      }
      if (this->active_drag_id_ == key) {
        this->active_drag_seen_ = true;
        if (this->input_->pressed(MouseButton::Left)) {
          this->capture_mouse();
          if (previous.has_rect && previous.rect.width > 0) {
            const float left = float(previous.rect.x);
            const float width = float(previous.rect.width);
            const float fraction = std::clamp(
              (this->pointer_physical_.x - left) / width,
              0.f,
              1.f
            );
            const float next = min_v + (max_v - min_v) * fraction;
            changed = next != value;
            value = next;
          }
        } else {
          this->active_drag_id_ = 0;
        }
      }
    }
    const float fraction = max_v > min_v
      ? std::clamp((value - min_v) / (max_v - min_v), 0.f, 1.f)
      : 0.f;
    char number[96];
    std::snprintf(number, sizeof(number), std::string(fmt).c_str(), double(value));
    this->draw_track_widget(
      key,
      label,
      std::string(number),
      fraction,
      this->hovered(previous),
      this->active_drag_id_ == key,
      NodeRole::SliderHeader,
      NodeRole::SliderLabel,
      NodeRole::SliderValue,
      NodeRole::SliderTrack,
      NodeRole::SliderFill
    );
    return changed;
  }

  bool slider_float(
    std::string_view label,
    float& value,
    float min_v,
    float max_v,
    std::string_view fmt
  ) {
    if (this->current_container_ == entt::null) {
      return false;
    }
    const uint64_t key = this->make_id(label, NodeRole::SliderFloat);
    return this->slider_float_impl(key, label, value, min_v, max_v, fmt);
  }

  bool slider_int(std::string_view label, int& value, int min_v, int max_v) {
    if (this->current_container_ == entt::null) {
      return false;
    }
    const uint64_t key = this->make_id(label, NodeRole::SliderInt);
    float as_float = float(value);
    const bool changed =
      this->slider_float_impl(key, label, as_float, float(min_v), float(max_v), "%.0f");
    const int next = std::clamp(int(std::lround(as_float)), min_v, max_v);
    const bool value_changed = next != value;
    value = next;
    return changed && value_changed;
  }

  bool drag_float(
    std::string_view label,
    float& value,
    float speed,
    float min_v,
    float max_v
  ) {
    if (this->current_container_ == entt::null) {
      return false;
    }
    const uint64_t key = this->make_id(label, NodeRole::DragFloat);
    const auto previous = this->previous_state(key);
    bool changed = false;
    if (this->input_) {
      const bool over = previous.has_rect && !this->popup_blocks_pointer()
        && this->pointer_inside(previous.rect);
      if (over && this->input_->just_pressed(MouseButton::Left)) {
        this->active_drag_id_ = key;
      }
      if (this->active_drag_id_ == key) {
        this->active_drag_seen_ = true;
        if (this->input_->pressed(MouseButton::Left)) {
          this->capture_mouse();
          const float next = value + this->input_->mouse_delta().x * speed;
          const float clamped = std::clamp(next, min_v, max_v);
          changed = clamped != value;
          value = clamped;
        } else {
          this->active_drag_id_ = 0;
        }
      }
    }
    const float fraction = max_v > min_v
      ? std::clamp((value - min_v) / (max_v - min_v), 0.f, 1.f)
      : 0.f;
    char number[96];
    std::snprintf(number, sizeof(number), "%.3f", double(value));
    this->draw_track_widget(
      key,
      label,
      std::string(number),
      fraction,
      this->hovered(previous),
      this->active_drag_id_ == key,
      NodeRole::DragHeader,
      NodeRole::DragLabel,
      NodeRole::DragValue,
      NodeRole::DragTrack,
      NodeRole::DragFill
    );
    return changed;
  }

  bool collapsing_header(std::string_view label, bool default_open) {
    if (this->current_container_ == entt::null) {
      return false;
    }
    const uint64_t key = this->make_id(label, NodeRole::CollapseHeader);
    const auto previous = this->previous_state(key);
    auto found = this->section_open_.find(key);
    if (found == this->section_open_.end()) {
      found = this->section_open_.emplace(key, default_open).first;
    }
    bool open = found->second;
    if (this->released_over(previous)) {
      open = !open;
      found->second = open;
    }
    if (!this->scopes_.empty()) {
      auto& scope = this->scopes_.back();
      if (scope.section_body != entt::null && this->current_container_ == scope.section_body) {
        this->current_container_ = scope.section_parent;
        this->current_available_width_ = scope.section_parent_width;
        scope.section_body = entt::null;
      }
    }
    const bool is_hovered = this->hovered(previous);
    UiNode node;
    node.dir = UiLayoutDir::Row;
    node.align = UiAlign::Center;
    node.gap = 4.f;
    node.width = UiSize::fixed(this->current_available_width_);
    node.height = UiSize::fixed(kRowHeight);
    node.padding = UiEdges { 8.f, 0.f, 6.f, 0.f };
    const auto entity = this->add_node(key, this->current_container_, node);
    this->add_style(entity, UiStyle::solid(is_hovered ? 0xffffff24u : 0xffffff1au, 6.f));
    this->add_interaction(entity);

    UiNode arrow;
    arrow.width = UiSize::fixed(10.f);
    arrow.height = UiSize::fixed(kRowHeight);
    const auto arrow_entity = this->add_node(
      derive_key(key, NodeRole::SectionArrow),
      entity,
      arrow
    );
    this->add_text(arrow_entity, open ? "v" : ">", 0x99ccffffu);

    UiNode label_node;
    label_node.width = UiSize::grow(1.f);
    label_node.height = UiSize::fixed(kRowHeight);
    const auto label_entity = this->add_node(
      derive_key(key, NodeRole::SectionLabel),
      entity,
      label_node
    );
    this->add_text(label_entity, label, 0xffffffffu);
    if (open) {
      UiNode body;
      body.dir = UiLayoutDir::Column;
      body.align = UiAlign::Stretch;
      body.gap = kPanelContentGap;
      body.padding = UiEdges { kSectionIndent, 0.f, 0.f, 0.f };
      body.width = UiSize::fixed(this->current_available_width_);
      body.height = UiSize::fit();
      const auto body_entity = this->add_node(
        derive_key(key, NodeRole::SectionBody),
        this->current_container_,
        body
      );
      if (!this->scopes_.empty()) {
        auto& scope = this->scopes_.back();
        scope.section_parent = this->current_container_;
        scope.section_parent_width = this->current_available_width_;
        scope.section_body = body_entity;
      }
      this->current_container_ = body_entity;
      this->current_available_width_ = std::max(0.f, this->current_available_width_ - kSectionIndent);
    }
    return open;
  }

  void emit_popup(
    uint64_t combo_key,
    const UiRect& header_rect,
    std::span<const std::string_view> items,
    int current
  ) {
    if (items.empty() || header_rect.width == 0 || header_rect.height == 0) {
      return;
    }
    const float scale = this->content_scale_;
    const float x = float(header_rect.x) / scale;
    const float y = float(header_rect.y + int32_t(header_rect.height)) / scale + 2.f;
    const float width = std::max(120.f, float(header_rect.width) / scale);
    const float content_height = float(items.size()) * kPopupItemHeight;
    const float height = std::min(kPopupMaxHeight, content_height + kPopupPadding * 2.f);
    const float viewport_height = std::max(0.f, height - kPopupPadding * 2.f);
    const float max_scroll = std::max(0.f, content_height - viewport_height);

    const uint64_t popup_key = derive_key(combo_key, NodeRole::PopupRoot);
    if (auto existing = this->existing_entity(popup_key); existing != entt::null) {
      if (const auto* scroll = this->world_->registry().try_get<UiScroll>(existing); scroll) {
        this->popup_scroll_ = scroll->offset_y;
      }
    }
    this->popup_scroll_ = std::clamp(this->popup_scroll_, 0.f, max_scroll);

    const int32_t saved_layer = this->node_layer_;
    this->node_layer_ = ui_layer::kDebug + kPopupZLift;

    UiNode node = UiNode::anchored(UiAnchor::TopLeft, { x, y });
    node.dir = UiLayoutDir::Column;
    node.align = UiAlign::Stretch;
    node.width = UiSize::fixed(width);
    node.height = UiSize::fixed(height);
    node.padding = UiEdges::all(kPopupPadding);
    node.clip_children = true;
    const auto popup_entity = this->add_node(popup_key, entt::null, node);
    UiStyle style = UiStyle::card(8.f);
    style.fill = 0x161c26f2u;
    style.border_color = 0xffffff2cu;
    this->add_style(popup_entity, style);
    this->add_interaction(popup_entity);
    UiScroll scroll;
    scroll.offset_y = this->popup_scroll_;
    scroll.step = kPopupItemHeight;
    scroll.show_scrollbar = true;
    this->add_scroll(popup_entity, scroll);

    const float item_width = std::max(0.f, width - kPopupPadding * 2.f);
    for (size_t i = 0; i < items.size(); ++i) {
      const uint64_t item_key = derive_key(
        derive_key(combo_key, NodeRole::PopupItem),
        uint64_t(i + 1)
      );
      const auto previous = this->previous_state(item_key);
      const bool item_hovered = previous.has_rect && this->pointer_inside(previous.rect);
      const bool selected = int(i) == current;
      UiNode item;
      item.dir = UiLayoutDir::Row;
      item.align = UiAlign::Center;
      item.width = UiSize::fixed(item_width);
      item.height = UiSize::fixed(kPopupItemHeight);
      item.padding = UiEdges { 8.f, 0.f, 8.f, 0.f };
      const auto item_entity = this->add_node(item_key, popup_entity, item);
      this->add_style(
        item_entity,
        UiStyle::solid(item_hovered ? 0x4c8bf5ffu : (selected ? 0x2a4a70ccu : 0u), 4.f)
      );
      this->add_text(item_entity, items[i], 0xffffffffu);
      this->add_interaction(item_entity);
    }

    PopupGeometry geometry;
    geometry.valid = true;
    geometry.combo_id = combo_key;
    geometry.position = { x, y };
    geometry.size = { width, height };
    geometry.physical = physical_rect(x, y, width, height, scale);
    this->active_popup_ = geometry;
    this->node_layer_ = saved_layer;
  }

  bool combo(std::string_view label, int& current, std::span<const std::string_view> items) {
    if (this->current_container_ == entt::null) {
      return false;
    }
    const uint64_t key = this->make_id(label, NodeRole::Combo);
    const auto previous = this->previous_state(key);
    bool changed = false;
    const bool clicked_header = this->released_over(previous);

    if (this->open_combo_id_ == key) {
      this->open_combo_seen_ = true;
      const bool inside_popup = this->previous_popup_.valid
        && this->previous_popup_.combo_id == key
        && this->previous_popup_.contains(this->pointer_physical_);
      if (inside_popup) {
        this->popup_consumed_ = true;
        if (this->input_ && this->input_->just_released(MouseButton::Left)) {
          for (size_t i = 0; i < items.size(); ++i) {
            const uint64_t item_key = derive_key(
              derive_key(key, NodeRole::PopupItem),
              uint64_t(i + 1)
            );
            const auto item_previous = this->previous_state(item_key);
            if (item_previous.has_rect && this->pointer_inside(item_previous.rect)) {
              current = int(i);
              changed = true;
              break;
            }
          }
        }
      }
      if (changed) {
        this->open_combo_id_ = 0;
        this->popup_scroll_ = 0.f;
        this->active_popup_ = {};
      } else if (
        (this->input_ && this->input_->just_pressed(MouseButton::Left) && !inside_popup
          && !clicked_header)
        || (clicked_header && !inside_popup)
      ) {
        this->open_combo_id_ = 0;
        this->popup_scroll_ = 0.f;
        this->active_popup_ = {};
      }
    } else if (clicked_header) {
      this->open_combo_id_ = key;
      this->popup_scroll_ = 0.f;
      this->active_popup_ = {};
      this->open_combo_seen_ = true;
    }

    const bool is_open = this->open_combo_id_ == key;
    const bool is_hovered = this->hovered(previous);
    UiNode node;
    node.dir = UiLayoutDir::Row;
    node.align = UiAlign::Center;
    node.gap = 6.f;
    node.width = UiSize::fixed(this->current_available_width_);
    node.height = UiSize::fixed(kComboHeight);
    const auto entity = this->add_node(key, this->current_container_, node);
    UiStyle style = UiStyle::solid(
      (is_hovered || is_open) ? 0x30475feeu : 0x1e2b3beeu,
      6.f
    );
    style.border_width = 1.f;
    style.border_color = 0xffffff33u;
    this->add_style(entity, style);
    this->add_interaction(entity);

    UiNode label_node;
    label_node.width = UiSize::grow(1.f);
    label_node.height = UiSize::fixed(kComboHeight);
    label_node.padding = UiEdges { 10.f, 0.f, 0.f, 0.f };
    const auto label_entity = this->add_node(
      derive_key(key, NodeRole::ComboLabel),
      entity,
      label_node
    );
    this->add_text(label_entity, label, 0xdce7f5ffu);

    const std::string_view current_text =
      current >= 0 && size_t(current) < items.size() ? items[size_t(current)] : "None";
    UiNode value_node;
    value_node.width = UiSize::fixed(std::min(140.f, std::max(40.f, this->current_available_width_ * 0.4f)));
    value_node.height = UiSize::fixed(kComboHeight);
    const auto value_entity = this->add_node(
      derive_key(key, NodeRole::ComboValue),
      entity,
      value_node
    );
    this->add_text(value_entity, current_text, 0xffffffffu);

    UiNode arrow_node;
    arrow_node.width = UiSize::fixed(18.f);
    arrow_node.height = UiSize::fixed(kComboHeight);
    const auto arrow_entity = this->add_node(
      derive_key(key, NodeRole::ComboArrow),
      entity,
      arrow_node
    );
    this->add_text(arrow_entity, "v", 0x99ccffffu);

    if (is_open) {
      this->open_combo_seen_ = true;
      if (!items.empty() && previous.has_rect) {
        this->emit_popup(key, previous.rect, items, current);
      }
    }
    return changed;
  }

  void progress_bar(float fraction, std::string_view label) {
    if (this->current_container_ == entt::null) {
      return;
    }
    const uint64_t key = this->make_id(label, NodeRole::ProgressBar);
    const float clamped = std::clamp(fraction, 0.f, 1.f);
    UiNode container;
    container.dir = UiLayoutDir::Column;
    container.align = UiAlign::Stretch;
    container.gap = 2.f;
    container.width = UiSize::fixed(this->current_available_width_);
    container.height = UiSize::fit();
    const auto entity = this->add_node(key, this->current_container_, container);

    if (!label.empty()) {
      UiNode label_node;
      label_node.width = UiSize::fixed(this->current_available_width_);
      label_node.height = UiSize::fit();
      const auto label_entity = this->add_node(
        derive_key(key, NodeRole::ProgressLabel),
        entity,
        label_node
      );
      this->add_text(label_entity, label, 0xffffffffu);
    }

    UiNode track;
    track.dir = UiLayoutDir::Row;
    track.align = UiAlign::Center;
    track.width = UiSize::fixed(this->current_available_width_);
    track.height = UiSize::fixed(7.f);
    const auto track_entity = this->add_node(
      derive_key(key, NodeRole::ProgressTrack),
      entity,
      track
    );
    this->add_style(track_entity, UiStyle::solid(0xffffff20u, 3.5f));
    if (clamped > 0.0001f) {
      UiNode fill;
      fill.width = UiSize::fixed(this->current_available_width_ * clamped);
      fill.height = UiSize::fixed(7.f);
      const auto fill_entity = this->add_node(
        derive_key(key, NodeRole::ProgressFill),
        track_entity,
        fill
      );
      this->add_style(fill_entity, UiStyle::solid(0x4c8bf5ffu, 3.5f));
    }
  }

  void graph_image(std::string_view name, uint32_t width, uint32_t height) {
    if (this->current_container_ == entt::null || width == 0 || height == 0) {
      return;
    }
    auto* render = this->world_->try_resource<RenderDevice>();
    if (!render) {
      return;
    }
    const auto images = render->graph().debug_images();
    const auto found = std::find_if(
      images.begin(),
      images.end(),
      [name](const RenderGraph::DebugImageEntry& entry) { return entry.name == name; }
    );
    if (found == images.end()) {
      return;
    }
    const float draw_width = std::min(float(width), this->current_available_width_);
    const float draw_height = float(height) * draw_width / float(width);
    if (draw_width <= 0.f || draw_height <= 0.f) {
      return;
    }
    const uint64_t key = this->make_id({}, NodeRole::GraphImage);
    UiNode node;
    node.width = UiSize::fixed(draw_width);
    node.height = UiSize::fixed(draw_height);
    const auto entity = this->add_node(key, this->current_container_, node);
    UiGraphImage image;
    image.image = found->id;
    this->world_->registry().emplace_or_replace<UiGraphImage>(entity, image);
  }

  void clamp_panel_position() {
    const float max_x = std::max(0.f, this->viewport_.x - kPanelWidth);
    const float max_y = std::max(0.f, this->viewport_.y - kPanelHeaderHeight);
    this->panel_pos_.x = std::clamp(this->panel_pos_.x, 0.f, max_x);
    this->panel_pos_.y = std::clamp(this->panel_pos_.y, 0.f, max_y);
  }

  void render(
    DebugUiTree& owner,
    World& world,
    std::span<const DebugPanelEntry> panels,
    bool& visible
  ) {
    if (!visible) {
      this->clear(world);
      return;
    }
    this->begin_frame(owner, world);
    const uint64_t panel_key = this->panel_key();
    const uint64_t title_key = derive_key(panel_key, NodeRole::Title);
    const uint64_t collapse_key = derive_key(panel_key, NodeRole::CollapseButton);
    const uint64_t close_key = derive_key(panel_key, NodeRole::CloseButton);
    const uint64_t content_key = derive_key(panel_key, NodeRole::Content);

    const auto previous_title = this->previous_state(title_key);
    const auto previous_collapse = this->previous_state(collapse_key);
    const auto previous_close = this->previous_state(close_key);

    if (this->dragging_panel_) {
      if (this->input_ && this->input_->pressed(MouseButton::Left)) {
        this->panel_pos_ = this->pointer_logical_ - this->drag_offset_;
        this->clamp_panel_position();
        this->capture_mouse();
      } else {
        this->dragging_panel_ = false;
      }
    } else if (
      this->input_ && this->input_->just_pressed(MouseButton::Left)
      && !this->popup_blocks_pointer() && previous_title.has_rect
      && this->pointer_inside(previous_title.rect)
    ) {
      this->dragging_panel_ = true;
      this->drag_offset_ = this->pointer_logical_ - this->panel_pos_;
      this->capture_mouse();
    }

    if (this->released_over(previous_collapse)) {
      this->panel_collapsed_ = !this->panel_collapsed_;
      this->dragging_panel_ = false;
      if (this->panel_collapsed_) {
        this->content_scroll_y_ = 0.f;
        this->open_combo_id_ = 0;
        this->popup_scroll_ = 0.f;
        this->active_popup_ = {};
        this->active_drag_id_ = 0;
      }
    }
    if (this->released_over(previous_close)) {
      visible = false;
      this->clear(world);
      return;
    }

    UiNode root_node = UiNode::anchored(UiAnchor::TopLeft, this->panel_pos_);
    root_node.dir = UiLayoutDir::Column;
    root_node.align = UiAlign::Stretch;
    root_node.width = UiSize::fixed(kPanelWidth);
    root_node.height = UiSize::fixed(this->panel_collapsed_ ? kPanelHeaderHeight : kPanelHeight);
    root_node.clip_children = true;
    const auto root_entity = this->add_node(panel_key, entt::null, root_node);
    this->add_style(root_entity, UiStyle::card(12.f));
    this->add_interaction(root_entity);

    UiNode header;
    header.dir = UiLayoutDir::Row;
    header.align = UiAlign::Center;
    header.gap = 4.f;
    header.width = UiSize::fixed(kPanelWidth);
    header.height = UiSize::fixed(kPanelHeaderHeight);
    const auto header_entity = this->add_node(
      derive_key(panel_key, NodeRole::Header),
      root_entity,
      header
    );

    UiNode title_node;
    title_node.width = UiSize::grow(1.f);
    title_node.height = UiSize::fixed(kPanelHeaderHeight);
    title_node.padding = UiEdges { kPanelPadding, 0.f, 0.f, 0.f };
    const auto title_entity = this->add_node(title_key, header_entity, title_node);
    this->add_text(title_entity, "Hierro Debug", 0xffffffffu);
    this->add_interaction(title_entity);

    const bool collapse_hovered = this->hovered(previous_collapse);
    UiNode collapse_node;
    collapse_node.width = UiSize::fixed(kPanelButtonSize);
    collapse_node.height = UiSize::fixed(kPanelButtonSize);
    collapse_node.padding = UiEdges { 8.f, 0.f, 0.f, 0.f };
    const auto collapse_entity = this->add_node(collapse_key, header_entity, collapse_node);
    this->add_style(
      collapse_entity,
      UiStyle::solid(collapse_hovered ? 0xffffff2au : 0xffffff14u, 6.f)
    );
    this->add_text(collapse_entity, this->panel_collapsed_ ? ">" : "v", 0xffffffffu);
    this->add_interaction(collapse_entity);

    const bool close_hovered = this->hovered(previous_close);
    UiNode close_node;
    close_node.width = UiSize::fixed(kPanelButtonSize);
    close_node.height = UiSize::fixed(kPanelButtonSize);
    close_node.padding = UiEdges { 9.f, 0.f, 0.f, 0.f };
    const auto close_entity = this->add_node(close_key, header_entity, close_node);
    this->add_style(close_entity, UiStyle::solid(close_hovered ? 0xffffff2au : 0xffffff14u, 6.f));
    this->add_text(close_entity, "x", 0xffffffffu);
    this->add_interaction(close_entity);

    if (!this->panel_collapsed_) {
      const auto existing_content = this->existing_entity(content_key);
      if (
        existing_content != entt::null
        && this->world_->registry().try_get<UiScroll>(existing_content) != nullptr
      ) {
        this->content_scroll_y_ =
          this->world_->registry().get<UiScroll>(existing_content).offset_y;
      } else {
        this->content_scroll_y_ = 0.f;
      }
      UiNode content;
      content.dir = UiLayoutDir::Column;
      content.align = UiAlign::Stretch;
      content.gap = kPanelContentGap;
      content.width = UiSize::fixed(kPanelWidth);
      content.height = UiSize::grow(1.f);
      content.padding = UiEdges { kPanelPadding, 8.f, kPanelPadding, 8.f };
      const auto content_entity = this->add_node(content_key, root_entity, content);
      UiScroll scroll;
      scroll.offset_y = this->content_scroll_y_;
      scroll.step = 28.f;
      scroll.show_scrollbar = true;
      this->add_scroll(content_entity, scroll);

      this->current_container_ = content_entity;
      this->current_available_width_ = kPanelWidth - kPanelPadding * 2.f;
      this->scopes_.clear();
      Scope base;
      base.path = panel_key;
      base.restore_container = content_entity;
      base.restore_width = this->current_available_width_;
      this->scopes_.push_back(base);

      for (const auto& entry : panels) {
        this->push_id(entry.title);
        if (this->collapsing_header(entry.title, entry.default_open)) {
          entry.draw(world, owner);
        }
        this->pop_id();
      }
    } else {
      this->content_scroll_y_ = 0.f;
      this->open_combo_id_ = 0;
      this->popup_scroll_ = 0.f;
      this->active_popup_ = {};
    }
    this->end_frame();
  }
};

DebugUiTree::DebugUiTree() : impl_(std::make_unique<Impl>()) {}
DebugUiTree::~DebugUiTree() = default;

void DebugUiTree::render(
  World& world,
  std::span<const DebugPanelEntry> panels,
  bool& visible
) {
  this->impl_->render(*this, world, panels, visible);
}

void DebugUiTree::clear(World& world) {
  this->impl_->clear(world);
}

void DebugUiTree::text(std::string_view str) {
  this->impl_->text(str);
}

void DebugUiTree::text_muted(std::string_view str) {
  this->impl_->text_muted(str);
}

void DebugUiTree::separator() {
  this->impl_->separator();
}

bool DebugUiTree::checkbox(std::string_view label, bool& value) {
  return this->impl_->checkbox(label, value);
}

bool DebugUiTree::slider_float(
  std::string_view label,
  float& value,
  float min_v,
  float max_v,
  std::string_view fmt
) {
  return this->impl_->slider_float(label, value, min_v, max_v, fmt);
}

bool DebugUiTree::slider_int(std::string_view label, int& value, int min_v, int max_v) {
  return this->impl_->slider_int(label, value, min_v, max_v);
}

bool DebugUiTree::drag_float(
  std::string_view label,
  float& value,
  float speed,
  float min_v,
  float max_v
) {
  return this->impl_->drag_float(label, value, speed, min_v, max_v);
}

bool DebugUiTree::combo(
  std::string_view label,
  int& current,
  std::span<const std::string_view> items
) {
  return this->impl_->combo(label, current, items);
}

bool DebugUiTree::button(std::string_view label) {
  return this->impl_->button(label);
}

bool DebugUiTree::collapsing_header(std::string_view label, bool default_open) {
  return this->impl_->collapsing_header(label, default_open);
}

void DebugUiTree::progress_bar(float fraction, std::string_view label) {
  this->impl_->progress_bar(fraction, label);
}

void DebugUiTree::graph_image(std::string_view name, uint32_t width, uint32_t height) {
  this->impl_->graph_image(name, width, height);
}

void DebugUiTree::push_id(std::string_view id) {
  this->impl_->push_id(id);
}

void DebugUiTree::pop_id() {
  this->impl_->pop_id();
}

} // namespace hierro

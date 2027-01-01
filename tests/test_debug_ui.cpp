#include "hierro/debug/debug_ui_tree.hpp"
#include "hierro/hierro.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include "hierro/core/input/surface_provider.hpp"
#include "hierro/ui/font.hpp"
#include "hierro/ui/ui_components.hpp"
#include "hierro/ui/ui_draw_list.hpp"
#include "hierro/ui/ui_hit_test.hpp"
#include "hierro/ui/ui_tree.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "check.hpp"
#include "test_runner.hpp"

namespace {

hierro::Status setup_world(hierro::World& world) {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 800, 600 }));
  world.insert_resource<hierro::RenderDevice>(hierro::RenderDevice { std::move(renderer) });
  world.ensure_resource<hierro::UiDrawQueue>();
  world.ensure_resource<hierro::UiHitTestQueue>();
  world.ensure_resource<hierro::Assets<hierro::TextureAsset>>();
  world.ensure_resource<hierro::Assets<hierro::FontAtlas>>();
  world.ensure_resource<hierro::UiInputCapture>();
  world.ensure_resource<hierro::Input>();
  auto* render = world.try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto font, hierro::FontAtlas::create_builtin_bitmap(render->resources(), 2));
  world.insert_resource<hierro::UiDefaultFont>(hierro::UiDefaultFont { std::move(font) });
  return hierro::Ok();
}

std::optional<hierro::UiRect> find_text_rect(hierro::World& world, std::string_view text) {
  for (auto [entity, label] : world.registry().view<hierro::UiText>().each()) {
    if (label.text == text) {
      if (const auto* rect = world.registry().try_get<hierro::UiComputedRect>(entity); rect) {
        return rect->physical;
      }
    }
  }
  return std::nullopt;
}

glm::vec2 center_of(const hierro::UiRect& rect) {
  return { float(rect.x) + float(rect.width) * 0.5f,
           float(rect.y) + float(rect.height) * 0.5f };
}

bool has_high_z_layer(const hierro::World& world) {
  for (const auto& batch : world.resource<hierro::UiDrawQueue>().batches) {
    if (batch.z_layer > hierro::ui_layer::kDebug) {
      return true;
    }
  }
  return false;
}

hierro::Status run_debug_ui_tree() {
  hierro::World world;
  HIERRO_RETURN_IF_ERROR(setup_world(world));
  hierro::DebugUiTree tree;
  hierro::DebugPanelRegistry panels;
  struct State {
    bool flag = false;
    bool checkbox_changed = false;
    int button_clicks = 0;
    float slider = 0.2f;
    bool slider_changed = false;
    int count = 5;
    float drag = 0.f;
    bool drag_changed = false;
    int choice = 0;
    bool combo_changed = false;
    int temp_choice = 0;
  } state;

  panels.add_panel(
    "Test Panel",
    0,
    true,
    [&state](hierro::World&, hierro::DebugUi& ui) {
      ui.text("Hello");
      ui.text_muted("Muted");
      ui.separator();
      if (ui.checkbox("Toggle", state.flag)) {
        state.checkbox_changed = true;
      }
      if (ui.button("Apply")) {
        ++state.button_clicks;
      }
      if (ui.slider_float("Amount", state.slider, 0.f, 1.f)) {
        state.slider_changed = true;
      }
      ui.slider_int("Count", state.count, 0, 10);
      if (ui.drag_float("Drag", state.drag, 0.1f, -5.f, 5.f)) {
        state.drag_changed = true;
      }
      const std::array<std::string_view, 2> items { "Alpha", "Beta" };
      if (ui.combo("Choice", state.choice, items)) {
        state.combo_changed = true;
      }
      const std::vector<std::string> temp_labels { "Temp A", "Temp B" };
      const std::array<std::string_view, 2> temp_items { temp_labels[0], temp_labels[1] };
      ui.combo("TempChoice", state.temp_choice, temp_items);
      ui.push_id("section");
      if (ui.collapsing_header("Section", false)) {
        ui.text("Inside Section");
      }
      ui.pop_id();
      ui.progress_bar(0.5f, "Progress");
    }
  );

  bool visible = true;
  auto frame = [&] {
    world.resource<hierro::UiDrawQueue>().clear();
    world.resource<hierro::UiHitTestQueue>().clear();
    world.resource<hierro::UiInputCapture>() = {};
    tree.render(world, panels.panels(), visible);
    hierro::update_ui_tree(world);
  };
  auto tick = [&] {
    world.resource<hierro::Input>().begin_frame();
    frame();
  };
  auto click_at = [&](glm::vec2 point) {
    auto& input = world.resource<hierro::Input>();
    input.begin_frame();
    input.apply(hierro::MouseMotionEvent { .x = point.x, .y = point.y });
    input.apply(hierro::MouseButtonEvent {
      .button = hierro::MouseButton::Left,
      .state = hierro::ButtonState::Released,
    });
    frame();
  };
  auto press_at = [&](glm::vec2 point) {
    auto& input = world.resource<hierro::Input>();
    input.begin_frame();
    input.apply(hierro::MouseMotionEvent { .x = point.x, .y = point.y });
    input.apply(hierro::MouseButtonEvent {
      .button = hierro::MouseButton::Left,
      .state = hierro::ButtonState::Pressed,
    });
    frame();
  };
  auto move_to = [&](glm::vec2 point) {
    auto& input = world.resource<hierro::Input>();
    const auto previous = input.mouse_position();
    input.begin_frame();
    input.apply(hierro::MouseMotionEvent {
      .dx = point.x - previous.x,
      .dy = point.y - previous.y,
      .x = point.x,
      .y = point.y,
    });
    frame();
  };
  auto release_at = [&](glm::vec2 point) {
    auto& input = world.resource<hierro::Input>();
    input.begin_frame();
    input.apply(hierro::MouseMotionEvent { .x = point.x, .y = point.y });
    input.apply(hierro::MouseButtonEvent {
      .button = hierro::MouseButton::Left,
      .state = hierro::ButtonState::Released,
    });
    frame();
  };

  tick();
  const size_t stable_nodes = world.registry().view<hierro::UiNode>().size();
  test::check(stable_nodes > 8, "DebugUiTree builds retained panel and widget nodes");
  test::check(
    find_text_rect(world, "Hello").has_value() && find_text_rect(world, "Muted").has_value()
      && find_text_rect(world, "Progress").has_value(),
    "DebugUiTree renders text, muted text, and progress labels"
  );
  tick();
  test::check(
    world.registry().view<hierro::UiNode>().size() == stable_nodes,
    "DebugUiTree reuses stable widget entities between frames"
  );

  auto toggle = find_text_rect(world, "Toggle");
  test::check(toggle.has_value(), "checkbox label is laid out");
  if (toggle) {
    click_at(center_of(*toggle));
  }
  test::check(
    state.flag && state.checkbox_changed,
    "DebugUiTree checkbox toggles on release"
  );
  test::check(
    world.resource<hierro::UiInputCapture>().want_mouse,
    "hovering the debug panel captures the pointer"
  );

  auto apply = find_text_rect(world, "Apply");
  if (apply) {
    click_at(center_of(*apply));
  }
  test::check(state.button_clicks == 1, "DebugUiTree button reports a click");

  tick();
  auto amount = find_text_rect(world, "Amount");
  test::check(amount.has_value(), "slider label is laid out");
  if (amount) {
    const float label_y = center_of(*amount).y;
    press_at({ 28.f + 376.f * 0.75f, label_y });
    test::check(
      state.slider_changed && state.slider > 0.7f,
      "DebugUiTree slider follows pointer press"
    );
    move_to({ 28.f + 376.f * 0.25f, label_y });
    test::check(state.slider < 0.3f, "DebugUiTree slider follows pointer drag");
    release_at({ 28.f + 376.f * 0.25f, label_y });
    test::check(state.slider < 0.3f, "DebugUiTree slider keeps its value after release");
  }

  auto drag = find_text_rect(world, "Drag");
  if (drag) {
    const glm::vec2 start = center_of(*drag);
    press_at(start);
    tick();
    move_to({ start.x + 20.f, start.y });
    test::check(
      state.drag_changed && std::abs(state.drag - 2.f) < 0.01f,
      "DebugUiTree drag_float updates from horizontal pointer delta"
    );
    release_at({ start.x + 20.f, start.y });
  }

  tick();
  auto combo = find_text_rect(world, "Choice");
  test::check(combo.has_value(), "combo label is laid out");
  if (combo) {
    click_at(center_of(*combo));
    test::check(has_high_z_layer(world), "opening a combo creates a high-z popup");
    tick();
    auto beta = find_text_rect(world, "Beta");
    test::check(beta.has_value(), "combo popup lays out its options");
    if (beta) {
      click_at(center_of(*beta));
    }
    test::check(
      state.choice == 1 && state.combo_changed,
      "selecting a combo item updates the bound value"
    );
    test::check(
      !has_high_z_layer(world),
      "selecting a combo item closes and destroys the popup"
    );
  }

  tick();
  auto temp_combo = find_text_rect(world, "TempChoice");
  if (temp_combo) {
    click_at(center_of(*temp_combo));
    tick();
    auto temp_b = find_text_rect(world, "Temp B");
    if (temp_b) {
      click_at(center_of(*temp_b));
    }
    test::check(state.temp_choice == 1, "combo keeps copied temporary item labels alive");
  }

  tick();
  const size_t before_section = world.registry().view<hierro::UiNode>().size();
  auto section = find_text_rect(world, "Section");
  if (section) {
    click_at(center_of(*section));
  }
  const auto inside_section = find_text_rect(world, "Inside Section");
  test::check(
    inside_section.has_value(),
    "collapsing header opens and lays out its body"
  );
  const auto hello = find_text_rect(world, "Hello");
  test::check(
    inside_section && hello && inside_section->x == hello->x + 12,
    "open collapsing header indents its body"
  );
  auto section_open = find_text_rect(world, "Section");
  if (section_open) {
    click_at(center_of(*section_open));
  }
  test::check(
    !find_text_rect(world, "Inside Section").has_value(),
    "collapsing header closes its body"
  );
  tick();
  test::check(
    world.registry().view<hierro::UiNode>().size() == before_section,
    "closing a section destroys its stale body entities without orphaning"
  );

  auto title = find_text_rect(world, "Hierro Debug");
  glm::vec2 panel_origin { 16.f, 16.f };
  if (title) {
    panel_origin = { float(title->x), float(title->y) };
    const glm::vec2 title_start = center_of(*title);
    const auto original_title_rect = *title;
    press_at(title_start);
    move_to({ title_start.x + 40.f, title_start.y + 24.f });
    auto moved = find_text_rect(world, "Hierro Debug");
    test::check(
      moved.has_value() && moved->x == original_title_rect.x + 40
        && moved->y == original_title_rect.y + 24,
      "dragging the title bar moves the retained panel"
    );
    release_at({ title_start.x + 40.f, title_start.y + 24.f });
    panel_origin = { float(original_title_rect.x) + 40.f, float(original_title_rect.y) + 24.f };
  }

  const glm::vec2 collapse_point { panel_origin.x + 400.f - 26.f - 4.f - 13.f,
                                   panel_origin.y + 17.f };
  click_at(collapse_point);
  tick();
  test::check(
    !find_text_rect(world, "Hello").has_value(),
    "title-bar collapse hides panel content"
  );

  click_at(collapse_point);
  tick();
  test::check(
    find_text_rect(world, "Hello").has_value(),
    "title-bar collapse expands panel content again"
  );

  auto close = find_text_rect(world, "x");
  if (close) {
    click_at(center_of(*close));
  }
  test::check(
    !visible && world.registry().view<hierro::UiNode>().size() == 0,
    "closing the debug window destroys all retained entities"
  );
  visible = true;
  tick();
  test::check(
    world.registry().view<hierro::UiNode>().size() > 0,
    "reopening the debug window recreates its retained tree"
  );
  visible = false;
  tick();
  test::check(
    world.registry().view<hierro::UiNode>().size() == 0,
    "hiding the debug window leaves no orphan entities"
  );
  return hierro::Ok();
}

} // namespace

int main() {
  const std::array<test::Suite, 1> suites { {
    test::Suite { "debug_ui", [] {
      const auto status = run_debug_ui_tree();
      return status.has_value() ? 0 : 1;
    } },
  } };
  return test::run_suites(suites);
}

#include "hierro/hierro.hpp"
#include "hierro/ui/ui_draw_list.hpp"
#include "hierro/ui/ui_render_plugin.hpp"
#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <utility>
#include <vector>

#include "check.hpp"

namespace {

hierro::UiDrawList make_list(uint32_t marker) {
  hierro::UiDrawList list;
  list.vertices = {
    { glm::vec2(2.f, 2.f), glm::vec2(0.f), 0xffffffffu },
    { glm::vec2(30.f, 2.f), glm::vec2(1.f, 0.f), 0xffffffffu },
    { glm::vec2(30.f, 30.f), glm::vec2(1.f, 1.f), 0xffffffffu },
  };
  list.indices = { 0, 1, 2 };
  hierro::UiDrawCmd command;
  command.index_count = marker;
  command.scissor = hierro::UiRect { 0, 0, 32, 32 };
  list.commands.push_back(command);
  return list;
}

hierro::Status run_queue_order() {
  hierro::UiDrawQueue queue;
  queue.submit(hierro::ui_layer::kDebug, make_list(50));
  queue.submit(hierro::ui_layer::kBackground, make_list(10));
  queue.submit(hierro::ui_layer::kContent, make_list(20));
  queue.submit(hierro::ui_layer::kOverlay, make_list(40));
  queue.submit(hierro::ui_layer::kContent, make_list(30));
  queue.sort();

  const std::array<int32_t, 5> expected_layers {
    hierro::ui_layer::kBackground, hierro::ui_layer::kContent, hierro::ui_layer::kContent,
    hierro::ui_layer::kOverlay,    hierro::ui_layer::kDebug,
  };
  bool layers_match = queue.batches.size() == expected_layers.size();
  for (size_t i = 0; layers_match && i < expected_layers.size(); ++i) {
    layers_match = queue.batches[i].z_layer == expected_layers[i];
  }
  test::check(layers_match, "UiDrawQueue sorts layers in stable ascending order");
  test::check(
    queue.batches.size() == 5 && queue.batches[1].list.commands.front().index_count == 20
      && queue.batches[2].list.commands.front().index_count == 30,
    "UiDrawQueue preserves same-layer submission order"
  );
  return hierro::Ok();
}

hierro::Status run_headless_overlay() {
  constexpr uint32_t W = 32, H = 32;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(
    hierro::RenderConfig { W, H, hierro::Format::eR8G8B8A8Unorm }
  );
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("UI test requires RenderPlugin");
    }
    (void)render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    return hierro::Ok();
  });
  app.add_system(hierro::Stage::Update, [](hierro::World& world) {
    auto& queue = world.resource<hierro::UiDrawQueue>();
    queue.submit(hierro::ui_layer::kOverlay, make_list(3));
  });
  hierro::UiRenderConfig config;
  config.target = hierro::ImageId { 1 };
  app.add_plugin<hierro::UiRenderPlugin>(config);
  RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  ASSIGN_OR_RETURN(auto snapshot, render->get_renderer().snapshot(hierro::ImageId { 1 }));
  bool non_black = false;
  for (size_t i = 0; i + 3 < snapshot.pixels.size(); i += 4) {
    non_black = non_black || snapshot.pixels[i] != 0 || snapshot.pixels[i + 1] != 0
      || snapshot.pixels[i + 2] != 0;
  }
  test::check(non_black, "UiRenderPlugin executes its headless overlay pass");
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_queue_order());
  EXIT_IF_ERROR(run_headless_overlay());
  return test::report();
}

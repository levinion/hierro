#include <hierro/hierro.hpp>
#include <algorithm>
#include <cstdint>
#include <memory>

// GPU Game of Life: two compute passes ping-pong state, a graphics pass
// presents. Cell state lives in the R channel.

// Must match life.slang Push (std430: `uint2 dim` at offset 8, brush at 24).
struct LifePush {
  uint32_t src_img;
  uint32_t dst_img;
  uint32_t width;
  uint32_t height;
  uint32_t init; // 1 = seed random soup, ignore src
  uint32_t step; // 0 = skip (presentation pacing), 1 = evolve
  uint32_t brush_x;
  uint32_t brush_y;
  uint32_t brush_active;
};

// Must match display.slang Push (8 bytes).
struct DisplayPush {
  uint32_t tex;
  uint32_t samp;
};

struct SimState {
  int frame = 0;
  hierro::Extent2D last = { 0, 0 };
  uint32_t brush_x = 0;
  uint32_t brush_y = 0;
  uint32_t brush_active = 0;
};

hierro::Status setup_life(hierro::World& world) {
  ASSIGN_OR_RETURN(auto* render, world.require_resource<hierro::RenderDevice>());
  auto& graph = render->graph();

  auto state_a = graph.add_storage_target(hierro::Format::eR8G8B8A8Unorm);
  auto state_b = graph.add_storage_target(hierro::Format::eR8G8B8A8Unorm);

  auto sim = std::make_shared<SimState>();
  world.insert_resource<std::shared_ptr<SimState>>(sim);
  auto life_step = [sim](hierro::ImageId src, hierro::ImageId dst) {
    return [sim, src, dst](hierro::RenderContext& ctx) -> hierro::Status {
      ASSIGN_OR_RETURN(auto s, ctx.sampled(src));
      ASSIGN_OR_RETURN(uint32_t d, ctx.storage(dst));
      // Resize reallocates with undefined content, so any extent change reseeds.
      bool resized =
        ctx.extent().width != sim->last.width || ctx.extent().height != sim->last.height;
      ctx.push_data(
        LifePush {
          s.image,
          d,
          ctx.extent().width,
          ctx.extent().height,
          (sim->frame == 0 || resized) ? 1u : 0u,
          (sim->frame % 12) == 0 ? 1u : 0u,
          sim->brush_x,
          sim->brush_y,
          sim->brush_active,
        }
      );
      RETURN_IF_ERROR(ctx.dispatch_2d(ctx.extent().width, ctx.extent().height, 8, 8));
      return hierro::Ok();
    };
  };

  auto& even = graph.add_pass("life_even").read(state_a).write(state_b);
  RETURN_IF_ERROR(even.attach_compute_pipeline("shaders/life.spv"));
  even.on_execute(life_step(state_a, state_b));

  auto& odd = graph.add_pass("life_odd").read(state_b).write(state_a);
  RETURN_IF_ERROR(odd.attach_compute_pipeline("shaders/life.spv"));
  odd.on_execute(life_step(state_b, state_a));

  auto& show =
    graph.add_pass("show").read(state_a).write_swapchain().clear_color(0.f, 0.f, 0.f, 1.f);
  RETURN_IF_ERROR(show.attach_pipeline("shaders/display.spv"));
  show.on_execute([state_a, sim](hierro::RenderContext& ctx) -> hierro::Status {
    ASSIGN_OR_RETURN(auto img, ctx.sampled(state_a));
    ctx.push_data(DisplayPush { img.image, img.sampler });
    ctx.draw(3);
    sim->frame++;
    sim->last = ctx.extent();
    return hierro::Ok();
  });
  return hierro::Ok();
}

hierro::Status update_life_brush(hierro::World& world) {
  auto* input = world.try_resource<hierro::Input>();
  auto* sim = world.try_resource<std::shared_ptr<SimState>>();
  if (!input || !sim || !*sim) {
    return hierro::Ok();
  }
  (*sim)->brush_active = input->pressed(hierro::MouseButton::Left) ? 1u : 0u;
  if ((*sim)->brush_active) {
    const auto position = input->mouse_position();
    auto* window = world.try_resource<hierro::Window>();
    const glm::vec2 scale = window ? window->content_scale() : glm::vec2(1.f);
    (*sim)->brush_x = uint32_t(std::max(0.f, position.x * scale.x));
    (*sim)->brush_y = uint32_t(std::max(0.f, position.y * scale.y));
  }
  return hierro::Ok();
}

int main() {
  hierro::App app;
  app.add_plugin<hierro::InputPlugin>()
    .add_plugin<hierro::WindowPlugin>(hierro::WindowConfig { 800, 600, "Life" })
    .add_plugin<hierro::TimePlugin>()
    .add_plugin<hierro::RenderPlugin>()
    .add_system(hierro::Stage::Startup, setup_life)
    .add_system(hierro::Stage::Update, update_life_brush);
  EXIT_IF_ERROR(app.run());
}

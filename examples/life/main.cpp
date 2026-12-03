#include <hierro/hierro.hpp>
#include <utility>
#include <cstdint>
#include <memory>

// GPU Game of Life: two compute passes ping-pong state, a graphics pass
// presents. Cell state lives in the R channel.

// Must match life.slang Push (std430: `uint2 dim` at offset 8, 24 bytes).
struct LifePush {
  uint32_t src_img;
  uint32_t dst_img;
  uint32_t width;
  uint32_t height;
  uint32_t init; // 1 = seed random soup, ignore src
  uint32_t step; // 0 = skip (presentation pacing), 1 = evolve
};

// Must match display.slang Push (8 bytes).
struct DisplayPush {
  uint32_t tex;
  uint32_t samp;
};

struct Application {
  hierro::Status run() {
    ASSIGN_OR_RETURN(
      auto canvas,
      hierro::Canvas::create(hierro::CanvasSpec::windowed(800, 600, "Life"))
    );
    ASSIGN_OR_RETURN(this->app, hierro::Application::init(std::move(canvas)));
    hierro::RenderGraph& g = app->graph();

    auto state_a = g.add_storage_target(hierro::Format::eR8G8B8A8Unorm);
    auto state_b = g.add_storage_target(hierro::Format::eR8G8B8A8Unorm);

    // Display always shows the even state.
    struct SimState {
      int frame = 0;
      hierro::Extent2D last = { 0, 0 };
    };

    auto sim = std::make_shared<SimState>();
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
          }
        );
        RETURN_IF_ERROR(ctx.dispatch_2d(ctx.extent().width, ctx.extent().height, 8, 8));
        return hierro::Ok();
      };
    };

    auto& even = g.add_pass("life_even").read(state_a).write(state_b);
    RETURN_IF_ERROR(even.attach_compute_pipeline("shaders/life.spv"));
    even.on_execute(life_step(state_a, state_b));

    auto& odd = g.add_pass("life_odd").read(state_b).write(state_a);
    RETURN_IF_ERROR(odd.attach_compute_pipeline("shaders/life.spv"));
    odd.on_execute(life_step(state_b, state_a));

    auto& show = g.add_pass("show").read(state_a).write_swapchain().clear_color(0.f, 0.f, 0.f, 1.f);
    RETURN_IF_ERROR(show.attach_pipeline("shaders/display.spv"));
    show.on_execute([state_a, sim](hierro::RenderContext& ctx) -> hierro::Status {
      ASSIGN_OR_RETURN(auto img, ctx.sampled(state_a));
      ctx.push_data(DisplayPush { img.image, img.sampler });
      ctx.draw(3);
      sim->frame++;
      sim->last = ctx.extent();
      return hierro::Ok();
    });

    while (app->poll()) {
      RETURN_IF_ERROR(app->render_frame());
    }
    return hierro::Ok();
  }

  std::unique_ptr<hierro::Application> app;
};

int main() {
  Application app;
  EXIT_IF_ERROR(app.run());
}

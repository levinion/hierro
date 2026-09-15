// Glider advances 4 generations through the even/odd ping-pong and must
// translate (+1,+1) pixel-for-pixel.
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include <cstdint>

#include "check.hpp"

namespace {

// Mirrors life_test.slang Push (std430, 24 bytes).
struct LifePush {
  uint32_t src_img;
  uint32_t dst_img;
  uint32_t width;
  uint32_t height;
  uint32_t init;
  uint32_t step;
};

hierro::Status run() {
  constexpr uint32_t W = 16, H = 16;

  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(W, H)));
  ASSIGN_OR_RETURN(auto r, hierro::Renderer::init(*canvas));
  hierro::RenderGraph& g = r->graph();

  auto state_a = g.add_storage_target(hierro::Format::eR8G8B8A8Unorm);
  auto state_b = g.add_storage_target(hierro::Format::eR8G8B8A8Unorm);

  int frame = 0;
  // src/dst by value ([&] would dangle: they die when the outer lambda returns).
  auto life_step = [&](hierro::ImageId src, hierro::ImageId dst) {
    return [src, dst, &frame](hierro::RenderContext& ctx) -> hierro::Status {
      ASSIGN_OR_RETURN(auto s, ctx.sampled(src));
      ASSIGN_OR_RETURN(uint32_t d, ctx.storage(dst));
      ctx.push_data(
        LifePush {
          s.image,
          d,
          ctx.extent.width,
          ctx.extent.height,
          frame == 0 ? 2u : 0u,
          frame == 0 ? 0u : 1u,
        }
      );
      RETURN_IF_ERROR(ctx.dispatch_2d(ctx.extent.width, ctx.extent.height, 8, 8));
      return hierro::Ok();
    };
  };

  auto& even = g.add_pass("life_even").read(state_a).write(state_b);
  RETURN_IF_ERROR(even.attach_compute_pipeline("shaders/life_test.spv"));
  even.on_execute(life_step(state_a, state_b));

  auto& odd = g.add_pass("life_odd").read(state_b).write(state_a);
  RETURN_IF_ERROR(odd.attach_compute_pipeline("shaders/life_test.spv"));
  odd.on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
    RETURN_IF_ERROR(life_step(state_b, state_a)(ctx));
    frame++;
    return hierro::Ok();
  });

  for (int i = 0; i < 3; i++) {
    RETURN_IF_ERROR(r->render_frame());
  }

  ASSIGN_OR_RETURN(auto px, r->readback<uint8_t>(state_a));
  if (px.size() != W * H * 4) {
    return hierro::Internal("readback size mismatch");
  }
  constexpr uint32_t want[5][2] = { { 2, 1 }, { 3, 2 }, { 1, 3 }, { 2, 3 }, { 3, 3 } };
  bool alive[W][H] = {};
  uint32_t count = 0;
  bool binary = true;
  for (uint32_t y = 0; y < H; y++) {
    for (uint32_t x = 0; x < W; x++) {
      uint8_t v = px[(y * W + x) * 4];
      if (v != 0 && v != 255) {
        binary = false;
      }
      alive[x][y] = (v == 255);
      count += (v == 255) ? 1 : 0;
    }
  }
  test::check(binary, "cells stay binary");
  test::check(count == 5, "glider still 5 cells");
  bool placed = count == 5;
  for (const auto& [x, y] : want) {
    placed = placed && alive[x][y];
  }
  test::check(placed, "glider translated (+1,+1) after 4 generations");
  return hierro::Ok();
}

// Soup (init==1) must stay bounded and keep evolving.
hierro::Status
count_alive(hierro::Renderer& r, hierro::ImageId id, uint32_t w, uint32_t h, uint32_t& out) {
  ASSIGN_OR_RETURN(auto px, r.readback<uint8_t>(id));
  if (px.size() != size_t(w) * h * 4) {
    return hierro::Internal("readback size mismatch");
  }
  uint32_t n = 0;
  for (uint32_t y = 0; y < h; y++) {
    for (uint32_t x = 0; x < w; x++) {
      uint8_t v = px[(y * w + x) * 4];
      if (v != 0 && v != 255) {
        return hierro::Internal("non-binary cell");
      }
      n += (v == 255) ? 1 : 0;
    }
  }
  out = n;
  return hierro::Ok();
}

hierro::Status run_soup() {
  constexpr uint32_t W = 32, H = 32;

  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(W, H)));
  ASSIGN_OR_RETURN(auto r, hierro::Renderer::init(*canvas));
  hierro::RenderGraph& g = r->graph();

  auto state_a = g.add_storage_target(hierro::Format::eR8G8B8A8Unorm);
  auto state_b = g.add_storage_target(hierro::Format::eR8G8B8A8Unorm);

  int frame = 0;
  auto life_step = [&](hierro::ImageId src, hierro::ImageId dst) {
    return [src, dst, &frame](hierro::RenderContext& ctx) -> hierro::Status {
      ASSIGN_OR_RETURN(auto s2, ctx.sampled(src));
      ASSIGN_OR_RETURN(uint32_t d2, ctx.storage(dst));
      ctx.push_data(
        LifePush {
          s2.image,
          d2,
          ctx.extent.width,
          ctx.extent.height,
          frame == 0 ? 1u : 0u,
          frame == 0 ? 0u : 1u,
        }
      );
      RETURN_IF_ERROR(ctx.dispatch_2d(ctx.extent.width, ctx.extent.height, 8, 8));
      return hierro::Ok();
    };
  };

  auto& even = g.add_pass("soup_even").read(state_a).write(state_b);
  RETURN_IF_ERROR(even.attach_compute_pipeline("shaders/life_test.spv"));
  even.on_execute(life_step(state_a, state_b));

  auto& odd = g.add_pass("soup_odd").read(state_b).write(state_a);
  RETURN_IF_ERROR(odd.attach_compute_pipeline("shaders/life_test.spv"));
  odd.on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
    RETURN_IF_ERROR(life_step(state_b, state_a)(ctx));
    frame++;
    return hierro::Ok();
  });

  RETURN_IF_ERROR(r->render_frame()); // frame 0: seed soup
  uint32_t gen0 = 0;
  RETURN_IF_ERROR(count_alive(*r, state_a, W, H, gen0));
  test::check(gen0 > 0 && gen0 < W * H, "soup seeded nontrivially");

  RETURN_IF_ERROR(r->render_frame());
  RETURN_IF_ERROR(r->render_frame()); // +4 generations
  uint32_t gen4 = 0;
  RETURN_IF_ERROR(count_alive(*r, state_a, W, H, gen4));
  test::check(gen4 > 0 && gen4 < W * H, "soup stays alive and bounded");
  test::check(gen4 != gen0, "soup population evolves");
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run());
  EXIT_IF_ERROR(run_soup());
  return test::report();
}

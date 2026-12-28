#include "hierro/hierro.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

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

  HIERRO_ASSIGN_OR_RETURN(auto r, hierro::Renderer::init_headless({ W, H }));
  hierro::RenderGraph& g = r->graph();

  auto state_a = g.add_storage_target(hierro::Format::eR8G8B8A8Unorm);
  auto state_b = g.add_storage_target(hierro::Format::eR8G8B8A8Unorm);

  int frame = 0;
  // src/dst by value ([&] would dangle: they die when the outer lambda returns).
  auto life_step = [&](hierro::ImageId src, hierro::ImageId dst) {
    return [src, dst, &frame](hierro::RenderContext& ctx) -> hierro::Status {
      HIERRO_ASSIGN_OR_RETURN(auto s, ctx.sampled(src));
      HIERRO_ASSIGN_OR_RETURN(uint32_t d, ctx.storage(dst));
      ctx.push_data(
        LifePush {
          s.image,
          d,
          ctx.extent().width,
          ctx.extent().height,
          frame == 0 ? 2u : 0u,
          frame == 0 ? 0u : 1u,
        }
      );
      HIERRO_RETURN_IF_ERROR(ctx.dispatch_2d(ctx.extent().width, ctx.extent().height, 8, 8));
      return hierro::Ok();
    };
  };

  auto& even = g.add_pass("life_even").read(state_a).write(state_b);
  HIERRO_RETURN_IF_ERROR(even.attach_compute_pipeline("shaders/life_test.spv"));
  even.on_execute(life_step(state_a, state_b));

  auto& odd = g.add_pass("life_odd").read(state_b).write(state_a);
  HIERRO_RETURN_IF_ERROR(odd.attach_compute_pipeline("shaders/life_test.spv"));
  odd.on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
    HIERRO_RETURN_IF_ERROR(life_step(state_b, state_a)(ctx));
    frame++;
    return hierro::Ok();
  });

  for (int i = 0; i < 3; i++) {
    HIERRO_RETURN_IF_ERROR(r->render_frame());
  }

  HIERRO_ASSIGN_OR_RETURN(auto px, r->readback<uint8_t>(state_a));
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

hierro::Status
count_alive(hierro::Renderer& r, hierro::ImageId id, uint32_t w, uint32_t h, uint32_t& out) {
  HIERRO_ASSIGN_OR_RETURN(auto px, r.readback<uint8_t>(id));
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

hierro::Status run_imported_texture() {
  constexpr uint32_t W = 8, H = 8;
  HIERRO_ASSIGN_OR_RETURN(auto r, hierro::Renderer::init_headless({ W, H }));

  std::vector<uint8_t> pixels(W * H * 4, 255);
  hierro::TextureDesc desc { W, H, hierro::Format::eR8G8B8A8Unorm, pixels.data() };
  HIERRO_ASSIGN_OR_RETURN(auto texture, hierro::Texture::create(*r, desc));
  HIERRO_ASSIGN_OR_RETURN(
    auto owned_texture_handle,
    r->resources().add_texture("white", std::move(texture))
  );
  auto* owned_texture = r->resources().get(owned_texture_handle);
  if (!owned_texture) {
    return hierro::Internal("imported texture handle failed to resolve");
  }
  auto imported = r->graph().add_texture("white", *owned_texture);
  auto output = r->graph().add_storage_target(hierro::Format::eR8G8B8A8Unorm);

  auto& pass = r->graph().add_pass("sample_imported").read(imported).write(output);
  HIERRO_RETURN_IF_ERROR(pass.attach_compute_pipeline("shaders/life_test.spv"));
  pass.on_execute([imported, output](hierro::RenderContext& ctx) -> hierro::Status {
    HIERRO_ASSIGN_OR_RETURN(auto src, ctx.sampled(imported));
    HIERRO_ASSIGN_OR_RETURN(uint32_t dst, ctx.storage(output));
    ctx.push_data(LifePush { src.image, dst, ctx.extent().width, ctx.extent().height, 0, 1 });
    return ctx.dispatch_2d(ctx.extent().width, ctx.extent().height, 8, 8);
  });
  auto probe = r->graph().add_storage_target(hierro::Format::eR8G8B8A8Unorm);
  auto& read_pass = r->graph().add_pass("read_output").read(output).write(probe);
  HIERRO_RETURN_IF_ERROR(read_pass.attach_compute_pipeline("shaders/life_test.spv"));
  read_pass.on_execute([output, probe](hierro::RenderContext& ctx) -> hierro::Status {
    HIERRO_ASSIGN_OR_RETURN(auto src, ctx.sampled(output));
    HIERRO_ASSIGN_OR_RETURN(uint32_t dst, ctx.storage(probe));
    ctx.push_data(LifePush { src.image, dst, ctx.extent().width, ctx.extent().height, 0, 1 });
    return ctx.dispatch_2d(ctx.extent().width, ctx.extent().height, 8, 8);
  });

  HIERRO_RETURN_IF_ERROR(r->render_frame());
  // Readback must see the earlier shader write, not just the last shader read.
  HIERRO_ASSIGN_OR_RETURN(auto px, r->readback<uint8_t>(output));
  bool correct = px.size() == size_t(W) * H * 4;
  for (uint32_t y = 0; y < H && correct; y++) {
    for (uint32_t x = 0; x < W; x++) {
      bool corner = (x == 0 || x == W - 1) && (y == 0 || y == H - 1);
      uint8_t expected = corner ? 255 : 0;
      size_t i = (size_t(y) * W + x) * 4;
      if (px[i] != expected || px[i + 1] != expected || px[i + 2] != expected || px[i + 3] != 255) {
        correct = false;
        break;
      }
    }
  }
  test::check(correct, "imported texture and write->shader-read->readback are correct");
  HIERRO_RETURN_IF_ERROR(r->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto after_readback, r->readback<uint8_t>(output));
  test::check(after_readback == px, "render after readback keeps the expected image contents");
  std::fill(pixels.begin(), pixels.end(), 0);
  std::array uploads { hierro::TextureUpload { owned_texture, pixels.data() } };
  HIERRO_RETURN_IF_ERROR(r->upload_textures(uploads));
  HIERRO_RETURN_IF_ERROR(r->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto updated, r->readback<uint8_t>(output));
  bool black = updated.size() == size_t(W) * H * 4;
  for (size_t i = 0; black && i < updated.size(); i += 4) {
    black = updated[i] == 0 && updated[i + 1] == 0 && updated[i + 2] == 0 && updated[i + 3] == 255;
  }
  test::check(black, "re-uploaded texture can be sampled on the next frame");
  return hierro::Ok();
}

hierro::Status run_procedural_checker_texture() {
  constexpr uint32_t W = 8, H = 8;
  HIERRO_ASSIGN_OR_RETURN(auto r, hierro::Renderer::init_headless({ W, H }));

  std::vector<uint8_t> pixels(size_t(W) * H * 4);
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      const bool bright = ((x ^ y) & 1u) != 0u;
      const uint8_t value = bright ? 230 : 32;
      const size_t index = (size_t(y) * W + x) * 4;
      pixels[index + 0] = value;
      pixels[index + 1] = bright ? 160 : 48;
      pixels[index + 2] = bright ? 64 : 200;
      pixels[index + 3] = 255;
    }
  }

  hierro::TextureDesc desc { W, H, hierro::Format::eR8G8B8A8Unorm, pixels.data() };
  HIERRO_ASSIGN_OR_RETURN(auto texture, hierro::Texture::create(*r, desc));
  HIERRO_ASSIGN_OR_RETURN(
    auto owned_texture_handle,
    r->resources().add_texture("checker", std::move(texture))
  );
  auto* owned_texture = r->resources().get(owned_texture_handle);
  if (!owned_texture) {
    return hierro::Internal("checker texture handle failed to resolve");
  }
  auto imported = r->graph().add_texture("checker", *owned_texture);
  auto output = r->graph().add_storage_target(hierro::Format::eR8G8B8A8Unorm);
  auto& pass = r->graph().add_pass("read_imported_checker").read(imported).write(output);
  HIERRO_RETURN_IF_ERROR(pass.attach_compute_pipeline("shaders/mip_read.spv"));
  pass.on_execute([imported, output](hierro::RenderContext& ctx) -> hierro::Status {
    HIERRO_ASSIGN_OR_RETURN(auto sampled, ctx.sampled(imported));
    HIERRO_ASSIGN_OR_RETURN(auto storage, ctx.storage(output));
    struct Push {
      uint32_t src, dst, width, height;
    };
    ctx.push_data(Push { sampled.image, storage, ctx.extent().width, ctx.extent().height });
    return ctx.dispatch_2d(ctx.extent().width, ctx.extent().height, 8, 8);
  });
  HIERRO_RETURN_IF_ERROR(r->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto px, r->readback<uint8_t>(output));
  bool matches = px.size() == pixels.size();
  for (size_t i = 0; matches && i < px.size(); ++i) {
    matches = px[i] == pixels[i];
  }
  test::check(matches, "procedural checker texture is readable by compute shader");
  return hierro::Ok();
}

hierro::Status run_soup() {
  constexpr uint32_t W = 32, H = 32;

  HIERRO_ASSIGN_OR_RETURN(auto r, hierro::Renderer::init_headless({ W, H }));
  hierro::RenderGraph& g = r->graph();

  auto state_a = g.add_storage_target(hierro::Format::eR8G8B8A8Unorm);
  auto state_b = g.add_storage_target(hierro::Format::eR8G8B8A8Unorm);

  int frame = 0;
  auto life_step = [&](hierro::ImageId src, hierro::ImageId dst) {
    return [src, dst, &frame](hierro::RenderContext& ctx) -> hierro::Status {
      HIERRO_ASSIGN_OR_RETURN(auto s2, ctx.sampled(src));
      HIERRO_ASSIGN_OR_RETURN(uint32_t d2, ctx.storage(dst));
      ctx.push_data(
        LifePush {
          s2.image,
          d2,
          ctx.extent().width,
          ctx.extent().height,
          frame == 0 ? 1u : 0u,
          frame == 0 ? 0u : 1u,
        }
      );
      HIERRO_RETURN_IF_ERROR(ctx.dispatch_2d(ctx.extent().width, ctx.extent().height, 8, 8));
      return hierro::Ok();
    };
  };

  auto& even = g.add_pass("soup_even").read(state_a).write(state_b);
  HIERRO_RETURN_IF_ERROR(even.attach_compute_pipeline("shaders/life_test.spv"));
  even.on_execute(life_step(state_a, state_b));

  auto& odd = g.add_pass("soup_odd").read(state_b).write(state_a);
  HIERRO_RETURN_IF_ERROR(odd.attach_compute_pipeline("shaders/life_test.spv"));
  odd.on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
    HIERRO_RETURN_IF_ERROR(life_step(state_b, state_a)(ctx));
    frame++;
    return hierro::Ok();
  });

  HIERRO_RETURN_IF_ERROR(r->render_frame()); // frame 0: seed soup
  uint32_t gen0 = 0;
  HIERRO_RETURN_IF_ERROR(count_alive(*r, state_a, W, H, gen0));
  test::check(gen0 > 0 && gen0 < W * H, "soup seeded nontrivially");

  HIERRO_RETURN_IF_ERROR(r->render_frame());
  HIERRO_RETURN_IF_ERROR(r->render_frame()); // +4 generations
  uint32_t gen4 = 0;
  HIERRO_RETURN_IF_ERROR(count_alive(*r, state_a, W, H, gen4));
  test::check(gen4 > 0 && gen4 < W * H, "soup stays alive and bounded");
  test::check(gen4 != gen0, "soup population evolves");
  return hierro::Ok();
}

} // namespace

int suite_life() {
  HIERRO_EXIT_IF_ERROR(run());
  HIERRO_EXIT_IF_ERROR(run_imported_texture());
  HIERRO_EXIT_IF_ERROR(run_procedural_checker_texture());
  HIERRO_EXIT_IF_ERROR(run_soup());
  return 0;
}

// Compute dispatch through a headless renderer, verified from a
// host-mapped storage buffer addressed through push data.
#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include <algorithm>
#include <cstdint>
#include <vulkan/vulkan.hpp>

#include "check.hpp"

namespace {

// Mirrors fill.slang Push (device address + dims, 16 bytes both sides).
struct FillPush {
  hierro::GpuAddress out_buf;
  uint32_t width;
  uint32_t height;
};

hierro::Status run() {
  constexpr uint32_t W = 64, H = 64;

  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(W, H)));
  ASSIGN_OR_RETURN(auto r, hierro::Renderer::init(*canvas));

  ASSIGN_OR_RETURN(
    auto buf,
    hierro::Buffer::init(
      *r,
      vk::BufferCreateInfo()
        .setSize(W * H * sizeof(uint32_t))
        .setUsage(
          vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress
        )
    )
  );
  std::ranges::fill(buf->mapped(), uint8_t(0));

  auto& pass = r->graph().add_pass("fill");
  RETURN_IF_ERROR(pass.attach_compute_pipeline("shaders/fill.spv"));
  hierro::GpuAddress addr = buf->get_address();
  pass.on_execute([addr](hierro::RenderContext& ctx) -> hierro::Status {
    ctx.push_data(FillPush { addr, W, H });
    RETURN_IF_ERROR(ctx.dispatch_2d(W, H, 8, 8));
    return hierro::Ok();
  });

  RETURN_IF_ERROR(r->render_frame());
  RETURN_IF_ERROR(buf->invalidate());

  bool ok = true;
  auto* px = reinterpret_cast<uint32_t*>(buf->mapped().data());
  for (uint32_t y = 0; y < H && ok; y++) {
    for (uint32_t x = 0; x < W; x++) {
      if (px[y * W + x] != y * 100000u + x) {
        printf("  mismatch at (%u, %u): got %u, want %u\n", x, y, px[y * W + x], y * 100000u + x);
        ok = false;
        break;
      }
    }
  }
  test::check(ok, "compute fill pattern");
  return hierro::Ok();
}

// Mirrors fill_image.slang Push. std430 puts `uint2 dim` at offset 8 —
// a packed {handle, w, h} would shift dim and silently kill every thread.
struct FillImagePush {
  uint32_t out_img;
  uint32_t _pad = 0;
  uint32_t width;
  uint32_t height;
};

hierro::Status run_storage_image() {
  constexpr uint32_t W = 64, H = 64;

  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(W, H)));
  ASSIGN_OR_RETURN(auto r, hierro::Renderer::init(*canvas));

  auto storage = r->graph().add_storage_target(hierro::Format::eR8G8B8A8Unorm);

  auto& pass = r->graph().add_pass("fill_image");
  pass.write(storage);
  RETURN_IF_ERROR(pass.attach_compute_pipeline("shaders/fill_image.spv"));
  pass.on_execute([storage](hierro::RenderContext& ctx) -> hierro::Status {
    ASSIGN_OR_RETURN(uint32_t handle, ctx.storage(storage));
    ctx.push_data(FillImagePush { handle, 0, W, H });
    RETURN_IF_ERROR(ctx.dispatch_2d(W, H, 8, 8));
    return hierro::Ok();
  });

  RETURN_IF_ERROR(r->render_frame());
  ASSIGN_OR_RETURN(auto px, r->readback<uint8_t>(storage));
  if (px.size() != W * H * 4) {
    return hierro::Internal("readback size mismatch");
  }
  bool ok = true;
  for (uint32_t y = 0; y < H && ok; y++) {
    for (uint32_t x = 0; x < W; x++) {
      uint8_t c = ((x + y) & 1) ? 255 : 0;
      size_t i = (y * W + x) * 4;
      if (px[i] != c || px[i + 1] != 255 - c || px[i + 2] != 255 || px[i + 3] != 255) {
        printf(
          "  mismatch at (%u, %u): got %u %u %u %u\n",
          x,
          y,
          px[i],
          px[i + 1],
          px[i + 2],
          px[i + 3]
        );
        ok = false;
        break;
      }
    }
  }
  test::check(ok, "compute storage-image pattern");
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run());
  EXIT_IF_ERROR(run_storage_image());
  return test::report();
}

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
  const vk::Buffer raw_buffer = buf->buffer;
  const vk::DeviceSize buffer_size = buf->size();
  pass.on_execute([addr, raw_buffer, buffer_size](hierro::RenderContext& ctx) -> hierro::Status {
    ctx.push_data(FillPush { addr, W, H });
    RETURN_IF_ERROR(ctx.dispatch_2d(W, H, 8, 8));
    const auto host_read = vk::BufferMemoryBarrier2()
                             .setSrcStageMask(vk::PipelineStageFlagBits2::eComputeShader)
                             .setSrcAccessMask(vk::AccessFlagBits2::eShaderWrite)
                             .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
                             .setDstAccessMask(vk::AccessFlagBits2::eHostRead)
                             .setBuffer(raw_buffer)
                             .setOffset(0)
                             .setSize(buffer_size);
    ctx.cmd.pipelineBarrier2(vk::DependencyInfo().setBufferMemoryBarriers(host_read));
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

hierro::Status run_usage_validation() {
  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(8, 8)));
  ASSIGN_OR_RETURN(auto r, hierro::Renderer::init(*canvas));
  auto target = r->graph().add_color_target();
  auto& pass = r->graph().add_pass("invalid_storage_write").write(target);
  RETURN_IF_ERROR(pass.attach_compute_pipeline("shaders/fill.spv"));
  auto status = r->render_frame();
  test::check(
    !status && status.error().code == hierro::Code::InvalidArgument,
    "compute pass cannot write a non-storage image"
  );
  return hierro::Ok();
}

hierro::Status run_failed_frame() {
  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(8, 8)));
  ASSIGN_OR_RETURN(auto r, hierro::Renderer::init(*canvas));
  auto target = r->graph().add_color_target();
  auto& pass = r->graph().add_pass("intentional_failure").write(target);
  pass.clear_color(1, 0, 0, 1);
  bool first_call = true;
  pass.on_execute([&](hierro::RenderContext&) -> hierro::Status {
    if (first_call) {
      first_call = false;
      return hierro::Internal("intentional callback failure");
    }
    return hierro::Ok();
  });

  auto first = r->render_frame();
  test::check(
    !first && first.error().code == hierro::Code::Internal,
    "failed frame returns the callback error"
  );
  RETURN_IF_ERROR(r->render_frame());
  ASSIGN_OR_RETURN(auto px, r->readback<uint8_t>(target));
  bool red = px.size() == 8 * 8 * 4;
  for (size_t i = 0; red && i < px.size(); i += 4) {
    red = px[i] == 255 && px[i + 1] == 0 && px[i + 2] == 0 && px[i + 3] == 255;
  }
  test::check(red, "failed headless frame can retry without stale graph state or fence hang");
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run());
  EXIT_IF_ERROR(run_storage_image());
  EXIT_IF_ERROR(run_usage_validation());
  EXIT_IF_ERROR(run_failed_frame());
  return test::report();
}

#include "hierro/hierro.hpp"
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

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

  hierro::BufferDesc buffer_desc;
  buffer_desc.size = W * H * sizeof(uint32_t);
  buffer_desc.usage = hierro::BufferUsage::eStorage | hierro::BufferUsage::eDeviceAddress;
  buffer_desc.host_visible = true;
  buffer_desc.host_random_access = true;
  ASSIGN_OR_RETURN(auto buf, hierro::Buffer::create(*r, buffer_desc));
  std::ranges::fill(buf->mapped(), uint8_t(0));

  auto& pass = r->graph().add_pass("fill");
  RETURN_IF_ERROR(pass.attach_compute_pipeline("shaders/fill.spv"));
  hierro::GpuAddress addr = buf->address();
  auto* buffer = buf.get();
  pass.on_execute([addr, buffer](hierro::RenderContext& ctx) -> hierro::Status {
    ctx.push_data(FillPush { addr, W, H });
    RETURN_IF_ERROR(ctx.dispatch_2d(W, H, 8, 8));
    return ctx.host_read(*buffer);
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

struct BufferCopyPush {
  hierro::GpuAddress src;
  hierro::GpuAddress dst;
  uint32_t width;
  uint32_t height;
};

hierro::Status run_buffer_dependencies() {
  constexpr uint32_t W = 32, H = 32;

  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(W, H)));
  ASSIGN_OR_RETURN(auto r, hierro::Renderer::init(*canvas));

  hierro::BufferDesc buffer_desc;
  buffer_desc.size = W * H * sizeof(uint32_t);
  buffer_desc.usage = hierro::BufferUsage::eStorage | hierro::BufferUsage::eDeviceAddress;
  buffer_desc.host_visible = true;
  buffer_desc.host_random_access = true;
  ASSIGN_OR_RETURN(auto src, hierro::Buffer::create(*r, buffer_desc));
  ASSIGN_OR_RETURN(auto dst, hierro::Buffer::create(*r, buffer_desc));
  std::ranges::fill(src->mapped(), uint8_t(0));
  std::ranges::fill(dst->mapped(), uint8_t(0));

  auto& graph = r->graph();
  auto src_id = graph.add_buffer("src", *src);
  auto dst_id = graph.add_buffer("dst", *dst);

  std::vector<std::string> order;
  auto* src_buffer = src.get();
  auto* dst_buffer = dst.get();
  auto& fill = graph.add_pass("buffer_fill").write_buffer(src_id);
  RETURN_IF_ERROR(fill.attach_compute_pipeline("shaders/fill.spv"));
  fill.on_execute([&, src_buffer](hierro::RenderContext& ctx) -> hierro::Status {
    order.push_back("fill");
    ctx.push_data(FillPush { src_buffer->address(), W, H });
    return ctx.dispatch_2d(W, H, 8, 8);
  });

  auto& copy = graph.add_pass("buffer_copy").read_buffer(src_id).write_buffer(dst_id);
  RETURN_IF_ERROR(copy.attach_compute_pipeline("shaders/buffer_copy.spv"));
  copy.on_execute([&, src_buffer, dst_buffer](hierro::RenderContext& ctx) -> hierro::Status {
    order.push_back("copy");
    ctx.push_data(BufferCopyPush { src_buffer->address(), dst_buffer->address(), W, H });
    RETURN_IF_ERROR(ctx.dispatch_2d(W, H, 8, 8));
    return ctx.host_read(*dst_buffer);
  });
  graph.add_pass("buffer_orphan").on_execute([&](hierro::RenderContext&) -> hierro::Status {
    order.push_back("orphan");
    return hierro::Ok();
  });
  graph.export_buffer(dst_id);

  RETURN_IF_ERROR(r->render_frame());
  test::check(
    order == std::vector<std::string>({ "fill", "copy" }),
    "buffer RAW dependency keeps producer before consumer"
  );

  RETURN_IF_ERROR(dst->invalidate());
  bool ok = true;
  auto* px = reinterpret_cast<const uint32_t*>(dst->mapped().data());
  for (uint32_t y = 0; y < H && ok; y++) {
    for (uint32_t x = 0; x < W; x++) {
      const uint32_t expected = y * 100000u + x + 1u;
      if (px[y * W + x] != expected) {
        printf("  buffer mismatch at (%u, %u): got %u, want %u\n", x, y, px[y * W + x], expected);
        ok = false;
        break;
      }
    }
  }
  test::check(ok, "buffer dependency barrier preserves compute results");
  return hierro::Ok();
}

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
  EXIT_IF_ERROR(run_buffer_dependencies());
  EXIT_IF_ERROR(run_storage_image());
  EXIT_IF_ERROR(run_usage_validation());
  EXIT_IF_ERROR(run_failed_frame());
  return test::report();
}

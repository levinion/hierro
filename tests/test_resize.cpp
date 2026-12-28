#include "hierro/hierro.hpp"
#include <cstdint>
#include <vector>

#include "check.hpp"

namespace {

// Mirrors fill_image.slang Push (std430: uint2 dim at offset 8, 16 bytes).
struct FillPush {
  uint32_t img;
  uint32_t _pad = 0;
  uint32_t w;
  uint32_t h;
};

bool is_red(const std::vector<uint8_t>& px) {
  for (size_t i = 0; i < px.size(); i += 4) {
    if (px[i] != 255 || px[i + 1] != 0 || px[i + 2] != 0 || px[i + 3] != 255) {
      return false;
    }
  }
  return true;
}

bool is_checker(const std::vector<uint8_t>& px, uint32_t w, uint32_t h) {
  if (px.size() != size_t(w) * h * 4) {
    return false;
  }
  for (uint32_t y = 0; y < h; y++) {
    for (uint32_t x = 0; x < w; x++) {
      uint8_t c = ((x + y) & 1) ? 255 : 0;
      size_t i = (size_t(y) * w + x) * 4;
      if (px[i] != c || px[i + 1] != 255 - c || px[i + 2] != 255 || px[i + 3] != 255) {
        return false;
      }
    }
  }
  return true;
}

hierro::Status check_frame(
  hierro::Renderer& r,
  hierro::ImageId color,
  hierro::ImageId storage,
  uint32_t w,
  uint32_t h,
  const char* name
) {
  HIERRO_RETURN_IF_ERROR(r.render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto snap, r.readback_image(color));
  test::check(snap.width == w && snap.height == h && is_red(snap.pixels), name);
  HIERRO_ASSIGN_OR_RETURN(auto px, r.readback<uint8_t>(storage));
  test::check(is_checker(px, w, h), name);
  return hierro::Ok();
}

hierro::Status run_resize_before_first_frame() {
  HIERRO_ASSIGN_OR_RETURN(auto r, hierro::Renderer::init_headless({ 64, 64 }));
  auto color = r->graph().add_color_target();
  auto& clear = r->graph().add_pass("clear").write(color);
  clear.clear_color(1.f, 0.f, 0.f, 1.f);

  HIERRO_RETURN_IF_ERROR(r->resize_headless({ 48, 32 }));
  HIERRO_RETURN_IF_ERROR(r->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto readback, r->readback_image(color));
  test::check(
    readback.width == 48 && readback.height == 32 && is_red(readback.pixels),
    "resize before first frame updates target extent"
  );
  return hierro::Ok();
}

hierro::Status run() {
  HIERRO_ASSIGN_OR_RETURN(auto r, hierro::Renderer::init_headless({ 64, 64 }));
  hierro::RenderGraph& g = r->graph();

  auto color = g.add_color_target();
  auto storage = g.add_storage_target(hierro::Format::eR8G8B8A8Unorm);

  auto& clear = g.add_pass("clear").write(color);
  clear.clear_color(1.f, 0.f, 0.f, 1.f);
  clear.on_execute([](hierro::RenderContext&) -> hierro::Status { return hierro::Ok(); });

  auto& fill = g.add_pass("fill").write(storage);
  HIERRO_RETURN_IF_ERROR(fill.attach_compute_pipeline("shaders/fill_image.spv"));
  fill.on_execute([storage](hierro::RenderContext& ctx) -> hierro::Status {
    HIERRO_ASSIGN_OR_RETURN(uint32_t handle, ctx.storage(storage));
    ctx.push_data(FillPush { handle, 0, ctx.extent().width, ctx.extent().height });
    HIERRO_RETURN_IF_ERROR(ctx.dispatch_2d(ctx.extent().width, ctx.extent().height, 8, 8));
    return hierro::Ok();
  });

  HIERRO_RETURN_IF_ERROR(check_frame(*r, color, storage, 64, 64, "initial 64x64"));

  HIERRO_RETURN_IF_ERROR(r->resize_headless({ 48, 32 }));
  HIERRO_RETURN_IF_ERROR(check_frame(*r, color, storage, 48, 32, "resized 48x32"));

  HIERRO_RETURN_IF_ERROR(r->resize_headless({ 80, 50 }));
  HIERRO_RETURN_IF_ERROR(check_frame(*r, color, storage, 80, 50, "resized 80x50"));

  return hierro::Ok();
}

} // namespace

int suite_resize() {
  HIERRO_EXIT_IF_ERROR(run());
  HIERRO_EXIT_IF_ERROR(run_resize_before_first_frame());
  return 0;
}

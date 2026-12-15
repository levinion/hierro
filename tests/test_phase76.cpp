#include "hierro/hierro.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

#include "check.hpp"

namespace {

struct MipReadPush {
  uint32_t src_img;
  uint32_t dst_img;
  uint32_t width;
  uint32_t height;
};

void set_pixel(std::span<uint8_t> pixels, uint32_t width, uint32_t x, uint32_t y,
               const std::array<uint8_t, 4>& color) {
  const size_t index = (size_t(y) * width + x) * 4;
  for (size_t channel = 0; channel < 4; ++channel) {
    pixels[index + channel] = color[channel];
  }
}

std::array<uint8_t, 4> get_pixel(std::span<const uint8_t> pixels, uint32_t width, uint32_t x,
                                 uint32_t y) {
  const size_t index = (size_t(y) * width + x) * 4;
  return { pixels[index], pixels[index + 1], pixels[index + 2], pixels[index + 3] };
}

// Pass that copies a sampled texture texel-for-texel into a storage target
// (shaders/mip_read.spv), so texture contents reach readback unmodified.
hierro::Status add_copy_pass(hierro::Renderer& renderer, hierro::ImageId src,
                             hierro::ImageId dst, uint32_t width, uint32_t height) {
  auto& pass = renderer.graph().add_pass("phase76_copy").read(src).write(dst);
  RETURN_IF_ERROR(pass.attach_compute_pipeline("shaders/mip_read.spv"));
  pass.on_execute([src, dst, width, height](hierro::RenderContext& ctx) -> hierro::Status {
    ASSIGN_OR_RETURN(auto sampled, ctx.sampled(src));
    ASSIGN_OR_RETURN(auto storage, ctx.storage(dst));
    ctx.push_data(MipReadPush { sampled.image, storage, width, height });
    return ctx.dispatch_2d(width, height, 8, 8);
  });
  return hierro::Ok();
}

hierro::Status run_texture_regions() {
  constexpr uint32_t W = 8;
  constexpr uint32_t H = 8;
  const std::array<uint8_t, 4> background { 12, 34, 56, 255 };
  const std::array<uint8_t, 4> region_a_color { 210, 40, 10, 255 };
  const std::array<uint8_t, 4> region_b_color { 0, 180, 0, 255 };

  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));
  std::vector<uint8_t> pixels(size_t(W) * H * 4);
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      set_pixel(pixels, W, x, y, background);
    }
  }
  hierro::TextureDesc desc { W, H, hierro::Format::eR8G8B8A8Unorm, pixels.data() };
  ASSIGN_OR_RETURN(auto handle, renderer->resources().create_texture("regions", desc));
  auto* texture = renderer->resources().get(handle);
  test::check(texture != nullptr, "region texture registered");
  if (!texture) {
    return hierro::Internal("region texture handle failed to resolve");
  }

  // Region A: tightly packed 3x2 at (1, 2).
  std::vector<uint8_t> region_a_pixels(size_t(3) * 2 * 4);
  for (uint32_t y = 0; y < 2; ++y) {
    for (uint32_t x = 0; x < 3; ++x) {
      set_pixel(region_a_pixels, 3, x, y, region_a_color);
    }
  }
  // Region B: 2x3 at (5, 4) with 16-byte rows (8 bytes of texels + 0xEE pad).
  constexpr uint32_t kRegionBStride = 16;
  std::vector<uint8_t> region_b_pixels(size_t(3) * kRegionBStride, 0xEE);
  for (uint32_t y = 0; y < 3; ++y) {
    for (uint32_t x = 0; x < 2; ++x) {
      const size_t index = size_t(y) * kRegionBStride + x * 4;
      for (size_t channel = 0; channel < 4; ++channel) {
        region_b_pixels[index + channel] = region_b_color[channel];
      }
    }
  }

  const std::array<hierro::TextureRegionUpload, 3> regions {{
    hierro::TextureRegionUpload {
      .x = 1, .y = 2, .width = 3, .height = 2, .row_stride = 0,
      .pixels = region_a_pixels,
    },
    hierro::TextureRegionUpload {
      .x = 5, .y = 4, .width = 2, .height = 3, .row_stride = kRegionBStride,
      // Only the covering bytes are exposed: padding after the last row is
      // not required to be part of the span.
      .pixels = std::span<const uint8_t>(
        region_b_pixels.data(),
        size_t(2) * kRegionBStride + 2 * 4
      ),
    },
    // Zero-area entries are clean no-ops, even mixed into a real update.
    hierro::TextureRegionUpload { .x = 0, .y = 0, .width = 0, .height = 4 },
  }};
  RETURN_IF_ERROR(renderer->resources().update_texture_regions(handle, regions));

  // The Texture-level entry point agrees: empty and zero-area spans are Ok.
  test::check(
    texture->update_regions({}).has_value(), "empty region span is a clean no-op"
  );
  const std::array<hierro::TextureRegionUpload, 1> zero_area {{
    hierro::TextureRegionUpload { .x = 3, .y = 3, .width = 0, .height = 0 },
  }};
  test::check(
    texture->update_regions(zero_area).has_value(), "zero-area region is a clean no-op"
  );

  // Rejected regions must not touch the GPU texture.
  const std::array<hierro::TextureRegionUpload, 1> out_of_bounds {{
    hierro::TextureRegionUpload {
      .x = 6, .y = 0, .width = 3, .height = 2, .pixels = region_a_pixels,
    },
  }};
  auto oob_status = renderer->resources().update_texture_regions(handle, out_of_bounds);
  test::check(
    !oob_status && oob_status.error().code == hierro::Code::InvalidArgument,
    "region extending past the texture edge is rejected"
  );
  const std::array<hierro::TextureRegionUpload, 1> bad_stride {{
    hierro::TextureRegionUpload {
      .x = 0, .y = 0, .width = 2, .height = 2, .row_stride = 4, .pixels = region_a_pixels,
    },
  }};
  auto stride_status = texture->update_regions(bad_stride);
  test::check(
    !stride_status && stride_status.error().code == hierro::Code::InvalidArgument,
    "row_stride smaller than one texel row is rejected"
  );
  const std::array<hierro::TextureRegionUpload, 1> short_pixels {{
    hierro::TextureRegionUpload {
      .x = 0, .y = 0, .width = 2, .height = 2, .row_stride = 0,
      .pixels = std::span<const uint8_t>(region_a_pixels.data(), 8),
    },
  }};
  auto short_status = renderer->resources().update_texture_regions(handle, short_pixels);
  test::check(
    !short_status && short_status.error().code == hierro::Code::InvalidArgument,
    "pixel data too small for the region is rejected"
  );
  auto stale_status = renderer->resources().update_texture_regions(
    hierro::TextureHandle {}, regions
  );
  test::check(
    !stale_status && stale_status.error().code == hierro::Code::NotFound,
    "region update with an invalid handle returns NotFound"
  );

  const auto imported = renderer->graph().add_texture("regions", *texture);
  const auto output = renderer->graph().add_storage_target(
    hierro::Format::eR8G8B8A8Unorm, { W, H }
  );
  RETURN_IF_ERROR(add_copy_pass(*renderer, imported, output, W, H));
  RETURN_IF_ERROR(renderer->render_frame());
  ASSIGN_OR_RETURN(auto readback, renderer->readback<uint8_t>(output));

  bool matches = readback.size() == size_t(W) * H * 4;
  for (uint32_t y = 0; y < H && matches; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      std::array<uint8_t, 4> expected = background;
      if (x >= 1 && x < 4 && y >= 2 && y < 4) {
        expected = region_a_color;
      } else if (x >= 5 && x < 7 && y >= 4 && y < 7) {
        expected = region_b_color;
      }
      if (get_pixel(readback, W, x, y) != expected) {
        const auto got = get_pixel(readback, W, x, y);
        printf(
          "  region pixel (%u,%u): got {%u,%u,%u,%u} want {%u,%u,%u,%u}\n",
          x,
          y,
          got[0],
          got[1],
          got[2],
          got[3],
          expected[0],
          expected[1],
          expected[2],
          expected[3]
        );
        matches = false;
        break;
      }
    }
  }
  test::check(
    matches, "both regions (tight + padded stride) land and background is untouched"
  );
  return hierro::Ok();
}

hierro::Status run_deferred_release() {
  constexpr uint64_t kTimeoutNs = 5'000'000'000ULL;
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));

  test::check(
    renderer->last_submitted_serial() == 0, "no serials before the first frame"
  );
  RETURN_IF_ERROR(renderer->render_frame());
  const uint64_t first_serial = renderer->last_submitted_serial();
  test::check(first_serial > 0, "first submission gets a serial");
  RETURN_IF_ERROR(renderer->render_frame());
  const uint64_t serial = renderer->last_submitted_serial();
  test::check(serial > first_serial, "serials increase monotonically");

  // Re-entrant release: the outer callback schedules another release.
  bool outer_ran = false;
  bool inner_ran = false;
  renderer->defer_release(serial, [&]() {
    outer_ran = true;
    renderer->defer_release(serial, [&]() { inner_ran = true; });
  });
  test::check(!outer_ran && !inner_ran, "callbacks stay queued until collection");
  RETURN_IF_ERROR(renderer->wait_serial(serial, kTimeoutNs));
  test::check(outer_ran, "wait_serial runs the deferred callback");
  test::check(inner_ran, "re-entrant defer_release also runs");

  // Single-argument form defaults to the last submitted serial.
  bool default_ran = false;
  renderer->defer_release([&]() { default_ran = true; });
  RETURN_IF_ERROR(renderer->wait_serial(renderer->last_submitted_serial(), kTimeoutNs));
  test::check(default_ran, "defer_release(callback) uses the last submitted serial");

  // Serial 0 is already complete and collectable.
  bool zero_ran = false;
  renderer->defer_release(0, [&]() { zero_ran = true; });
  const size_t collected = renderer->collect_released();
  test::check(collected == 1 && zero_ran, "collect_released runs a serial-0 callback once");
  test::check(renderer->collect_released() == 0, "collect_released is empty afterwards");
  test::check(
    renderer->wait_serial(0, 0).has_value(), "wait_serial(0) is an immediate no-op success"
  );

  // A serial that has not been submitted yet times out and stays queued.
  bool future_ran = false;
  const uint64_t future_serial = serial + 100;
  renderer->defer_release(future_serial, [&]() { future_ran = true; });
  auto timeout_status = renderer->wait_serial(future_serial, 0);
  test::check(
    !timeout_status && timeout_status.error().code == hierro::Code::DeadlineExceeded,
    "waiting on a future serial with no budget returns DeadlineExceeded"
  );
  test::check(!future_ran, "timed-out wait does not run the callback");
  test::check(renderer->collect_released() == 0, "future callback is not collectable yet");
  test::check(!future_ran, "future callback stays queued after a dry collect");

  // Submitting through the future serial makes it collectable.
  for (uint64_t i = serial; i < future_serial; ++i) {
    RETURN_IF_ERROR(renderer->render_frame());
  }
  RETURN_IF_ERROR(renderer->wait_serial(future_serial, kTimeoutNs));
  test::check(
    future_ran, "callback runs once submissions reach its serial"
  );
  return hierro::Ok();
}

hierro::Status run_deferred_release_drain_on_destruction() {
  bool completed_ran = false;
  bool future_ran = false;
  {
    ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
    RETURN_IF_ERROR(renderer->render_frame());
    const uint64_t serial = renderer->last_submitted_serial();
    renderer->defer_release([&]() { completed_ran = true; });
    renderer->defer_release(serial + 1000, [&]() { future_ran = true; });
    test::check(
      !completed_ran && !future_ran, "callbacks are pending before renderer destruction"
    );
  }
  test::check(completed_ran, "completed callback drains on renderer destruction");
  test::check(future_ran, "never-submitted callback drains on renderer destruction");
  return hierro::Ok();
}

hierro::Status run_readback_region() {
  constexpr uint32_t W = 16;
  constexpr uint32_t H = 16;
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));

  // Position-dependent pattern: texel (x, y) = {x*16, y*16, 128, 255}.
  std::vector<uint8_t> pixels(size_t(W) * H * 4);
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      set_pixel(pixels, W, x, y, {
        static_cast<uint8_t>(x * 16),
        static_cast<uint8_t>(y * 16),
        128,
        255,
      });
    }
  }
  hierro::TextureDesc desc { W, H, hierro::Format::eR8G8B8A8Unorm, pixels.data() };
  ASSIGN_OR_RETURN(auto texture, hierro::Texture::create(*renderer, desc));
  const auto imported = renderer->graph().add_texture("pattern", *texture);
  const auto output = renderer->graph().add_storage_target(
    hierro::Format::eR8G8B8A8Unorm, { W, H }
  );
  RETURN_IF_ERROR(add_copy_pass(*renderer, imported, output, W, H));
  RETURN_IF_ERROR(renderer->render_frame());

  // Custom dst_stride with sentinel padding that must survive untouched.
  constexpr uint32_t kStride = 4 * 4 + 5;
  std::vector<uint8_t> dst(size_t(2) * kStride + 4 * 4, 0xAB);
  const hierro::Rect2D region { 3, 2, 4, 3 };
  RETURN_IF_ERROR(renderer->readback_region(output, region, dst, kStride));
  bool region_matches = true;
  bool padding_intact = true;
  for (uint32_t row = 0; row < region.height; ++row) {
    for (uint32_t col = 0; col < region.width; ++col) {
      const size_t index = size_t(row) * kStride + col * 4;
      const std::array<uint8_t, 4> expected {
        static_cast<uint8_t>((region.x + col) * 16),
        static_cast<uint8_t>((region.y + row) * 16),
        128,
        255,
      };
      for (size_t channel = 0; channel < 4; ++channel) {
        region_matches =
          region_matches && dst[index + channel] == expected[channel];
      }
    }
    for (uint32_t pad = 0; pad < kStride - region.width * 4; ++pad) {
      if (row + 1 < region.height) {
        padding_intact = padding_intact
          && dst[size_t(row) * kStride + region.width * 4 + pad] == 0xAB;
      }
    }
  }
  test::check(region_matches, "readback_region copies the requested sub-rectangle");
  test::check(padding_intact, "readback_region leaves stride padding bytes untouched");

  // Tightly packed form.
  std::vector<uint8_t> tight(size_t(2) * 2 * 4, 0);
  RETURN_IF_ERROR(renderer->readback_region(output, { 0, 0, 2, 2 }, tight));
  bool tight_matches = true;
  for (uint32_t y = 0; y < 2; ++y) {
    for (uint32_t x = 0; x < 2; ++x) {
      const std::array<uint8_t, 4> expected {
        static_cast<uint8_t>(x * 16),
        static_cast<uint8_t>(y * 16),
        128,
        255,
      };
      tight_matches = tight_matches && get_pixel(tight, 2, x, y) == expected;
    }
  }
  test::check(tight_matches, "readback_region with dst_stride 0 is tightly packed");

  // Zero-area regions are no-ops.
  test::check(
    renderer->readback_region(output, { 4, 4, 0, 3 }, {}).has_value(),
    "zero-width readback_region returns Ok"
  );
  test::check(
    renderer->readback_region(output, { 4, 4, 5, 0 }, {}).has_value(),
    "zero-height readback_region returns Ok"
  );

  // Validation failures.
  std::vector<uint8_t> big(size_t(W) * H * 4, 0xAB);
  auto oob = renderer->readback_region(output, { 14, 0, 4, 2 }, big, 0);
  test::check(
    !oob && oob.error().code == hierro::Code::InvalidArgument,
    "readback_region past the right edge is rejected"
  );
  auto negative = renderer->readback_region(output, { -1, 0, 2, 2 }, big, 0);
  test::check(
    !negative && negative.error().code == hierro::Code::InvalidArgument,
    "readback_region with a negative origin is rejected"
  );
  std::vector<uint8_t> small(16, 0);
  auto undersized = renderer->readback_region(output, { 0, 0, 4, 4 }, small, 0);
  test::check(
    !undersized && undersized.error().code == hierro::Code::InvalidArgument,
    "readback_region into a too-small destination is rejected"
  );
  auto bad_stride = renderer->readback_region(output, { 0, 0, 4, 2 }, big, 8);
  test::check(
    !bad_stride && bad_stride.error().code == hierro::Code::InvalidArgument,
    "readback_region with a too-small dst_stride is rejected"
  );
  auto unknown = renderer->readback_region({ 9999 }, { 0, 0, 1, 1 }, big, 0);
  test::check(
    !unknown && unknown.error().code == hierro::Code::NotFound,
    "readback_region of an unknown image returns NotFound"
  );
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_texture_regions());
  EXIT_IF_ERROR(run_deferred_release());
  EXIT_IF_ERROR(run_deferred_release_drain_on_destruction());
  EXIT_IF_ERROR(run_readback_region());
  return test::report();
}

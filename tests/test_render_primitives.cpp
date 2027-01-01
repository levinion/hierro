#include "check.hpp"
#include "hierro/hierro.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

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
  auto& pass = renderer.graph().add_pass("region_copy").read(src).write(dst);
  HIERRO_RETURN_IF_ERROR(pass.attach_compute_pipeline("shaders/mip_read.spv"));
  pass.on_execute([src, dst, width, height](hierro::RenderContext& ctx) -> hierro::Status {
    HIERRO_ASSIGN_OR_RETURN(auto sampled, ctx.sampled(src));
    HIERRO_ASSIGN_OR_RETURN(auto storage, ctx.storage(dst));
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

  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));
  std::vector<uint8_t> pixels(size_t(W) * H * 4);
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      set_pixel(pixels, W, x, y, background);
    }
  }
  hierro::TextureDesc desc { W, H, hierro::Format::eR8G8B8A8Unorm, pixels.data() };
  HIERRO_ASSIGN_OR_RETURN(auto handle, renderer->resources().create_texture("regions", desc));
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
  HIERRO_RETURN_IF_ERROR(renderer->resources().update_texture_regions(handle, regions));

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
  HIERRO_RETURN_IF_ERROR(add_copy_pass(*renderer, imported, output, W, H));
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto readback, renderer->readback<uint8_t>(output));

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
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));

  test::check(
    renderer->last_submitted_serial() == 0, "no serials before the first frame"
  );
  test::check(
    renderer->pending_release_count() == 0 && !renderer->has_pending_releases(),
    "pending release queue starts empty"
  );
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  const uint64_t first_serial = renderer->last_submitted_serial();
  test::check(first_serial > 0, "first submission gets a serial");
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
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
  test::check(
    renderer->pending_release_count() == 1 && renderer->has_pending_releases(),
    "pending_release_count tracks queued callbacks"
  );
  HIERRO_RETURN_IF_ERROR(renderer->wait_serial(serial, kTimeoutNs));
  test::check(outer_ran, "wait_serial runs the deferred callback");
  test::check(inner_ran, "re-entrant defer_release also runs");
  test::check(
    renderer->pending_release_count() == 0 && !renderer->has_pending_releases(),
    "wait_serial drains the pending release queue"
  );

  // Single-argument form defaults to the last submitted serial.
  bool default_ran = false;
  renderer->defer_release([&]() { default_ran = true; });
  test::check(renderer->pending_release_count() == 1, "default defer_release is counted");
  HIERRO_RETURN_IF_ERROR(renderer->wait_serial(renderer->last_submitted_serial(), kTimeoutNs));
  test::check(default_ran, "defer_release(callback) uses the last submitted serial");
  test::check(renderer->pending_release_count() == 0, "completed default defer is consumed");

  // Serial 0 is already complete and collectable.
  bool zero_ran = false;
  renderer->defer_release(0, [&]() { zero_ran = true; });
  test::check(renderer->pending_release_count() == 1, "collectable defer is still counted");
  const size_t collected = renderer->collect_released();
  test::check(collected == 1 && zero_ran, "collect_released runs a serial-0 callback once");
  test::check(
    renderer->collect_released() == 0 && renderer->pending_release_count() == 0,
    "collect_released is empty afterwards"
  );
  test::check(
    renderer->wait_serial(0, 0).has_value(), "wait_serial(0) is an immediate no-op success"
  );

  // A serial that has not been submitted yet times out and stays queued.
  bool future_ran = false;
  const uint64_t future_serial = serial + 100;
  renderer->defer_release(future_serial, [&]() { future_ran = true; });
  test::check(renderer->pending_release_count() == 1, "future defer is counted");
  auto timeout_status = renderer->wait_serial(future_serial, 0);
  test::check(
    !timeout_status && timeout_status.error().code == hierro::Code::DeadlineExceeded,
    "waiting on a future serial with no budget returns DeadlineExceeded"
  );
  test::check(!future_ran, "timed-out wait does not run the callback");
  test::check(
    renderer->collect_released() == 0 && renderer->pending_release_count() == 1,
    "future callback is not collectable yet"
  );
  test::check(!future_ran, "future callback stays queued after a dry collect");

  // Submitting through the future serial makes it collectable.
  for (uint64_t i = serial; i < future_serial; ++i) {
    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  }
  HIERRO_RETURN_IF_ERROR(renderer->wait_serial(future_serial, kTimeoutNs));
  test::check(
    future_ran, "callback runs once submissions reach its serial"
  );
  test::check(
    renderer->pending_release_count() == 0 && !renderer->has_pending_releases(),
    "future callback leaves the pending queue after completion"
  );
  return hierro::Ok();
}

hierro::Status run_deferred_release_drain_on_destruction() {
  bool completed_ran = false;
  bool future_ran = false;
  {
    HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
    HIERRO_RETURN_IF_ERROR(renderer->render_frame());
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
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));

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
  HIERRO_ASSIGN_OR_RETURN(auto texture, hierro::Texture::create(*renderer, desc));
  const auto imported = renderer->graph().add_texture("pattern", *texture);
  const auto output = renderer->graph().add_storage_target(
    hierro::Format::eR8G8B8A8Unorm, { W, H }
  );
  HIERRO_RETURN_IF_ERROR(add_copy_pass(*renderer, imported, output, W, H));
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());

  // Custom dst_stride with sentinel padding that must survive untouched.
  constexpr uint32_t kStride = 4 * 4 + 5;
  std::vector<uint8_t> dst(size_t(2) * kStride + 4 * 4, 0xAB);
  const hierro::Rect2D region { 3, 2, 4, 3 };
  HIERRO_RETURN_IF_ERROR(renderer->readback_region(output, region, dst, kStride));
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
  HIERRO_RETURN_IF_ERROR(renderer->readback_region(output, { 0, 0, 2, 2 }, tight));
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

hierro::Status run_texture_readback() {
  constexpr uint32_t W = 8;
  constexpr uint32_t H = 8;
  const std::array<uint8_t, 4> background { 10, 20, 30, 255 };
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));

  std::vector<uint8_t> base(size_t(W) * H * 4);
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      set_pixel(base, W, x, y, background);
    }
  }
  hierro::TextureDesc desc { W, H, hierro::Format::eR8G8B8A8Unorm, base.data() };
  HIERRO_ASSIGN_OR_RETURN(
    auto handle,
    renderer->resources().create_texture("readback_source", desc)
  );

  constexpr uint32_t region_x = 2;
  constexpr uint32_t region_y = 1;
  constexpr uint32_t region_w = 3;
  constexpr uint32_t region_h = 2;
  std::vector<uint8_t> region_pixels(size_t(region_w) * region_h * 4);
  for (uint32_t row = 0; row < region_h; ++row) {
    for (uint32_t col = 0; col < region_w; ++col) {
      set_pixel(
        region_pixels,
        region_w,
        col,
        row,
        std::array<uint8_t, 4> {
          static_cast<uint8_t>(50 + col * 20),
          static_cast<uint8_t>(70 + row * 30),
          200,
          255,
        }
      );
    }
  }
  const std::array<hierro::TextureRegionUpload, 1> regions {{
    hierro::TextureRegionUpload {
      .x = region_x,
      .y = region_y,
      .width = region_w,
      .height = region_h,
      .row_stride = 0,
      .pixels = region_pixels,
    },
  }};
  HIERRO_RETURN_IF_ERROR(renderer->resources().update_texture_regions(handle, regions));

  const hierro::Rect2D region { region_x, region_y, region_w, region_h };
  std::vector<uint8_t> tight(size_t(region_w) * region_h * 4, 0);
  HIERRO_RETURN_IF_ERROR(renderer->readback_texture(handle, region, tight, 0));
  test::check(
    tight == region_pixels,
    "readback_texture with dst_stride 0 is tightly packed"
  );

  constexpr uint32_t kStride = region_w * 4 + 7;
  std::vector<uint8_t> strided(size_t(region_h) * kStride + region_w * 4, 0xAB);
  HIERRO_RETURN_IF_ERROR(renderer->readback_texture(handle, region, strided, kStride));
  bool strided_matches = true;
  bool padding_intact = true;
  for (uint32_t row = 0; row < region_h; ++row) {
    const size_t expected_row = size_t(row) * region_w * 4;
    const size_t dst_row = size_t(row) * kStride;
    for (uint32_t byte = 0; byte < region_w * 4; ++byte) {
      strided_matches = strided_matches
        && strided[dst_row + byte] == region_pixels[expected_row + byte];
    }
    if (row + 1 < region_h) {
      for (uint32_t pad = region_w * 4; pad < kStride; ++pad) {
        padding_intact = padding_intact && strided[dst_row + pad] == 0xAB;
      }
    }
  }
  test::check(
    strided_matches && padding_intact,
    "readback_texture honours dst_stride and leaves padding bytes untouched"
  );

  // A following full readback exercises mip-0 layout restoration.
  std::vector<uint8_t> full(size_t(W) * H * 4, 0);
  HIERRO_RETURN_IF_ERROR(renderer->readback_texture(handle, { 0, 0, W, H }, full, 0));
  bool background_intact = true;
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      const bool inside = x >= region_x && x < region_x + region_w
        && y >= region_y && y < region_y + region_h;
      if (!inside) {
        background_intact = background_intact && get_pixel(full, W, x, y) == background;
      }
    }
  }
  test::check(
    background_intact,
    "readback_texture reads mip 0 and leaves other texels intact"
  );

  std::vector<uint8_t> dst(16, 0);
  auto oob = renderer->readback_texture(handle, { 7, 0, 2, 1 }, dst, 0);
  test::check(
    !oob && oob.error().code == hierro::Code::InvalidArgument,
    "readback_texture rejects a region past the texture edge"
  );
  auto negative = renderer->readback_texture(handle, { -1, 0, 2, 1 }, dst, 0);
  test::check(
    !negative && negative.error().code == hierro::Code::InvalidArgument,
    "readback_texture rejects a negative region origin"
  );
  auto bad_stride = renderer->readback_texture(handle, region, strided, 4);
  test::check(
    !bad_stride && bad_stride.error().code == hierro::Code::InvalidArgument,
    "readback_texture rejects a dst_stride smaller than one texel row"
  );
  auto invalid_handle = renderer->readback_texture(
    hierro::TextureHandle {},
    region,
    tight,
    0
  );
  test::check(
    !invalid_handle && invalid_handle.error().code == hierro::Code::InvalidArgument,
    "readback_texture rejects an invalid texture handle"
  );
  return hierro::Ok();
}

struct SamplePush {
  uint32_t src_image = UINT32_MAX;
  uint32_t src_sampler = UINT32_MAX;
};

hierro::Status run_packed_region_update() {
  constexpr uint32_t W = 8;
  constexpr uint32_t H = 8;
  const std::array<uint8_t, 4> background { 12, 34, 56, 255 };

  HIERRO_ASSIGN_OR_RETURN(
    auto renderer,
    hierro::Renderer::init_headless({ W, H }, hierro::Format::eB8G8R8A8Unorm)
  );
  std::vector<uint8_t> pixels(size_t(W) * H * 4);
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      const size_t index = (size_t(y) * W + x) * 4;
      for (size_t channel = 0; channel < 4; ++channel) {
        pixels[index + channel] = background[channel];
      }
    }
  }
  hierro::TextureDesc desc { W, H, hierro::Format::eR8G8B8A8Unorm, pixels.data() };
  HIERRO_ASSIGN_OR_RETURN(auto texture, hierro::Texture::create(*renderer, desc));
  HIERRO_ASSIGN_OR_RETURN(
    auto handle,
    renderer->resources().add_texture("packed", std::move(texture))
  );

  // Region A: tightly packed (row_stride == 0), 3x3 at (1, 2), each row a
  // distinct color so a row-packing mistake shows up.
  const std::array<std::array<uint8_t, 4>, 3> region_a_colors {{
    { 200, 10, 10, 255 },
    { 10, 200, 10, 255 },
    { 10, 10, 200, 255 },
  }};
  std::vector<uint8_t> region_a(size_t(3) * 3 * 4);
  for (uint32_t row = 0; row < 3; ++row) {
    for (uint32_t col = 0; col < 3; ++col) {
      const size_t index = (size_t(row) * 3 + col) * 4;
      for (size_t channel = 0; channel < 4; ++channel) {
        region_a[index + channel] = region_a_colors[row][channel];
      }
    }
  }
  // Region B: explicit row_stride == width * texel_bytes, 2x2 at (5, 4).
  const std::array<uint8_t, 4> region_b_color { 0, 180, 180, 255 };
  std::vector<uint8_t> region_b(size_t(2) * 8);
  for (uint32_t row = 0; row < 2; ++row) {
    for (uint32_t col = 0; col < 2; ++col) {
      const size_t index = size_t(row) * 8 + col * 4;
      for (size_t channel = 0; channel < 4; ++channel) {
        region_b[index + channel] = region_b_color[channel];
      }
    }
  }

  const std::array<hierro::TextureRegionUpload, 2> regions {{
    hierro::TextureRegionUpload {
      .x = 1,
      .y = 2,
      .width = 3,
      .height = 3,
      .row_stride = 0,
      .pixels = region_a,
    },
    hierro::TextureRegionUpload {
      .x = 5,
      .y = 4,
      .width = 2,
      .height = 2,
      .row_stride = 8,
      .pixels = region_b,
    },
  }};
  HIERRO_RETURN_IF_ERROR(renderer->resources().update_texture_regions(handle, regions));

  HIERRO_ASSIGN_OR_RETURN(auto imported, renderer->graph().add_texture("packed", handle));
  const auto target =
    renderer->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
  bool callback_ran = false;
  hierro::Format captured_format = hierro::Format::eUndefined;
  hierro::Rect2D captured_area {};
  auto& pass = renderer->graph().add_pass("sample_packed").read(imported).write(target);
  HIERRO_RETURN_IF_ERROR(pass.attach_pipeline("shaders/sample_to_target.spv"));
  pass.on_execute(
    [imported, &callback_ran, &captured_format, &captured_area](
      hierro::RenderContext& ctx
    ) -> hierro::Status {
      HIERRO_ASSIGN_OR_RETURN(auto sampled, ctx.sampled(imported));
      ctx.push_data(SamplePush { sampled.image, sampled.sampler });
      callback_ran = true;
      captured_format = ctx.target_format();
      captured_area = ctx.render_area();
      ctx.draw(3);
      return hierro::Ok();
    }
  );

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto readback, renderer->readback<uint8_t>(target));
  bool matches = readback.size() == size_t(W) * H * 4;
  for (uint32_t y = 0; y < H && matches; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      std::array<uint8_t, 4> expected = background;
      if (x >= 1 && x < 4 && y >= 2 && y < 5) {
        expected = region_a_colors[y - 2];
      } else if (x >= 5 && x < 7 && y >= 4 && y < 6) {
        expected = region_b_color;
      }
      const size_t index = (size_t(y) * W + x) * 4;
      for (size_t channel = 0; channel < 4; ++channel) {
        if (readback[index + channel] != expected[channel]) {
          matches = false;
        }
      }
    }
  }
  test::check(
    matches,
    "tightly packed and equal-stride region uploads write every row correctly"
  );
  test::check(
    callback_ran && captured_format == hierro::Format::eR8G8B8A8Unorm,
    "RenderContext::target_format reports the pass primary color attachment format"
  );
  test::check(
    captured_area == hierro::Rect2D { 0, 0, W, H },
    "RenderContext::render_area defaults to the full pass extent"
  );
  return hierro::Ok();
}

hierro::Status run_render_plugin_external_driver() {
  HIERRO_ASSIGN_OR_RETURN(
    auto renderer,
    hierro::Renderer::init_headless({ 8, 8 }, hierro::Format::eR8G8B8A8Unorm)
  );
  auto* renderer_ptr = renderer.get();
  hierro::App app;
  app.insert_resource<hierro::RenderDevice>(
    hierro::RenderDevice { std::move(renderer) }
  );
  hierro::RenderConfig config;
  config.width = 8;
  config.height = 8;
  config.headless_format = hierro::Format::eR8G8B8A8Unorm;
  config.external_frame_driver = true;
  app.add_plugin<hierro::RenderPlugin>(config);
  HIERRO_RETURN_IF_ERROR(app.finish());

  auto* render_device = app.world().try_resource<hierro::RenderDevice>();
  test::check(
    render_device != nullptr && render_device->renderer.get() == renderer_ptr,
    "RenderPlugin adopts a pre-inserted RenderDevice"
  );
  test::check(
    app.world().has_resource<hierro::Assets<hierro::TextureAsset>>()
      && app.world().has_resource<hierro::Assets<hierro::MeshAsset>>(),
    "RenderPlugin ensures texture and mesh asset storages in host mode"
  );

  HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Render, app.world()));
  test::check(
    renderer_ptr->last_submitted_serial() == 0,
    "external_frame_driver does not auto-submit in Stage::Render"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    renderer_ptr->last_submitted_serial() == 0,
    "external_frame_driver does not auto-submit during App::update"
  );
  HIERRO_RETURN_IF_ERROR(renderer_ptr->render_frame());
  test::check(
    renderer_ptr->last_submitted_serial() > 0,
    "adopted renderer remains usable for host-driven frames"
  );
  return hierro::Ok();
}

hierro::Status run_render_plugin_auto_driver() {
  HIERRO_ASSIGN_OR_RETURN(
    auto renderer,
    hierro::Renderer::init_headless({ 8, 8 }, hierro::Format::eR8G8B8A8Unorm)
  );
  auto* renderer_ptr = renderer.get();
  hierro::App app;
  app.insert_resource<hierro::RenderDevice>(
    hierro::RenderDevice { std::move(renderer) }
  );
  hierro::RenderConfig config;
  config.width = 8;
  config.height = 8;
  config.headless_format = hierro::Format::eR8G8B8A8Unorm;
  app.add_plugin<hierro::RenderPlugin>(config);
  HIERRO_RETURN_IF_ERROR(app.finish());

  auto* render_device = app.world().try_resource<hierro::RenderDevice>();
  test::check(
    render_device != nullptr && render_device->renderer.get() == renderer_ptr,
    "default RenderPlugin adopts a pre-inserted RenderDevice"
  );
  HIERRO_RETURN_IF_ERROR(app.schedule().run_stage(hierro::Stage::Render, app.world()));
  test::check(
    renderer_ptr->last_submitted_serial() > 0,
    "default RenderPlugin still auto-submits in Stage::Render"
  );
  return hierro::Ok();
}

template<typename DrawFn>
hierro::Status render_canvas(
  uint32_t width,
  uint32_t height,
  hierro::Format format,
  hierro::Format renderer_format,
  DrawFn&& draw,
  std::vector<uint8_t>& out
) {
  HIERRO_ASSIGN_OR_RETURN(
    auto renderer,
    hierro::Renderer::init_headless({ width, height }, renderer_format)
  );
  hierro::Canvas2D canvas(*renderer);
  const auto target = renderer->graph().add_color_target(format, { width, height });
  auto& pass = renderer->graph()
                 .add_pass("canvas2d")
                 .write(target)
                 .clear_color(0.f, 0.f, 0.f, 0.f);
  pass.on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
    canvas.begin({ width, height });
    draw(canvas);
    return canvas.flush(ctx);
  });
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(out, renderer->readback<uint8_t>(target));
  return hierro::Ok();
}

std::array<uint8_t, 4> canvas_pixel(
  const std::vector<uint8_t>& pixels,
  uint32_t width,
  uint32_t x,
  uint32_t y,
  hierro::Format format
) {
  const size_t index = (size_t(y) * width + x) * 4;
  if (format == hierro::Format::eB8G8R8A8Unorm) {
    return {
      pixels[index + 2],
      pixels[index + 1],
      pixels[index],
      pixels[index + 3],
    };
  }
  return {
    pixels[index],
    pixels[index + 1],
    pixels[index + 2],
    pixels[index + 3],
  };
}

bool canvas_color_near(
  const std::array<uint8_t, 4>& actual,
  const std::array<uint8_t, 4>& expected,
  int tolerance = 4
) {
  for (size_t channel = 0; channel < 4; ++channel) {
    int diff = int(actual[channel]) - int(expected[channel]);
    if (diff < 0) {
      diff = -diff;
    }
    if (diff > tolerance) {
      return false;
    }
  }
  return true;
}

hierro::Status run_canvas2d_primitives() {
  constexpr uint32_t W = 48;
  constexpr uint32_t H = 48;
  std::vector<uint8_t> pixels;
  HIERRO_RETURN_IF_ERROR(render_canvas(
    W,
    H,
    hierro::Format::eR8G8B8A8Unorm,
    hierro::Format::eR8G8B8A8Unorm,
    [](hierro::Canvas2D& canvas) {
      canvas.draw_rect({ 2.f, 2.f, 12.f, 8.f }, { 1.f, 0.f, 0.f, 1.f });
      canvas.draw_rect_rounded(
        { 20.f, 2.f, 16.f, 16.f },
        6.f,
        { 0.f, 1.f, 0.f, 1.f }
      );
      canvas.draw_rect_border(
        { 2.f, 24.f, 20.f, 20.f },
        5.f,
        3.f,
        { 0.f, 0.f, 1.f, 1.f }
      );
      canvas.draw_rect_shadow(
        { 28.f, 28.f, 12.f, 10.f },
        0.f,
        4.f,
        { 0.f, 0.f, 0.f, 1.f }
      );
    },
    pixels
  ));
  const auto pixel = [&](uint32_t x, uint32_t y) {
    return canvas_pixel(pixels, W, x, y, hierro::Format::eR8G8B8A8Unorm);
  };
  test::check(
    canvas_color_near(pixel(5, 5), { 255, 0, 0, 255 }),
    "Canvas2D draw_rect fills interior pixels"
  );
  test::check(
    canvas_color_near(pixel(16, 5), { 0, 0, 0, 0 }),
    "Canvas2D draw_rect leaves outside pixels untouched"
  );
  test::check(
    canvas_color_near(pixel(28, 10), { 0, 255, 0, 255 }),
    "Canvas2D draw_rect_rounded fills interior pixels"
  );
  test::check(
    canvas_color_near(pixel(20, 2), { 0, 0, 0, 0 }),
    "Canvas2D draw_rect_rounded leaves rounded corner untouched"
  );
  test::check(
    canvas_color_near(pixel(12, 24), { 0, 0, 255, 255 }),
    "Canvas2D draw_rect_border colors border pixels"
  );
  test::check(
    canvas_color_near(pixel(12, 34), { 0, 0, 0, 0 }),
    "Canvas2D draw_rect_border leaves center transparent"
  );
  test::check(
    canvas_color_near(pixel(34, 33), { 0, 0, 0, 255 }),
    "Canvas2D draw_rect_shadow fills the shadow core"
  );
  test::check(
    canvas_color_near(pixel(23, 23), { 0, 0, 0, 0 }),
    "Canvas2D draw_rect_shadow fades out beyond softness"
  );
  test::check(
    pixel(41, 33)[3] > 10,
    "Canvas2D draw_rect_shadow expands past the destination rect"
  );
  return hierro::Ok();
}

hierro::Status run_canvas2d_textures() {
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 48;
  HIERRO_ASSIGN_OR_RETURN(
    auto renderer,
    hierro::Renderer::init_headless({ W, H }, hierro::Format::eR8G8B8A8Unorm)
  );
  hierro::Canvas2D canvas(*renderer);

  std::array<uint8_t, 4 * 4 * 4> quad_pixels {};
  for (uint32_t y = 0; y < 4; ++y) {
    for (uint32_t x = 0; x < 4; ++x) {
      const std::array<uint8_t, 4> color = y < 2
        ? (x < 2 ? std::array<uint8_t, 4> { 255, 0, 0, 255 }
                 : std::array<uint8_t, 4> { 0, 255, 0, 255 })
        : (x < 2 ? std::array<uint8_t, 4> { 0, 0, 255, 255 }
                 : std::array<uint8_t, 4> { 255, 255, 0, 255 });
      set_pixel(quad_pixels, 4, x, y, color);
    }
  }
  hierro::TextureDesc quad_desc {
    4,
    4,
    hierro::Format::eR8G8B8A8Unorm,
    quad_pixels.data(),
    hierro::TextureFilter::eNearest,
  };
  HIERRO_ASSIGN_OR_RETURN(
    auto quad_handle,
    renderer->resources().create_texture("canvas_quad", quad_desc)
  );

  std::array<uint8_t, 2 * 2 * 4> alpha_pixels {};
  for (size_t i = 0; i < alpha_pixels.size(); i += 4) {
    alpha_pixels[i + 0] = 200;
    alpha_pixels[i + 1] = 100;
    alpha_pixels[i + 2] = 50;
    alpha_pixels[i + 3] = 0;
  }
  hierro::TextureDesc alpha_desc {
    2,
    2,
    hierro::Format::eR8G8B8A8Unorm,
    alpha_pixels.data(),
    hierro::TextureFilter::eNearest,
  };
  HIERRO_ASSIGN_OR_RETURN(
    auto alpha_handle,
    renderer->resources().create_texture("canvas_alpha", alpha_desc)
  );

  std::array<uint8_t, 2 * 2 * 4> white_pixels {};
  for (size_t i = 0; i < white_pixels.size(); i += 4) {
    white_pixels[i + 0] = 255;
    white_pixels[i + 1] = 255;
    white_pixels[i + 2] = 255;
    white_pixels[i + 3] = 255;
  }
  hierro::TextureDesc white_desc {
    2,
    2,
    hierro::Format::eR8G8B8A8Unorm,
    white_pixels.data(),
    hierro::TextureFilter::eNearest,
  };
  HIERRO_ASSIGN_OR_RETURN(
    auto white_handle,
    renderer->resources().create_texture("canvas_white", white_desc)
  );

  std::array<uint8_t, 2 * 2 * 4> straight_pixels {};
  for (size_t i = 0; i < straight_pixels.size(); i += 4) {
    straight_pixels[i + 0] = 200;
    straight_pixels[i + 1] = 100;
    straight_pixels[i + 2] = 50;
    straight_pixels[i + 3] = 128;
  }
  hierro::TextureDesc straight_desc {
    2,
    2,
    hierro::Format::eR8G8B8A8Unorm,
    straight_pixels.data(),
    hierro::TextureFilter::eNearest,
  };
  HIERRO_ASSIGN_OR_RETURN(
    auto straight_handle,
    renderer->resources().create_texture("canvas_straight", straight_desc)
  );

  std::array<uint8_t, 2 * 2 * 4> mask_pixels {};
  for (size_t i = 0; i < mask_pixels.size(); i += 4) {
    mask_pixels[i + 0] = 0;
    mask_pixels[i + 1] = 0;
    mask_pixels[i + 2] = 0;
    mask_pixels[i + 3] = 128;
  }
  hierro::TextureDesc mask_desc {
    2,
    2,
    hierro::Format::eR8G8B8A8Unorm,
    mask_pixels.data(),
    hierro::TextureFilter::eNearest,
  };
  HIERRO_ASSIGN_OR_RETURN(
    auto mask_handle,
    renderer->resources().create_texture("canvas_mask", mask_desc)
  );

  const auto target =
    renderer->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
  auto& pass = renderer->graph()
                 .add_pass("canvas_textures")
                 .write(target)
                 .clear_color(0.f, 0.f, 0.f, 0.f);
  pass.on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
    canvas.begin({ W, H });
    canvas.draw_texture(quad_handle, { 2.f, 2.f, 4.f, 4.f });

    hierro::TextureDrawOptions sub_rect;
    sub_rect.src = hierro::Rect2DF { 2.f, 0.f, 2.f, 2.f };
    canvas.draw_texture(quad_handle, { 10.f, 2.f, 2.f, 2.f }, sub_rect);

    hierro::TextureDrawOptions rotated;
    rotated.transform = hierro::ImageTransform::eRot90;
    canvas.draw_texture(quad_handle, { 18.f, 2.f, 4.f, 4.f }, rotated);

    hierro::TextureDrawOptions flipped;
    flipped.transform = hierro::ImageTransform::eFlip;
    canvas.draw_texture(quad_handle, { 26.f, 2.f, 4.f, 4.f }, flipped);

    hierro::TextureDrawOptions opaque;
    opaque.opaque_alpha = true;
    canvas.draw_texture(alpha_handle, { 2.f, 12.f, 2.f, 2.f }, opaque);

    hierro::TextureDrawOptions tinted;
    tinted.tint = glm::vec4 { 0.5f, 0.25f, 0.75f, 1.f };
    canvas.draw_texture(white_handle, { 6.f, 12.f, 2.f, 2.f }, tinted);

    hierro::TextureDrawOptions straight;
    straight.premultiplied_source = false;
    canvas.draw_texture(straight_handle, { 10.f, 12.f, 2.f, 2.f }, straight);

    hierro::TextureDrawOptions masked;
    masked.tint = glm::vec4 { 0.f, 1.f, 0.f, 1.f };
    masked.alpha_mask = true;
    canvas.draw_texture(mask_handle, { 14.f, 12.f, 2.f, 2.f }, masked);
    return canvas.flush(ctx);
  });
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto pixels, renderer->readback<uint8_t>(target));
  const auto pixel = [&](uint32_t x, uint32_t y) {
    return canvas_pixel(pixels, W, x, y, hierro::Format::eR8G8B8A8Unorm);
  };

  test::check(
    canvas_color_near(pixel(2, 2), { 255, 0, 0, 255 })
      && canvas_color_near(pixel(5, 2), { 0, 255, 0, 255 })
      && canvas_color_near(pixel(2, 5), { 0, 0, 255, 255 })
      && canvas_color_near(pixel(5, 5), { 255, 255, 0, 255 }),
    "Canvas2D draw_texture maps full texture quadrants"
  );
  test::check(
    canvas_color_near(pixel(10, 2), { 0, 255, 0, 255 })
      && canvas_color_near(pixel(11, 3), { 0, 255, 0, 255 }),
    "Canvas2D draw_texture samples the src sub-rect"
  );
  test::check(
    canvas_color_near(pixel(18, 2), { 0, 0, 255, 255 })
      && canvas_color_near(pixel(21, 2), { 255, 0, 0, 255 })
      && canvas_color_near(pixel(18, 5), { 255, 255, 0, 255 })
      && canvas_color_near(pixel(21, 5), { 0, 255, 0, 255 }),
    "Canvas2D draw_texture applies ImageTransform::eRot90"
  );
  test::check(
    canvas_color_near(pixel(26, 2), { 0, 255, 0, 255 })
      && canvas_color_near(pixel(29, 2), { 255, 0, 0, 255 }),
    "Canvas2D draw_texture applies ImageTransform::eFlip"
  );
  test::check(
    canvas_color_near(pixel(2, 12), { 200, 100, 50, 255 }),
    "Canvas2D draw_texture opaque_alpha forces alpha to 1"
  );
  test::check(
    canvas_color_near(pixel(6, 12), { 128, 64, 191, 255 }, 3),
    "Canvas2D draw_texture applies premultiplied tint"
  );
  test::check(
    canvas_color_near(pixel(10, 12), { 100, 50, 25, 128 }, 3),
    "Canvas2D draw_texture premultiplies straight-alpha source when requested"
  );
  test::check(
    canvas_color_near(pixel(14, 12), { 0, 128, 0, 128 }, 3),
    "Canvas2D draw_texture alpha_mask uses texel alpha with tint color"
  );
  return hierro::Ok();
}

hierro::Status run_canvas2d_scissors() {
  constexpr uint32_t W = 32;
  constexpr uint32_t H = 32;
  std::vector<uint8_t> pixels;
  HIERRO_RETURN_IF_ERROR(render_canvas(
    W,
    H,
    hierro::Format::eR8G8B8A8Unorm,
    hierro::Format::eR8G8B8A8Unorm,
    [](hierro::Canvas2D& canvas) {
      canvas.begin_scissor(hierro::Rect2D { 2, 2, 8, 8 });
      canvas.draw_rect({ 0.f, 0.f, 16.f, 16.f }, { 1.f, 0.f, 0.f, 1.f });
      canvas.end_scissor();
      canvas.draw_rect({ 20.f, 2.f, 4.f, 4.f }, { 0.f, 1.f, 0.f, 1.f });
    },
    pixels
  ));
  const auto pixel = [&](uint32_t x, uint32_t y) {
    return canvas_pixel(pixels, W, x, y, hierro::Format::eR8G8B8A8Unorm);
  };
  test::check(
    canvas_color_near(pixel(5, 5), { 255, 0, 0, 255 }),
    "Canvas2D begin_scissor keeps pixels inside the scissor"
  );
  test::check(
    canvas_color_near(pixel(1, 1), { 0, 0, 0, 0 })
      && canvas_color_near(pixel(10, 10), { 0, 0, 0, 0 }),
    "Canvas2D begin_scissor clips pixels outside the scissor"
  );
  test::check(
    canvas_color_near(pixel(21, 3), { 0, 255, 0, 255 }),
    "Canvas2D end_scissor restores full-viewport drawing"
  );

  HIERRO_RETURN_IF_ERROR(render_canvas(
    W,
    H,
    hierro::Format::eR8G8B8A8Unorm,
    hierro::Format::eR8G8B8A8Unorm,
    [](hierro::Canvas2D& canvas) {
      const std::array<hierro::Rect2D, 4> rects {{
        hierro::Rect2D { 2, 2, 4, 4 },
        hierro::Rect2D { 12, 12, 4, 4 },
        hierro::Rect2D { 0, 0, 0, 0 },
        hierro::Rect2D { 40, 40, 4, 4 },
      }};
      canvas.set_scissors(rects);
      canvas.draw_rect({ 0.f, 0.f, 32.f, 32.f }, { 0.f, 0.f, 1.f, 1.f });
      canvas.clear_scissors();
      canvas.draw_rect({ 20.f, 2.f, 4.f, 4.f }, { 1.f, 1.f, 0.f, 1.f });
    },
    pixels
  ));
  test::check(
    canvas_color_near(pixel(3, 3), { 0, 0, 255, 255 })
      && canvas_color_near(pixel(7, 3), { 0, 0, 0, 0 }),
    "Canvas2D set_scissors clips to the first scissor rect"
  );
  test::check(
    canvas_color_near(pixel(13, 13), { 0, 0, 255, 255 })
      && canvas_color_near(pixel(17, 13), { 0, 0, 0, 0 }),
    "Canvas2D set_scissors clips to the second scissor rect"
  );
  test::check(
    canvas_color_near(pixel(31, 31), { 0, 0, 0, 0 }),
    "Canvas2D set_scissors skips zero-area and out-of-viewport rects"
  );
  test::check(
    canvas_color_near(pixel(21, 3), { 255, 255, 0, 255 }),
    "Canvas2D clear_scissors restores full-viewport drawing"
  );
  return hierro::Ok();
}

hierro::Status run_canvas2d_formats() {
  constexpr uint32_t W = 16;
  constexpr uint32_t H = 16;
  HIERRO_ASSIGN_OR_RETURN(
    auto renderer,
    hierro::Renderer::init_headless({ W, H }, hierro::Format::eR8G8B8A8Unorm)
  );
  hierro::Canvas2D canvas(*renderer);
  const auto target_rgba = renderer->graph().add_color_target(
    hierro::Format::eR8G8B8A8Unorm,
    { W, H }
  );
  const auto target_bgra = renderer->graph().add_color_target(
    hierro::Format::eB8G8R8A8Unorm,
    { W, H }
  );
  const glm::vec4 color { 0.75f, 0.25f, 1.f, 1.f };
  auto& pass_rgba = renderer->graph()
                      .add_pass("canvas_rgba")
                      .write(target_rgba)
                      .clear_color(0.f, 0.f, 0.f, 0.f);
  pass_rgba.on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
    canvas.begin({ W, H });
    canvas.draw_rect({ 2.f, 2.f, 8.f, 8.f }, color);
    return canvas.flush(ctx);
  });
  auto& pass_bgra = renderer->graph()
                      .add_pass("canvas_bgra")
                      .write(target_bgra)
                      .clear_color(0.f, 0.f, 0.f, 0.f);
  pass_bgra.on_execute([&](hierro::RenderContext& ctx) -> hierro::Status {
    canvas.begin({ W, H });
    canvas.draw_rect({ 2.f, 2.f, 8.f, 8.f }, color);
    return canvas.flush(ctx);
  });
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto rgba, renderer->readback<uint8_t>(target_rgba));
  HIERRO_ASSIGN_OR_RETURN(auto bgra, renderer->readback<uint8_t>(target_bgra));
  const std::array<uint8_t, 4> expected { 191, 64, 255, 255 };
  test::check(
    canvas_color_near(
      canvas_pixel(rgba, W, 5, 5, hierro::Format::eR8G8B8A8Unorm),
      expected,
      2
    ),
    "Canvas2D renders to eR8G8B8A8Unorm via context.target_format"
  );
  test::check(
    canvas_color_near(
      canvas_pixel(bgra, W, 5, 5, hierro::Format::eB8G8R8A8Unorm),
      expected,
      2
    ),
    "Canvas2D caches a separate pipeline for eB8G8R8A8Unorm"
  );
  return hierro::Ok();
}

hierro::Status run_batched_region_uploads() {
  constexpr uint32_t W = 8;
  constexpr uint32_t H = 8;
  const std::array<uint8_t, 4> background { 10, 20, 30, 255 };
  const std::array<uint8_t, 4> color_a { 200, 10, 10, 255 };
  const std::array<uint8_t, 4> color_b { 10, 200, 10, 255 };
  const std::array<uint8_t, 4> color_override { 10, 10, 200, 255 };
  const std::array<uint8_t, 4> color_readback { 240, 120, 20, 255 };

  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));
  std::vector<uint8_t> pixels(size_t(W) * H * 4);
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      set_pixel(pixels, W, x, y, background);
    }
  }
  hierro::TextureDesc desc { W, H, hierro::Format::eR8G8B8A8Unorm, pixels.data() };
  HIERRO_ASSIGN_OR_RETURN(auto handle, renderer->resources().create_texture("batched", desc));

  std::array<uint8_t, 2 * 2 * 4> region_a {};
  std::array<uint8_t, 2 * 2 * 4> region_b {};
  std::array<uint8_t, 2 * 2 * 4> region_override {};
  std::array<uint8_t, 2 * 2 * 4> region_readback {};
  for (uint32_t i = 0; i < 4; ++i) {
    for (uint32_t c = 0; c < 4; ++c) {
      region_a[i * 4 + c] = color_a[c];
      region_b[i * 4 + c] = color_b[c];
      region_override[i * 4 + c] = color_override[c];
      region_readback[i * 4 + c] = color_readback[c];
    }
  }
  const std::array<hierro::TextureRegionUpload, 1> first_call {{
    hierro::TextureRegionUpload {
      .x = 1, .y = 1, .width = 2, .height = 2, .row_stride = 0, .pixels = region_a,
    },
  }};
  const std::array<hierro::TextureRegionUpload, 2> second_call {{
    hierro::TextureRegionUpload {
      .x = 1, .y = 1, .width = 2, .height = 2, .row_stride = 0,
      .pixels = region_override,
    },
    hierro::TextureRegionUpload {
      .x = 5, .y = 5, .width = 2, .height = 2, .row_stride = 0, .pixels = region_b,
    },
  }};
  HIERRO_RETURN_IF_ERROR(renderer->resources().update_texture_regions(handle, first_call));
  HIERRO_RETURN_IF_ERROR(renderer->resources().update_texture_regions(handle, second_call));

  HIERRO_ASSIGN_OR_RETURN(auto imported, renderer->graph().add_texture("batched", handle));
  const auto target =
    renderer->graph().add_storage_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
  HIERRO_RETURN_IF_ERROR(add_copy_pass(*renderer, imported, target, W, H));
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto readback, renderer->readback<uint8_t>(target));

  bool matches = readback.size() == size_t(W) * H * 4;
  for (uint32_t y = 0; y < H && matches; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      std::array<uint8_t, 4> expected = background;
      if (x >= 1 && x < 3 && y >= 1 && y < 3) {
        expected = color_override;
      } else if (x >= 5 && x < 7 && y >= 5 && y < 7) {
        expected = color_b;
      }
      if (get_pixel(readback, W, x, y) != expected) {
        matches = false;
        break;
      }
    }
  }
  test::check(
    matches,
    "multiple queued update_regions calls render together with last-write-wins semantics"
  );

  const std::array<hierro::TextureRegionUpload, 1> readback_call {{
    hierro::TextureRegionUpload {
      .x = 1, .y = 1, .width = 2, .height = 2, .row_stride = 0,
      .pixels = region_readback,
    },
  }};
  HIERRO_RETURN_IF_ERROR(renderer->resources().update_texture_regions(handle, readback_call));
  std::array<uint8_t, 2 * 2 * 4> immediate {};
  HIERRO_RETURN_IF_ERROR(
    renderer->readback_texture(handle, { 1, 1, 2, 2 }, immediate, 0)
  );
  bool immediate_matches = true;
  for (uint32_t i = 0; i < 4; ++i) {
    for (uint32_t c = 0; c < 4; ++c) {
      immediate_matches = immediate_matches && immediate[i * 4 + c] == color_readback[c];
    }
  }
  test::check(
    immediate_matches,
    "readback_texture flushes queued region uploads without rendering a frame"
  );

  HIERRO_ASSIGN_OR_RETURN(auto ephemeral, renderer->resources().create_texture("ephemeral", desc));
  HIERRO_RETURN_IF_ERROR(renderer->resources().update_texture_regions(ephemeral, second_call));
  HIERRO_RETURN_IF_ERROR(renderer->resources().destroy(ephemeral));
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  test::check(true, "destroying a texture with queued region uploads is safe");
  return hierro::Ok();
}

} // namespace

int suite_texture_regions() {
  HIERRO_EXIT_IF_ERROR(run_texture_regions());
  return 0;
}

int suite_deferred_release() {
  HIERRO_EXIT_IF_ERROR(run_deferred_release());
  HIERRO_EXIT_IF_ERROR(run_deferred_release_drain_on_destruction());
  return 0;
}

int suite_region_readback() {
  HIERRO_EXIT_IF_ERROR(run_readback_region());
  HIERRO_EXIT_IF_ERROR(run_texture_readback());
  return 0;
}

int suite_packed_region_update() {
  HIERRO_EXIT_IF_ERROR(run_packed_region_update());
  HIERRO_EXIT_IF_ERROR(run_batched_region_uploads());
  return 0;
}

int suite_render_plugin_modes() {
  HIERRO_EXIT_IF_ERROR(run_render_plugin_external_driver());
  HIERRO_EXIT_IF_ERROR(run_render_plugin_auto_driver());
  return 0;
}

int suite_canvas_2d() {
  HIERRO_EXIT_IF_ERROR(run_canvas2d_primitives());
  HIERRO_EXIT_IF_ERROR(run_canvas2d_textures());
  HIERRO_EXIT_IF_ERROR(run_canvas2d_scissors());
  HIERRO_EXIT_IF_ERROR(run_canvas2d_formats());
  return 0;
}

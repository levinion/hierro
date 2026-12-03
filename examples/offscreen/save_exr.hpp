#pragma once

// libhierro stays OpenEXR-free: encoding pixels to disk is the application's job.

#include <hierro/render/snapshot.hpp>
#include <hierro/core/status.hpp>
#include <Iex.h>
#include <ImfRgba.h>
#include <ImfRgbaFile.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <spdlog/spdlog.h>

namespace {

// Snapshots are display-referred sRGB; EXR assumes linear.
float srgb_to_linear(float c) {
  if (c <= 0.04045f) {
    return c / 12.92f;
  }
  return std::pow((c + 0.055f) / 1.055f, 2.4f);
}

} // namespace

inline hierro::Status save_exr(const std::filesystem::path& path, const hierro::Snapshot& snap) {
  if (snap.empty() || snap.width == 0 || snap.height == 0) {
    return hierro::InvalidArgument("save_exr: empty snapshot");
  }
  if (snap.pixels.size() != size_t(snap.width) * snap.height * 4) {
    return hierro::InvalidArgument("save_exr: pixel count doesn't match extent");
  }
  std::string path_str = path.string();
  std::string ext = path.extension().string();
  std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  if (ext != ".exr") {
    return hierro::InvalidArgument("save_exr: unknown extension '" + ext + "' (want .exr)");
  }
  std::vector<Imf::Rgba> half_px(size_t(snap.width) * snap.height);
  for (size_t i = 0, n = half_px.size(); i < n; i++) {
    half_px[i] = Imf::Rgba(
      Imath::half(srgb_to_linear(float(snap.pixels[i * 4 + 0]) / 255.f)),
      Imath::half(srgb_to_linear(float(snap.pixels[i * 4 + 1]) / 255.f)),
      Imath::half(srgb_to_linear(float(snap.pixels[i * 4 + 2]) / 255.f)),
      Imath::half(float(snap.pixels[i * 4 + 3]) / 255.f)
    );
  }
  try {
    Imf::RgbaOutputFile file(path_str.c_str(), int(snap.width), int(snap.height), Imf::WRITE_RGBA);
    file.setFrameBuffer(half_px.data(), 1, int(snap.width));
    file.writePixels(int(snap.height));
  } catch (const Iex::BaseExc& e) {
    return hierro::Internal("save_exr: OpenEXR failed for " + path_str + ": " + e.what());
  }
  spdlog::info("wrote {} ({}x{})", path_str, snap.width, snap.height);
  return hierro::Ok();
}

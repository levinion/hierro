#pragma once

#include "hierro/core/asset/handle.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/render/rhi/texture.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>
#include <glm/glm.hpp>

namespace hierro {

class World;

struct EnvironmentMapAsset {
  TextureHandle cubemap {};
  uint32_t face_size = 0;
  uint32_t mip_levels = 1;
  // L2 Spherical Harmonics irradiance terms (9 x RGB in .xyz, already
  // convolved with the Ramamoorthi/Hanrahan cosine lobe / PI). sh[0] is the
  // constant term folded with Y00, so a uniform white radiance evaluates to
  // (1,1,1); sh[1..8] use the real L2 basis consumed by eval_sh9.
  std::array<glm::vec4, 9> sh_irradiance {};
  std::filesystem::path path {};
};

// Camera-first environment map. Missing or loading assets fall back to the flat
// Environment ambient/background values.
struct EnvironmentMap {
  Handle<EnvironmentMapAsset> asset {};
  float intensity = 1.0f;
  float rotation_radians = 0.0f; // optional Y-axis rotation

  bool operator==(const EnvironmentMap&) const = default;
};

struct FrameEnvironmentMap {
  TextureHandles cubemap {};
  std::array<glm::vec4, 9> sh_irradiance {};
  float max_mip = 0.f;
  float intensity = 1.f;
  glm::vec4 rotation { 1.f, 0.f, 0.f, 0.f };
  bool valid = false;
};

// CPU-side payload produced by the async .hdr worker and consumed on commit.
// mip_faces is laid out [mip * 6 + face] with RGBA16F texels.
struct EnvironmentMapCpuData {
  uint32_t face_size = 0;
  uint32_t mip_levels = 1;
  std::array<glm::vec4, 9> sh_irradiance {};
  std::vector<std::vector<uint8_t>> mip_faces;
  std::filesystem::path path {};
};

hierro::StatusOr<EnvironmentMapCpuData>
load_environment_map_cpu(const std::filesystem::path& path);

hierro::StatusOr<EnvironmentMapAsset> commit_environment_map(
  World& world,
  EnvironmentMapCpuData&& data,
  Handle<EnvironmentMapAsset> handle
);

hierro::StatusOr<Handle<EnvironmentMapAsset>> add_environment_map_from_equirectangular(
  World& world,
  uint32_t width,
  uint32_t height,
  std::span<const float> rgba_pixels,
  uint32_t face_size = 64
);

} // namespace hierro

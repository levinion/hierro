#include "hierro/scene/asset/environment_map.hpp"
#include "hierro/core/asset/assets.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <stb_image.h>

namespace hierro {
namespace {
  constexpr float kPi = 3.14159265358979323846f;
  constexpr float kTwoPi = 6.28318530717958647692f;
  constexpr uint32_t kSpecularSamples = 64;
  constexpr uint32_t kDefaultFaceSize = 256;

  float sanitize(float value) {
    return std::isfinite(value) ? std::max(value, 0.f) : 0.f;
  }

  float radical_inverse_vdc(uint32_t bits) {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10f;
  }

  glm::vec2 hammersley(uint32_t index, uint32_t count) {
    return {
      (float(index) + 0.5f) / float(std::max(count, 1u)),
      radical_inverse_vdc(index),
    };
  }

  uint16_t float_to_half(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const uint32_t sign = (bits >> 16u) & 0x8000u;
    const uint32_t exponent = (bits >> 23u) & 0xFFu;
    const uint32_t mantissa = bits & 0x7FFFFFu;
    if (exponent == 0xFFu) {
      return static_cast<uint16_t>(sign | 0x7C00u);
    }
    const int32_t half_exponent = int32_t(exponent) - 127 + 15;
    if (half_exponent >= 31) {
      return static_cast<uint16_t>(sign | 0x7C00u);
    }
    if (half_exponent <= 0) {
      if (half_exponent < -10) {
        return static_cast<uint16_t>(sign);
      }
      uint32_t mant = mantissa | 0x800000u;
      const uint32_t shift = uint32_t(14 - half_exponent);
      uint32_t half_mant = mant >> shift;
      const uint32_t round_bit = 1u << (shift - 1u);
      if ((mant & round_bit) != 0u) {
        ++half_mant;
      }
      return static_cast<uint16_t>(sign | half_mant);
    }
    uint32_t half = (uint32_t(half_exponent) << 10u) | (mantissa >> 13u);
    if ((mantissa & 0x1000u) != 0u) {
      ++half;
    }
    return static_cast<uint16_t>(sign | half);
  }

  glm::vec3 sample_equirectangular(
    const std::vector<float>& pixels,
    uint32_t width,
    uint32_t height,
    const glm::vec3& direction
  ) {
    const glm::vec3 dir = glm::normalize(direction);
    float u = std::atan2(dir.z, dir.x) / kTwoPi + 0.5f;
    u -= std::floor(u);
    const float v = std::acos(std::clamp(dir.y, -1.f, 1.f)) / kPi;
    const float px = u * float(width) - 0.5f;
    const float py = v * float(height) - 0.5f;
    const int32_t x0 = static_cast<int32_t>(std::floor(px));
    const int32_t y0 = static_cast<int32_t>(std::floor(py));
    const float fx = px - float(x0);
    const float fy = py - float(y0);
    const auto texel = [&](int32_t x, int32_t y) {
      x %= static_cast<int32_t>(width);
      if (x < 0) {
        x += static_cast<int32_t>(width);
      }
      y = std::clamp(y, 0, static_cast<int32_t>(height) - 1);
      const size_t index = (size_t(y) * width + size_t(x)) * 4u;
      return glm::vec3(
        sanitize(pixels[index + 0]),
        sanitize(pixels[index + 1]),
        sanitize(pixels[index + 2])
      );
    };
    const glm::vec3 top = glm::mix(texel(x0, y0), texel(x0 + 1, y0), fx);
    const glm::vec3 bottom = glm::mix(texel(x0, y0 + 1), texel(x0 + 1, y0 + 1), fx);
    return glm::mix(top, bottom, fy);
  }

  glm::vec3 cube_face_direction(uint32_t face, float u, float v) {
    switch (face) {
      case 0:
        return glm::normalize(glm::vec3(1.f, 1.f - 2.f * v, 1.f - 2.f * u));
      case 1:
        return glm::normalize(glm::vec3(-1.f, 1.f - 2.f * v, 2.f * u - 1.f));
      case 2:
        return glm::normalize(glm::vec3(2.f * u - 1.f, 1.f, 2.f * v - 1.f));
      case 3:
        return glm::normalize(glm::vec3(2.f * u - 1.f, -1.f, 1.f - 2.f * v));
      case 4:
        return glm::normalize(glm::vec3(2.f * u - 1.f, 1.f - 2.f * v, 1.f));
      default:
        return glm::normalize(glm::vec3(1.f - 2.f * u, 1.f - 2.f * v, -1.f));
    }
  }

  glm::vec3 importance_sample_ggx(glm::vec2 xi, const glm::vec3& normal, float roughness) {
    const float a = roughness * roughness;
    const float a2 = a * a;
    const float phi = kTwoPi * xi.x;
    const float cos_theta = std::sqrt(
      (1.f - xi.y) / std::max(1.f + (a2 - 1.f) * xi.y, 1e-6f)
    );
    const float sin_theta = std::sqrt(std::max(0.f, 1.f - cos_theta * cos_theta));
    const glm::vec3 up = std::abs(normal.y) < 0.999f
      ? glm::vec3(0.f, 1.f, 0.f)
      : glm::vec3(1.f, 0.f, 0.f);
    const glm::vec3 tangent = glm::normalize(glm::cross(up, normal));
    const glm::vec3 bitangent = glm::cross(normal, tangent);
    const glm::vec3 half_vector = tangent * (std::cos(phi) * sin_theta)
      + bitangent * (std::sin(phi) * sin_theta) + normal * cos_theta;
    return glm::normalize(2.f * glm::dot(normal, half_vector) * half_vector - normal);
  }

  glm::vec3 prefilter_specular(
    const std::vector<float>& pixels,
    uint32_t width,
    uint32_t height,
    const glm::vec3& normal,
    float roughness
  ) {
    if (roughness <= 0.f) {
      return sample_equirectangular(pixels, width, height, normal);
    }
    glm::vec3 accumulated { 0.f };
    float weight = 0.f;
    for (uint32_t sample_index = 0; sample_index < kSpecularSamples; ++sample_index) {
      const glm::vec3 light = importance_sample_ggx(
        hammersley(sample_index, kSpecularSamples),
        normal,
        roughness
      );
      const float ndotl = std::max(glm::dot(normal, light), 0.f);
      if (ndotl <= 0.f) {
        continue;
      }
      accumulated += sample_equirectangular(pixels, width, height, light) * ndotl;
      weight += ndotl;
    }
    return weight > 0.f ? accumulated / weight
                        : sample_equirectangular(pixels, width, height, normal);
  }

  void sh_basis(const glm::vec3& direction, std::array<float, 9>& basis) {
    const float x = direction.x;
    const float y = direction.y;
    const float z = direction.z;
    basis[0] = 0.282095f;
    basis[1] = 0.488603f * y;
    basis[2] = 0.488603f * z;
    basis[3] = 0.488603f * x;
    basis[4] = 1.092548f * x * y;
    basis[5] = 1.092548f * y * z;
    basis[6] = 0.315392f * (3.f * z * z - 1.f);
    basis[7] = 1.092548f * x * z;
    basis[8] = 0.546274f * (x * x - y * y);
  }

  std::array<glm::vec4, 9> project_sh_irradiance(
    uint32_t width,
    uint32_t height,
    const std::vector<float>& pixels
  ) {
    std::array<glm::vec3, 9> coefficients {};
    // Integrate on a minimum 128x64 equirectangular grid so tiny constant
    // HDRIs still vanish in the higher bands after bilinear resampling.
    const uint32_t sample_width = std::max(width, 128u);
    const uint32_t sample_height = std::max(height, 64u);
    const float d_theta = kPi / float(sample_height);
    const float d_phi = kTwoPi / float(sample_width);
    for (uint32_t y = 0; y < sample_height; ++y) {
      const float theta = (float(y) + 0.5f) * d_theta;
      const float sin_theta = std::sin(theta);
      const float row_weight = sin_theta * d_theta * d_phi;
      for (uint32_t x = 0; x < sample_width; ++x) {
        const float phi = (float(x) + 0.5f) * d_phi;
        const glm::vec3 direction(
          sin_theta * std::cos(phi),
          std::cos(theta),
          sin_theta * std::sin(phi)
        );
        std::array<float, 9> basis {};
        sh_basis(direction, basis);
        const glm::vec3 radiance = sample_equirectangular(pixels, width, height, direction);
        for (uint32_t coefficient = 0; coefficient < 9; ++coefficient) {
          coefficients[coefficient] += radiance * (basis[coefficient] * row_weight);
        }
      }
    }
    constexpr std::array<float, 9> kCosineLobeOverPi {
      1.0f,
      2.0f / 3.0f,
      2.0f / 3.0f,
      2.0f / 3.0f,
      0.25f,
      0.25f,
      0.25f,
      0.25f,
      0.25f,
    };
    std::array<glm::vec4, 9> result {};
    // The shader evaluates sh[0] as the constant term. Fold Y00 into it so a
    // uniform white radiance stores exactly 1; higher bands keep the standard
    // real-SH basis used by eval_sh9.
    result[0] = glm::vec4(coefficients[0] * kCosineLobeOverPi[0] * 0.282095f, 0.f);
    for (uint32_t i = 1; i < 9; ++i) {
      result[i] = glm::vec4(coefficients[i] * kCosineLobeOverPi[i], 0.f);
    }
    return result;
  }

  uint32_t environment_mip_levels(uint32_t face_size) {
    uint32_t levels = 1;
    for (uint32_t size = face_size; size > 4; size >>= 1) {
      ++levels;
    }
    return levels;
  }

  hierro::StatusOr<EnvironmentMapCpuData> prefilter_equirectangular(
    uint32_t width,
    uint32_t height,
    std::span<const float> rgba_pixels,
    uint32_t face_size,
    std::filesystem::path path
  ) {
    if (width == 0 || height == 0 || face_size == 0) {
      return hierro::InvalidArgument("environment map: invalid dimensions");
    }
    const size_t expected_pixels = size_t(width) * height * 4u;
    if (rgba_pixels.size() < expected_pixels) {
      return hierro::InvalidArgument("environment map: pixel span is too small");
    }
    std::vector<float> pixels(rgba_pixels.begin(), rgba_pixels.begin() + expected_pixels);
    for (auto& value : pixels) {
      value = sanitize(value);
    }

    EnvironmentMapCpuData data;
    data.face_size = face_size;
    data.mip_levels = environment_mip_levels(face_size);
    data.path = std::move(path);
    data.sh_irradiance = project_sh_irradiance(width, height, pixels);
    data.mip_faces.resize(size_t(data.mip_levels) * 6u);

    for (uint32_t mip = 0; mip < data.mip_levels; ++mip) {
      const uint32_t size = std::max(1u, face_size >> mip);
      const float roughness = data.mip_levels > 1
        ? float(mip) / float(data.mip_levels - 1u)
        : 0.f;
      const size_t texel_count = size_t(size) * size;
      for (uint32_t face = 0; face < 6; ++face) {
        auto& bytes = data.mip_faces[size_t(mip) * 6u + face];
        bytes.resize(texel_count * 4u * sizeof(uint16_t));
        for (uint32_t y = 0; y < size; ++y) {
          const float v = (float(y) + 0.5f) / float(size);
          for (uint32_t x = 0; x < size; ++x) {
            const float u = (float(x) + 0.5f) / float(size);
            const glm::vec3 direction = cube_face_direction(face, u, v);
            glm::vec3 radiance = mip == 0
              ? sample_equirectangular(pixels, width, height, direction)
              : prefilter_specular(pixels, width, height, direction, roughness);
            radiance = glm::vec3(
              sanitize(radiance.r),
              sanitize(radiance.g),
              sanitize(radiance.b)
            );
            const size_t texel = (size_t(y) * size + x) * 4u;
            const uint16_t half_texel[4] {
              float_to_half(radiance.r),
              float_to_half(radiance.g),
              float_to_half(radiance.b),
              float_to_half(1.f),
            };
            std::memcpy(bytes.data() + texel * sizeof(uint16_t), half_texel, sizeof(half_texel));
          }
        }
      }
    }
    return data;
  }

  hierro::StatusOr<EnvironmentMapAsset>
  upload_environment_map(World& world, const EnvironmentMapCpuData& data) {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("EnvironmentMap requires RenderPlugin");
    }
    if (data.face_size == 0 || data.mip_levels == 0 || data.mip_faces.empty()) {
      return hierro::InvalidArgument("EnvironmentMap has no prefiltered cubemap data");
    }

    std::vector<std::span<const uint8_t>> mip_faces;
    mip_faces.reserve(data.mip_faces.size());
    for (const auto& face : data.mip_faces) {
      mip_faces.emplace_back(face.data(), face.size());
    }
    CubemapDesc desc;
    desc.face_size = data.face_size;
    desc.mip_levels = data.mip_levels;
    desc.format = Format::eR16G16B16A16Sfloat;
    desc.filter = TextureFilter::eLinear;
    desc.mip_face_data = mip_faces;
    HIERRO_ASSIGN_OR_RETURN(
      auto texture,
      Texture::create_cubemap(render->get_renderer(), desc)
    );
    static std::atomic<uint64_t> next_texture_name { 0 };
    const uint64_t serial = next_texture_name.fetch_add(1, std::memory_order_relaxed);
    const std::string base = data.path.empty()
      ? "environment_map.programmatic"
      : "environment_map:" + data.path.generic_string();
    HIERRO_ASSIGN_OR_RETURN(
      auto cube,
      render->resources().add_texture(base + "." + std::to_string(serial), std::move(texture))
    );

    EnvironmentMapAsset asset;
    asset.cubemap = cube;
    asset.face_size = data.face_size;
    asset.mip_levels = data.mip_levels;
    asset.sh_irradiance = data.sh_irradiance;
    asset.path = data.path;
    return asset;
  }
} // namespace

hierro::StatusOr<EnvironmentMapCpuData>
load_environment_map_cpu(const std::filesystem::path& path) {
  int width = 0;
  int height = 0;
  int channels = 0;
  float* raw = stbi_loadf(path.string().c_str(), &width, &height, &channels, STBI_rgb_alpha);
  if (!raw) {
    return hierro::IoError(
      "failed to load HDR environment map (" + path.string()
      + "): " + std::string(stbi_failure_reason() ? stbi_failure_reason() : "unknown")
    );
  }
  std::unique_ptr<float, decltype(&stbi_image_free)> pixels(raw, &stbi_image_free);
  if (width <= 0 || height <= 0) {
    return hierro::IoError("HDR environment map has invalid dimensions");
  }
  return prefilter_equirectangular(
    static_cast<uint32_t>(width),
    static_cast<uint32_t>(height),
    std::span<const float>(pixels.get(), size_t(width) * height * 4u),
    kDefaultFaceSize,
    path
  );
}

hierro::StatusOr<EnvironmentMapAsset> commit_environment_map(
  World& world,
  EnvironmentMapCpuData&& data,
  Handle<EnvironmentMapAsset> handle
) {
  auto* assets = world.try_resource<Assets<EnvironmentMapAsset>>();
  const EnvironmentMapAsset* previous = assets ? assets->get(handle) : nullptr;
  const TextureHandle previous_cubemap = previous ? previous->cubemap : TextureHandle {};
  HIERRO_ASSIGN_OR_RETURN(auto asset, upload_environment_map(world, data));
  if (previous_cubemap.valid()) {
    if (auto* render = world.try_resource<RenderDevice>(); render) {
      (void)render->resources().destroy(previous_cubemap);
    }
  }
  return asset;
}

hierro::StatusOr<Handle<EnvironmentMapAsset>> add_environment_map_from_equirectangular(
  World& world,
  uint32_t width,
  uint32_t height,
  std::span<const float> rgba_pixels,
  uint32_t face_size
) {
  HIERRO_ASSIGN_OR_RETURN(
    auto cpu,
    prefilter_equirectangular(width, height, rgba_pixels, face_size, {})
  );
  HIERRO_ASSIGN_OR_RETURN(auto asset, upload_environment_map(world, cpu));
  auto& assets = world.ensure_resource<Assets<EnvironmentMapAsset>>();
  return assets.add(std::move(asset));
}

} // namespace hierro

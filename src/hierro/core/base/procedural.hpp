#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>

namespace hierro {

// Deterministic PCG32. All operations are integer based except the explicit
// floating-point convenience helpers.
class Rng {
public:
  explicit Rng(uint64_t seed = 0x853c49e6748fea9bull) {
    this->state_ = 0u;
    this->increment_ = (seed << 1u) | 1u;
    this->next_u32();
    this->state_ += seed;
    this->next_u32();
  }

  uint32_t next_u32() {
    const uint64_t old = this->state_;
    this->state_ = old * 6364136223846793005ull + this->increment_;
    const uint32_t xorshifted = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
    const uint32_t rot = static_cast<uint32_t>(old >> 59u);
    return (xorshifted >> rot) | (xorshifted << ((0u - rot) & 31u));
  }

  float next_float() {
    return static_cast<float>(this->next_u32() >> 8u) * (1.0f / 16777216.0f);
  }

  float range(float min_v, float max_v) {
    if (max_v < min_v) {
      std::swap(min_v, max_v);
    }
    return min_v + (max_v - min_v) * this->next_float();
  }

  int32_t range_int(int32_t min_v, int32_t max_v) {
    if (max_v < min_v) {
      std::swap(min_v, max_v);
    }
    const uint64_t span = static_cast<uint64_t>(static_cast<int64_t>(max_v) - min_v) + 1u;
    if (span == 0u) {
      return min_v;
    }
    const uint64_t value = (static_cast<uint64_t>(this->next_u32()) << 32u) | this->next_u32();
    return static_cast<int32_t>(static_cast<int64_t>(min_v) + static_cast<int64_t>(value % span));
  }

  bool chance(float probability) {
    if (probability <= 0.f) {
      return false;
    }
    if (probability >= 1.f) {
      return true;
    }
    return this->next_float() < probability;
  }

private:
  uint64_t state_ = 0u;
  uint64_t increment_ = 1u;
};

namespace noise {
  namespace detail {
    inline uint32_t hash_u32(uint32_t value) {
      value ^= value >> 16u;
      value *= 0x7feb352du;
      value ^= value >> 15u;
      value *= 0x846ca68bu;
      value ^= value >> 16u;
      return value;
    }

    inline uint32_t hash2(int32_t x, int32_t y, uint32_t seed) {
      return hash_u32(
        static_cast<uint32_t>(x) * 0x8da6b343u ^ static_cast<uint32_t>(y) * 0xd8163841u ^ seed
      );
    }

    inline uint32_t hash3(int32_t x, int32_t y, int32_t z, uint32_t seed) {
      return hash_u32(
        static_cast<uint32_t>(x) * 0x8da6b343u ^ static_cast<uint32_t>(y) * 0xd8163841u
        ^ static_cast<uint32_t>(z) * 0xcb1ab31fu ^ seed
      );
    }

    inline float random01(uint32_t value) {
      return static_cast<float>(value >> 8u) * (1.0f / 16777216.0f);
    }

    inline float fade(float t) {
      return t * t * t * (t * (t * 6.f - 15.f) + 10.f);
    }

    inline glm::vec2 gradient2(uint32_t value) {
      switch (value & 7u) {
        case 0:
          return { 1.f, 0.f };
        case 1:
          return { -1.f, 0.f };
        case 2:
          return { 0.f, 1.f };
        case 3:
          return { 0.f, -1.f };
        case 4:
          return { 0.70710678f, 0.70710678f };
        case 5:
          return { -0.70710678f, 0.70710678f };
        case 6:
          return { 0.70710678f, -0.70710678f };
        default:
          return { -0.70710678f, -0.70710678f };
      }
    }

    inline float lerp(float a, float b, float t) {
      return a + (b - a) * t;
    }
  } // namespace detail

  inline float value2d(glm::vec2 p, uint32_t seed = 0) {
    const int32_t x0 = static_cast<int32_t>(std::floor(p.x));
    const int32_t y0 = static_cast<int32_t>(std::floor(p.y));
    const int32_t x1 = x0 + 1;
    const int32_t y1 = y0 + 1;
    const float tx = detail::fade(p.x - static_cast<float>(x0));
    const float ty = detail::fade(p.y - static_cast<float>(y0));
    const float a = detail::lerp(
      detail::random01(detail::hash2(x0, y0, seed)),
      detail::random01(detail::hash2(x1, y0, seed)),
      tx
    );
    const float b = detail::lerp(
      detail::random01(detail::hash2(x0, y1, seed)),
      detail::random01(detail::hash2(x1, y1, seed)),
      tx
    );
    return detail::lerp(a, b, ty);
  }

  inline float perlin2d(glm::vec2 p, uint32_t seed = 0) {
    const int32_t x0 = static_cast<int32_t>(std::floor(p.x));
    const int32_t y0 = static_cast<int32_t>(std::floor(p.y));
    const int32_t x1 = x0 + 1;
    const int32_t y1 = y0 + 1;
    const glm::vec2 f = p - glm::vec2(static_cast<float>(x0), static_cast<float>(y0));
    const glm::vec2 g00 = detail::gradient2(detail::hash2(x0, y0, seed));
    const glm::vec2 g10 = detail::gradient2(detail::hash2(x1, y0, seed));
    const glm::vec2 g01 = detail::gradient2(detail::hash2(x0, y1, seed));
    const glm::vec2 g11 = detail::gradient2(detail::hash2(x1, y1, seed));
    const float n00 = glm::dot(g00, f);
    const float n10 = glm::dot(g10, f - glm::vec2(1.f, 0.f));
    const float n01 = glm::dot(g01, f - glm::vec2(0.f, 1.f));
    const float n11 = glm::dot(g11, f - glm::vec2(1.f, 1.f));
    const float u = detail::fade(f.x);
    const float v = detail::fade(f.y);
    return detail::lerp(detail::lerp(n00, n10, u), detail::lerp(n01, n11, u), v);
  }

  inline float fbm2d(
    glm::vec2 p,
    uint32_t octaves = 4,
    float lacunarity = 2.f,
    float gain = 0.5f,
    uint32_t seed = 0
  ) {
    octaves = std::max(octaves, 1u);
    float frequency = 1.f;
    float amplitude = 1.f;
    float sum = 0.f;
    float normalization = 0.f;
    for (uint32_t octave = 0; octave < octaves; ++octave) {
      sum += perlin2d(p * frequency, seed + octave * 0x9e3779b9u) * amplitude;
      normalization += amplitude;
      frequency *= lacunarity;
      amplitude *= gain;
    }
    return normalization > 0.f ? sum / normalization : 0.f;
  }

  inline float value3d(glm::vec3 p, uint32_t seed = 0) {
    const int32_t x0 = static_cast<int32_t>(std::floor(p.x));
    const int32_t y0 = static_cast<int32_t>(std::floor(p.y));
    const int32_t z0 = static_cast<int32_t>(std::floor(p.z));
    const int32_t x1 = x0 + 1;
    const int32_t y1 = y0 + 1;
    const int32_t z1 = z0 + 1;
    const float tx = detail::fade(p.x - static_cast<float>(x0));
    const float ty = detail::fade(p.y - static_cast<float>(y0));
    const float tz = detail::fade(p.z - static_cast<float>(z0));
    const auto sample = [&](int32_t x, int32_t y, int32_t z) {
      return detail::random01(detail::hash3(x, y, z, seed));
    };
    const float a = detail::lerp(sample(x0, y0, z0), sample(x1, y0, z0), tx);
    const float b = detail::lerp(sample(x0, y1, z0), sample(x1, y1, z0), tx);
    const float c = detail::lerp(sample(x0, y0, z1), sample(x1, y0, z1), tx);
    const float d = detail::lerp(sample(x0, y1, z1), sample(x1, y1, z1), tx);
    return detail::lerp(detail::lerp(a, b, ty), detail::lerp(c, d, ty), tz);
  }

  inline float fbm3d(
    glm::vec3 p,
    uint32_t octaves = 4,
    float lacunarity = 2.f,
    float gain = 0.5f,
    uint32_t seed = 0
  ) {
    octaves = std::max(octaves, 1u);
    float frequency = 1.f;
    float amplitude = 1.f;
    float sum = 0.f;
    float normalization = 0.f;
    for (uint32_t octave = 0; octave < octaves; ++octave) {
      sum += value3d(p * frequency, seed + octave * 0x9e3779b9u) * amplitude;
      normalization += amplitude;
      frequency *= lacunarity;
      amplitude *= gain;
    }
    return normalization > 0.f ? sum / normalization : 0.f;
  }
} // namespace noise

} // namespace hierro

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>

namespace hierro {

// Fixed-size easing curve baked into a lookup table. Sampling is O(1) and
// allocation-free; construction may solve/sample the source curve once.
class EasingCurve {
public:
  static EasingCurve linear() {
    EasingCurve curve;
    constexpr float kScale = static_cast<float>(kSampleCount - 1);
    for (std::size_t i = 0; i < kSampleCount; ++i) {
      curve.samples_[i] = static_cast<float>(i) / kScale;
    }
    return curve;
  }

  static EasingCurve cubic_bezier(float x1, float y1, float x2, float y2) {
    const auto clamp_x = [](float value) {
      if (std::isnan(value)) {
        return 0.0f;
      }
      return std::clamp(value, 0.0f, 1.0f);
    };
    x1 = clamp_x(x1);
    x2 = clamp_x(x2);

    const auto value = [](float u, float p1, float p2) {
      const float v = 1.0f - u;
      return 3.0f * v * v * u * p1 + 3.0f * v * u * u * p2 + u * u * u;
    };
    const auto derivative = [](float u, float p1, float p2) {
      const float v = 1.0f - u;
      return 3.0f * v * v * p1 + 6.0f * v * u * (p2 - p1) + 3.0f * u * u * (1.0f - p2);
    };

    EasingCurve curve;
    constexpr float kStep = 1.0f / static_cast<float>(kSampleCount - 1);
    for (std::size_t i = 0; i < kSampleCount; ++i) {
      if (i == 0) {
        curve.samples_[i] = 0.0f;
        continue;
      }
      if (i == kSampleCount - 1) {
        curve.samples_[i] = 1.0f;
        continue;
      }

      const float t = static_cast<float>(i) * kStep;
      float u = t;
      bool solved = false;

      // Newton-Raphson; x(u) is monotonic because x1/x2 are clamped to [0,1].
      for (int iteration = 0; iteration < 8; ++iteration) {
        const float error = value(u, x1, x2) - t;
        if (std::fabs(error) < 1e-6f) {
          solved = true;
          break;
        }
        const float slope = derivative(u, x1, x2);
        if (std::fabs(slope) < 1e-6f) {
          break;
        }
        const float next = u - error / slope;
        if (!(next >= 0.0f && next <= 1.0f)) {
          break;
        }
        u = next;
      }

      if (!solved) {
        float lo = 0.0f;
        float hi = 1.0f;
        for (int iteration = 0; iteration < 32; ++iteration) {
          const float mid = 0.5f * (lo + hi);
          if (value(mid, x1, x2) < t) {
            lo = mid;
          } else {
            hi = mid;
          }
        }
        u = 0.5f * (lo + hi);
      }

      curve.samples_[i] = value(u, y1, y2);
    }
    return curve;
  }

  static EasingCurve from_samples(std::span<const float> values) {
    if (values.size() < 2) {
      return linear();
    }

    EasingCurve curve;
    const std::size_t last_index = values.size() - 1;
    const float last = static_cast<float>(last_index);
    constexpr float kScale = static_cast<float>(kSampleCount - 1);
    for (std::size_t i = 0; i < kSampleCount; ++i) {
      const float position = (static_cast<float>(i) / kScale) * last;
      const std::size_t index =
        std::min(static_cast<std::size_t>(position), last_index);
      const float fraction = position - static_cast<float>(index);
      const std::size_t next = std::min(index + 1, last_index);
      curve.samples_[i] = values[index] + (values[next] - values[index]) * fraction;
    }
    return curve;
  }

  template<typename Fn>
  static EasingCurve from_function(Fn&& fn) {
    EasingCurve curve;
    constexpr float kScale = static_cast<float>(kSampleCount - 1);
    for (std::size_t i = 0; i < kSampleCount; ++i) {
      const float t = static_cast<float>(i) / kScale;
      curve.samples_[i] = static_cast<float>(fn(t));
    }
    return curve;
  }

  static EasingCurve ease_in_quad() {
    return from_function([](float t) { return t * t; });
  }

  static EasingCurve ease_out_quad() {
    return from_function([](float t) { return t * (2.0f - t); });
  }

  static EasingCurve ease_in_out_quad() {
    return from_function([](float t) {
      if (t < 0.5f) {
        return 2.0f * t * t;
      }
      const float v = -2.0f * t + 2.0f;
      return 1.0f - v * v * 0.5f;
    });
  }

  static EasingCurve ease_in_cubic() {
    return from_function([](float t) { return t * t * t; });
  }

  static EasingCurve ease_out_cubic() {
    return from_function([](float t) {
      const float v = 1.0f - t;
      return 1.0f - v * v * v;
    });
  }

  static EasingCurve ease_in_out_cubic() {
    return from_function([](float t) {
      if (t < 0.5f) {
        return 4.0f * t * t * t;
      }
      const float v = -2.0f * t + 2.0f;
      return 1.0f - v * v * v * 0.5f;
    });
  }

  static EasingCurve ease_out_expo() {
    return from_function([](float t) {
      return t >= 1.0f ? 1.0f : 1.0f - std::exp2(-10.0f * t);
    });
  }

  static EasingCurve ease_in_out_sine() {
    return from_function([](float t) {
      constexpr float kPi = 3.14159265358979323846f;
      return 0.5f * (1.0f - std::cos(kPi * t));
    });
  }

  float sample(float t) const noexcept {
    if (std::isnan(t)) {
      return 0.0f;
    }
    if (t <= 0.0f) {
      return this->samples_.front();
    }
    if (t >= 1.0f) {
      return this->samples_.back();
    }

    constexpr float kScale = static_cast<float>(kSampleCount - 1);
    const float position = t * kScale;
    if (position >= kScale) {
      return this->samples_.back();
    }
    const std::size_t index = static_cast<std::size_t>(position);
    const float fraction = position - static_cast<float>(index);
    return this->samples_[index] + (this->samples_[index + 1] - this->samples_[index]) * fraction;
  }

private:
  static constexpr std::size_t kSampleCount = 129;
  EasingCurve() = default;

  std::array<float, kSampleCount> samples_ {};
};

} // namespace hierro

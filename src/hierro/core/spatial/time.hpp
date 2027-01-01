#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>

namespace hierro {

struct Time {
  float delta_seconds = 0.f;
  double elapsed_seconds = 0.0;
  float unscaled_delta_seconds = 0.f;
  double unscaled_elapsed_seconds = 0.0;
  float time_scale = 1.f;
  bool paused = false;
  uint64_t frame_count = 0;
  std::optional<float> fixed_delta;
};

struct FrameStats {
  float fps_avg = 0.f;
  float fps_min = 0.f;
  float fps_max = 0.f;
  float frame_ms = 0.f;
  float cpu_update_ms = 0.f;
  float cpu_extract_ms = 0.f;
  float cpu_render_ms = 0.f;
  bool has_sample = false;

  // Records one frame delta. Repeated calls for the same frame_count are
  // ignored, and invalid deltas are not sampled.
  void record(float delta_seconds, uint64_t frame_count);
  // Records this frame's CPU stage timings with light EMA smoothing.
  void record_cpu_timings(float update_ms, float extract_ms, float render_ms);

private:
  std::deque<float> samples_;
  float window_duration_seconds_ = 0.f;
  float refresh_elapsed_ = 0.f;
  uint64_t last_frame_count_ = 0;
  bool has_frame_ = false;
  bool cpu_timings_initialized_ = false;
};

enum class TimerMode : uint8_t { Once, Repeating };

// Lightweight countdown value type. A one-shot timer stops at its duration; a
// repeating timer wraps and counts every completed interval in a single tick.
class Timer {
public:
  static Timer from_seconds(float duration, TimerMode mode = TimerMode::Once) {
    Timer timer;
    timer.mode_ = mode;
    timer.set_duration(duration);
    return timer;
  }

  void tick(float delta_seconds) {
    if (this->mode_ != TimerMode::Repeating && this->finished_) {
      this->times_finished_this_tick_ = 0;
      return;
    }

    this->elapsed_ += std::max(delta_seconds, 0.f);
    this->finished_ = this->elapsed_ >= this->duration_;
    if (!this->finished_) {
      this->times_finished_this_tick_ = 0;
      return;
    }

    if (this->mode_ == TimerMode::Once) {
      this->elapsed_ = this->duration_;
      this->times_finished_this_tick_ = 1;
      return;
    }

    if (this->duration_ <= 0.f) {
      this->times_finished_this_tick_ = std::numeric_limits<uint32_t>::max();
      this->elapsed_ = 0.f;
      return;
    }

    const double cycles = std::floor(double(this->elapsed_) / double(this->duration_));
    this->times_finished_this_tick_ =
      cycles >= double(std::numeric_limits<uint32_t>::max())
      ? std::numeric_limits<uint32_t>::max()
      : static_cast<uint32_t>(cycles);
    this->elapsed_ -= this->duration_ * float(this->times_finished_this_tick_);
    if (this->elapsed_ < 0.f) {
      this->elapsed_ = 0.f;
    }
  }

  bool just_finished() const {
    return this->times_finished_this_tick_ > 0;
  }

  bool finished() const {
    return this->finished_;
  }

  uint32_t times_finished_this_tick() const {
    return this->times_finished_this_tick_;
  }

  float fraction() const {
    if (this->duration_ <= 0.f) {
      return 1.f;
    }
    return std::clamp(this->elapsed_ / this->duration_, 0.f, 1.f);
  }

  void reset() {
    this->elapsed_ = 0.f;
    this->finished_ = false;
    this->times_finished_this_tick_ = 0;
  }

  void set_duration(float duration) {
    this->duration_ = std::max(duration, 0.f);
  }

private:
  float duration_ = 0.f;
  float elapsed_ = 0.f;
  TimerMode mode_ = TimerMode::Once;
  bool finished_ = false;
  uint32_t times_finished_this_tick_ = 0;
};

class TimePlugin final: public Plugin {
public:
  explicit TimePlugin(std::optional<float> fixed_delta = std::nullopt);

  std::string_view name() const override;
  hierro::Status build(App& app) override;

private:
  std::optional<float> fixed_delta_;
  std::chrono::steady_clock::time_point last_ {};
};

} // namespace hierro

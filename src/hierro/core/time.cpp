#include "hierro/core/time.hpp"
#include "hierro/core/app.hpp"
#include <algorithm>

namespace hierro {

TimePlugin::TimePlugin(std::optional<float> fixed_delta) : fixed_delta_(fixed_delta) {}

std::string_view TimePlugin::name() const {
  return "time";
}

void FrameStats::record(float delta_seconds, uint64_t frame_count) {
  if (this->has_frame_ && frame_count == this->last_frame_count_) {
    return;
  }
  this->has_frame_ = true;
  this->last_frame_count_ = frame_count;
  if (!std::isfinite(delta_seconds) || delta_seconds <= 1e-5f) {
    return;
  }

  this->samples_.push_back(delta_seconds);
  this->window_duration_seconds_ += delta_seconds;
  while (this->samples_.size() > 1 && this->window_duration_seconds_ > 1.0f) {
    this->window_duration_seconds_ -= this->samples_.front();
    this->samples_.pop_front();
  }
  this->refresh_elapsed_ += delta_seconds;
  if (this->has_sample && this->refresh_elapsed_ < 0.35f) {
    return;
  }

  float min_delta = this->samples_.front();
  float max_delta = min_delta;
  for (const float sample : this->samples_) {
    min_delta = std::min(min_delta, sample);
    max_delta = std::max(max_delta, sample);
  }
  const float sample_count = static_cast<float>(this->samples_.size());
  const float duration = std::max(this->window_duration_seconds_, 1e-6f);
  this->fps_avg = sample_count / duration;
  this->fps_min = 1.0f / max_delta;
  this->fps_max = 1.0f / min_delta;
  this->frame_ms = (duration / sample_count) * 1000.0f;
  this->refresh_elapsed_ = 0.0f;
  this->has_sample = true;
}

void FrameStats::record_cpu_timings(float update_ms, float extract_ms, float render_ms) {
  if (!this->cpu_timings_initialized_) {
    this->cpu_update_ms = update_ms;
    this->cpu_extract_ms = extract_ms;
    this->cpu_render_ms = render_ms;
    this->cpu_timings_initialized_ = true;
    return;
  }
  constexpr float kEmaAlpha = 0.1f;
  this->cpu_update_ms += (update_ms - this->cpu_update_ms) * kEmaAlpha;
  this->cpu_extract_ms += (extract_ms - this->cpu_extract_ms) * kEmaAlpha;
  this->cpu_render_ms += (render_ms - this->cpu_render_ms) * kEmaAlpha;
}

hierro::Status TimePlugin::build(App& app) {
  app.insert_resource<Time>();
  app.insert_resource<FrameStats>();
  auto& time = app.world().resource<Time>();
  time.fixed_delta = this->fixed_delta_;
  this->last_ = std::chrono::steady_clock::now();

  app.add_system(Stage::First, [this](World& world) -> hierro::Status {
    auto& clock = world.resource<Time>();
    const auto now = std::chrono::steady_clock::now();
    const float unscaled_delta = this->fixed_delta_.has_value()
      ? *this->fixed_delta_
      : std::chrono::duration<float>(now - this->last_).count();
    if (!this->fixed_delta_) {
      this->last_ = now;
    }
    const float scale = std::max(clock.time_scale, 0.f);
    clock.unscaled_delta_seconds = unscaled_delta;
    clock.unscaled_elapsed_seconds += double(unscaled_delta);
    clock.delta_seconds = clock.paused ? 0.f : unscaled_delta * scale;
    clock.elapsed_seconds += double(clock.delta_seconds);
    ++clock.frame_count;
    world.resource<FrameStats>().record(
      clock.unscaled_delta_seconds,
      clock.frame_count
    );
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro

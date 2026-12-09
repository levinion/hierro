#include "hierro/core/time.hpp"
#include "hierro/core/app.hpp"
#include <algorithm>

namespace hierro {

TimePlugin::TimePlugin(std::optional<float> fixed_delta) : fixed_delta_(fixed_delta) {}

std::string_view TimePlugin::name() const {
  return "time";
}

hierro::Status TimePlugin::build(App& app) {
  app.insert_resource<Time>();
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
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro

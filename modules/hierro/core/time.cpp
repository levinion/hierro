#include "hierro/core/time.hpp"
#include "hierro/core/app.hpp"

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
    const float delta = this->fixed_delta_.has_value()
      ? *this->fixed_delta_
      : std::chrono::duration<float>(now - this->last_).count();
    if (!this->fixed_delta_) {
      this->last_ = now;
    }
    clock.delta_seconds = delta;
    clock.elapsed_seconds += double(delta);
    ++clock.frame_count;
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro

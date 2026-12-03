#include "hierro/core/app.hpp"

namespace hierro {

App::App() {
  this->add_event<AppExit>();
}

App::~App() = default;

hierro::Status App::update() {
  if (this->init_error_) {
    return std::unexpected(*this->init_error_);
  }
  if (!this->started_) {
    if (auto status = this->schedule_.run_stage(Stage::Startup, this->world_); !status) {
      return status;
    }
    this->started_ = true;
  }
  return this->schedule_.run_frame(this->world_);
}

hierro::Status App::run() {
  while (true) {
    if (auto status = this->update(); !status) {
      return status;
    }
    if (this->should_exit()) {
      return hierro::Ok();
    }
  }
}

bool App::should_exit() const {
  const auto* events = this->world_.try_resource<Events<AppExit>>();
  return events && !events->empty();
}

} // namespace hierro

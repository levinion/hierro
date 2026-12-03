#include "hierro/core/schedule.hpp"

namespace hierro {
namespace {
  bool valid_stage(Stage stage) {
    return static_cast<size_t>(stage) < static_cast<size_t>(Stage::Count);
  }
} // namespace

void Schedule::add_system(Stage stage, SystemFn fn) {
  if (!valid_stage(stage)) {
    return;
  }
  this->systems_[static_cast<size_t>(stage)].push_back(std::move(fn));
}

hierro::Status Schedule::run_stage(Stage stage, World& world) {
  if (!valid_stage(stage)) {
    return hierro::InvalidArgument("Schedule::run_stage: invalid stage");
  }
  for (auto& system : this->systems_[static_cast<size_t>(stage)]) {
    if (auto status = system(world); !status) {
      return status;
    }
  }
  return hierro::Ok();
}

hierro::Status Schedule::run_frame(World& world) {
  constexpr Stage stages[] = {
    Stage::First,         Stage::PreUpdate, Stage::Update, Stage::PostUpdate,
    Stage::RenderExtract, Stage::Render,    Stage::Last,
  };
  for (auto stage : stages) {
    if (auto status = this->run_stage(stage, world); !status) {
      return status;
    }
  }
  return hierro::Ok();
}

} // namespace hierro

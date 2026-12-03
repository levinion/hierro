#pragma once

#include "hierro/core/plugin.hpp"
#include <chrono>
#include <cstdint>
#include <optional>

namespace hierro {

struct Time {
  float delta_seconds = 0.f;
  double elapsed_seconds = 0.0;
  uint64_t frame_count = 0;
  std::optional<float> fixed_delta;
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

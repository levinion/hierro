#pragma once

#include "hierro/core/ecs/world.hpp"
#include <cstdint>
#include <optional>
#include <string_view>

namespace hierro {

enum class RenderQuality : uint8_t {
  Low = 0,
  Medium = 1,
  High = 2,
};

struct RenderQualityState {
  RenderQuality preset = RenderQuality::High;
};

std::string_view render_quality_name(RenderQuality quality);
std::optional<RenderQuality> parse_render_quality(std::string_view text);
void apply_render_quality(World& world, RenderQuality quality);

} // namespace hierro

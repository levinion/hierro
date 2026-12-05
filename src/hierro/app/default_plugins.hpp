#pragma once

#include "hierro/core/plugin_group.hpp"
#include <cstdint>
#include <string_view>

namespace hierro {

enum class MainRendererMode : uint8_t { Forward, Deferred, RayTrace };
enum class AntiAliasingMode : uint8_t { None, Msaa4x, Taa };
enum class OcclusionCullingMode : uint8_t { None = 0, HardwareQuery = 1, HiZ = 2 };

class DefaultPlugins final: public PluginGroup {
public:
  static PluginGroupBuilder build_default();

  std::string_view name() const override {
    return "default_plugins";
  }

  PluginGroupBuilder build() const override {
    return build_default();
  }
};

} // namespace hierro

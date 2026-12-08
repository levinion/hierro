#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/core/plugin_group.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>

namespace hierro {

enum class MainRendererMode : uint8_t { Forward, Deferred, RayTrace };
enum class OcclusionCullingMode : uint8_t { None = 0, HardwareQuery = 1, HiZ = 2 };

struct PbrConfig {
  MainRendererMode renderer = MainRendererMode::Forward;
  SampleCount msaa = SampleCount::e1;
  OcclusionCullingMode occlusion = OcclusionCullingMode::HardwareQuery;
  uint32_t shadow_cascades = 4;
  bool shadows = true;
  bool rt_fallback = false;
};

class PbrPlugin final: public Plugin {
public:
  PbrPlugin() = default;

  explicit PbrPlugin(PbrConfig config) : config_(config) {}

  std::string_view name() const override {
    return "pbr";
  }

  bool is_group() const override {
    return true;
  }

  hierro::Status build(App& app) override;

  static PluginGroupBuilder build_group(const PbrConfig& config);

  const PbrConfig& config() const {
    return this->config_;
  }

private:
  PbrConfig config_ {};
};

} // namespace hierro

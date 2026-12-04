#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace hierro {

struct FrameClusteredLights {
  static constexpr uint32_t kGridX = 16;
  static constexpr uint32_t kGridY = 9;
  static constexpr uint32_t kGridZ = 24;
  static constexpr uint32_t kMaxLightsPerCluster = 32;

  GpuAddress lights_buffer = 0;
  GpuAddress cluster_grid = 0; // uint2[kGridX * kGridY * kGridZ]: { offset, count }
  GpuAddress light_indices = 0; // uint[kGridX * kGridY * kGridZ * kMaxLightsPerCluster]
  uint32_t light_count = 0;
  float z_scale = 0.f;
  float z_bias = 0.f;
  bool valid = false;
};

class ClusteredLightPlugin final: public Plugin {
public:
  ClusteredLightPlugin();
  ~ClusteredLightPlugin() override;

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro

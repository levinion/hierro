#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/ecs/plugin_group.hpp"
#include "hierro/core/base/types.hpp"
#include <cstdint>
#include <utility>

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

  template<typename P, typename... Args>
  PluginGroupBuilder add(Args&&... args) const {
    auto builder = PbrPlugin::build_group(this->config_);
    builder.add<P>(std::forward<Args>(args)...);
    return builder;
  }

  template<typename P, typename... Args>
  PluginGroupBuilder set(Args&&... args) const {
    auto builder = PbrPlugin::build_group(this->config_);
    builder.set<P>(std::forward<Args>(args)...);
    return builder;
  }

  template<typename P>
  PluginGroupBuilder disable() const {
    auto builder = PbrPlugin::build_group(this->config_);
    builder.disable<P>();
    return builder;
  }

  template<typename P>
  PluginGroupBuilder enable() const {
    auto builder = PbrPlugin::build_group(this->config_);
    builder.enable<P>();
    return builder;
  }

  template<typename Old, typename New, typename... Args>
  PluginGroupBuilder replace(Args&&... args) const {
    auto builder = PbrPlugin::build_group(this->config_);
    builder.replace<Old, New>(std::forward<Args>(args)...);
    return builder;
  }

  const PbrConfig& config() const {
    return this->config_;
  }

private:
  PbrConfig config_ {};
};

} // namespace hierro

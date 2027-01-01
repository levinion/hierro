#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/base/types.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include <cstdint>
#include <filesystem>
#include <string>

namespace hierro {

struct GtaoTargets {
  ImageId ao_filtered {};
};

struct AmbientOcclusion {
  bool enabled = true;
  float radius = 0.65f;
  float intensity = 1.0f;
  float power = 1.25f;
  float falloff = 0.75f;
  uint32_t slice_count = 3;
  uint32_t steps_per_slice = 4;
  bool bilateral_blur = true;
  bool multi_bounce = true;
  bool debug_view = false;

  bool operator==(const AmbientOcclusion&) const = default;
};

struct GtaoConfig {
  Format ao_format = Format::eR8Unorm;
  std::filesystem::path shader_path = "shaders/hierro_scene_gtao.spv";
  std::filesystem::path blur_shader_path = "shaders/hierro_scene_gtao_blur.spv";
};

class GtaoPlugin final: public Plugin {
public:
  explicit GtaoPlugin(GtaoConfig config = {});

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  GtaoConfig config_;
  uint64_t frame_index_ = 0;
  PassId pass_ {};
  PassId blur_pass_ {};
};

} // namespace hierro

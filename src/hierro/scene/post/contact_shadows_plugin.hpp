#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/base/types.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include <cstdint>
#include <filesystem>
#include <string>

namespace hierro {

struct ContactShadowTargets {
  ImageId contact_shadow {};
};

struct ContactShadows {
  bool enabled = true;
  float max_distance = 4.0f;
  uint32_t max_steps = 16;
  float thickness = 0.15f;
  float normal_bias = 0.015f;
  float intensity = 1.0f;
  float edge_fade = 0.08f;
  bool debug_view = false;

  bool operator==(const ContactShadows&) const = default;
};

struct ContactShadowsConfig {
  Format shadow_format = Format::eR8Unorm;
  std::filesystem::path shader_path = "shaders/hierro_scene_contact_shadows.spv";
};

class ContactShadowsPlugin final: public Plugin {
public:
  explicit ContactShadowsPlugin(ContactShadowsConfig config = {});

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  ContactShadowsConfig config_;
  uint64_t frame_index_ = 0;
  PassId pass_ {};
};

} // namespace hierro

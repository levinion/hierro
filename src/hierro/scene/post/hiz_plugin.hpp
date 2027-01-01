#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include "hierro/scene/post/hiz_targets.hpp"
#include <filesystem>
#include <string_view>
#include <vector>

namespace hierro {

struct HizConfig {
  std::filesystem::path shader_path = "shaders/hierro_scene_hiz.spv";
};

class HiZPlugin final: public Plugin {
public:
  explicit HiZPlugin(HizConfig config = {});

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  HizConfig config_;
};

} // namespace hierro

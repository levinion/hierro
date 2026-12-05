#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include <filesystem>
#include <string_view>

namespace hierro {

struct HizConfig {
  std::string depth_input_name = std::string(graph_slots::kMainDepth);
  std::filesystem::path shader_path = "shaders/hierro_scene_hiz.spv";
};

class HiZPlugin final: public Plugin {
public:
  explicit HiZPlugin(HizConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  HizConfig config_;
};

} // namespace hierro

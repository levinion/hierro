#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include <filesystem>
#include <string>
#include <string_view>

namespace hierro {

struct TransparentPbrSettings {
  bool enabled = true;
};

struct TransparentPbrConfig {
  std::filesystem::path shader_path = "shaders/hierro_scene_mesh.spv";
  std::string color_input_name = std::string(graph_slots::kHdrColor);
  std::string depth_input_name = std::string(graph_slots::kMainDepth);
  std::string msaa_color_name = std::string(graph_slots::kMsaaColor);
  std::string shadow_input_prefix = "scene.shadow_map";
};

class TransparentPbrPlugin final: public Plugin {
public:
  explicit TransparentPbrPlugin(TransparentPbrConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  TransparentPbrConfig config_;
};

} // namespace hierro

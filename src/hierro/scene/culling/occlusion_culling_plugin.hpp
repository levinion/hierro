#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace hierro {

struct OcclusionCullingSettings {
  bool enabled = true;
};

struct OcclusionCullingConfig {
  uint32_t max_queries = 1024;
  std::string depth_input_name = std::string(graph_slots::kMainDepth);
  std::filesystem::path shader_path = "shaders/hierro_scene_occlusion.spv";
};

class OcclusionCullingPlugin final: public Plugin {
public:
  explicit OcclusionCullingPlugin(OcclusionCullingConfig config = {});
  ~OcclusionCullingPlugin() override;

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<PluginId> after_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  OcclusionCullingConfig config_;
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro

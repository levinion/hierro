#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/render/resource_id.hpp"
#include "hierro/scene/render_data.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace hierro {

struct HiZCullingSettings {
  bool enabled = true;
};

class Buffer;
class World;
class RenderGraph;
class RenderContext;

struct HiZCullingConfig {
  uint32_t max_draws = 8192;
  std::string depth_input_name = std::string(graph_slots::kMainDepth);
  std::filesystem::path shader_path = "shaders/hierro_scene_hiz_cull.spv";
};

class HiZCullingPlugin final: public Plugin {
public:
  explicit HiZCullingPlugin(HiZCullingConfig config = {});
  ~HiZCullingPlugin() override;

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<PluginId> after_plugins() const override;
  hierro::Status build(App& app) override;

private:
  void wire_main_renderer(RenderGraph& graph);
  hierro::Status update_objects(World& world);
  hierro::Status execute_cull(RenderContext& ctx, World& world, bool phase1);
  hierro::Status publish_stats(World& world);

  HiZCullingConfig config_;
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro

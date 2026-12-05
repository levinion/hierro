#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/render/resource_id.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace hierro {

class Buffer;
class World;
class RenderGraph;
class RenderContext;

// Per-frame indirect commands produced by HiZCullingPlugin. Renderers consume
// this resource when active; without it they record regular draws.
struct GpuIndirectDraws {
  const Buffer* phase1_commands = nullptr;
  const Buffer* phase2_commands = nullptr;
  BufferId phase1_buffer_id = INVALID_BUFFER_ID;
  BufferId phase2_buffer_id = INVALID_BUFFER_ID;
  uint32_t max_draws = 0;
  bool active = false;
};

struct HiZCullingConfig {
  uint32_t max_draws = 8192;
  std::string depth_input_name = "scene.main_depth";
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

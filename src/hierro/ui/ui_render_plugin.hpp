#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace hierro {

class AssetServer;
class Canvas2D;
class RenderContext;
class RenderGraph;
class World;
struct UiBlurRegion;
struct UiDrawCmd;
struct UiDrawList;

struct UiRenderConfig {
  ImageId target = ImageId::swapchain();
  std::filesystem::path blur_shader_path = "shaders/hierro_ui_blur.spv";
  std::filesystem::path font_path;
  // Optional fallback chain, in search order (e.g. CJK then emoji). Loaded
  // without eagerly rasterizing their full character sets.
  std::vector<std::filesystem::path> fallback_font_paths;
  float font_size = 14.f;
  ImageId blur_input = ImageId{};
};

class UiRenderPlugin final: public Plugin {
public:
  explicit UiRenderPlugin(UiRenderConfig config = {});
  ~UiRenderPlugin() override;

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<PluginId> after_plugins() const override;
  hierro::Status build(App& app) override;

private:
  void register_font_loader(AssetServer& server);
  hierro::Status load_default_font(World& world);
  void sync_blur_pass_state(World& world);
  hierro::Status setup_render_passes(World& world);
  hierro::Status add_blur_pass(
    RenderGraph& graph,
    World& world,
    std::string name,
    ImageId source,
    ImageId destination,
    uint32_t source_divisor,
    uint32_t mode
  );
  hierro::Status execute_ui_overlay(World& world, RenderContext& ctx);
  hierro::Status draw_blur_region(
    Canvas2D& canvas,
    RenderContext& ctx,
    const UiBlurRegion& region,
    float screen_width,
    float screen_height
  );
  hierro::Status draw_ui_command(
    Canvas2D& canvas,
    RenderContext& ctx,
    const UiDrawList& list,
    const UiDrawCmd& command
  );

  UiRenderConfig config_;
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro

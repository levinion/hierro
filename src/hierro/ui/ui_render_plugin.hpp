#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/render/resource_id.hpp"
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace hierro {

struct UiRenderConfig {
  ImageId target = SWAPCHAIN_ID;
  std::filesystem::path shader_path = "shaders/hierro_ui.spv";
  std::filesystem::path blur_shader_path = "shaders/hierro_ui_blur.spv";
  std::filesystem::path font_path;
  // Optional fallback chain, in search order (e.g. CJK then emoji). Loaded
  // without eagerly rasterizing their full character sets.
  std::vector<std::filesystem::path> fallback_font_paths;
  float font_size = 14.f;
  std::string blur_input_name = "scene.final_color";
  std::string blur_fallback_input_name = "scene.main_color";
  std::vector<std::string> extra_read_image_names;
};

class UiRenderPlugin final: public Plugin {
public:
  explicit UiRenderPlugin(UiRenderConfig config = {});
  ~UiRenderPlugin() override;

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  UiRenderConfig config_;
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro

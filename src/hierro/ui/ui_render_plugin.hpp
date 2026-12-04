#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/render/resource_id.hpp"
#include <filesystem>

namespace hierro {

struct UiRenderConfig {
  ImageId target = SWAPCHAIN_ID;
  std::filesystem::path shader_path = "shaders/hierro_ui.spv";
};

class UiRenderPlugin final: public Plugin {
public:
  explicit UiRenderPlugin(UiRenderConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  UiRenderConfig config_;
};

} // namespace hierro

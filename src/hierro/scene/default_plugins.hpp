#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/window/window.hpp"
#include <optional>

namespace hierro {

class DefaultPlugins final: public Plugin {
public:
  explicit DefaultPlugins(
    bool windowed = true,
    WindowConfig window_config = {},
    RenderConfig render_config = {},
    std::optional<float> fixed_delta = std::nullopt,
    bool enable_mesh_render = true,
    bool enable_input = true
  );

  std::string_view name() const override;
  hierro::Status build(App& app) override;

private:
  bool windowed_ = true;
  WindowConfig window_config_;
  RenderConfig render_config_;
  std::optional<float> fixed_delta_;
  bool enable_mesh_render_;
  bool enable_input_;
};

} // namespace hierro

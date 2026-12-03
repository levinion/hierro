#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/renderer/canvas.hpp"
#include <optional>
#include <string_view>

namespace hierro {

class DefaultPlugins final: public Plugin {
public:
  explicit DefaultPlugins(
    CanvasSpec spec = CanvasSpec::windowed(),
    std::optional<float> fixed_delta = std::nullopt,
    bool enable_mesh_render = true
  );

  std::string_view name() const override;
  hierro::Status build(App& app) override;

private:
  CanvasSpec spec_;
  std::optional<float> fixed_delta_;
  bool enable_mesh_render_;
};

} // namespace hierro

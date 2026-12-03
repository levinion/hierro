#pragma once

#include "hierro/core/input.hpp"
#include "hierro/core/plugin.hpp"
#include "hierro/render/canvas.hpp"
#include <optional>
#include <string_view>

namespace hierro {

class DefaultPlugins final: public Plugin {
public:
  explicit DefaultPlugins(
    CanvasSpec spec = CanvasSpec::windowed(),
    std::optional<float> fixed_delta = std::nullopt,
    bool enable_mesh_render = true,
    bool enable_input = true
  );

  std::string_view name() const override;
  hierro::Status build(App& app) override;

private:
  CanvasSpec spec_;
  std::optional<float> fixed_delta_;
  bool enable_mesh_render_;
  bool enable_input_;
};

} // namespace hierro

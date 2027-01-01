#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/ui/ui_components.hpp"

namespace hierro {

class App;
class World;

// Pure CPU layout/interaction scheduler for UiNode hierarchies. It only needs
// Input and can run without RenderDevice or SurfaceProvider (for example when a
// host such as ura consumes UiDrawQueue with its own renderer).
class UiTreePlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;
};

namespace detail {
  // Shared scheduler installation used by UiTreePlugin and as a fallback for
  // hosts that register UiRenderPlugin without UiTreePlugin.
  void install_ui_tree_systems(App& app);
} // namespace detail

// Lays out every UiNode hierarchy, submits its draw and hit-test data, and
// updates UiInteraction state. Call after input and before the frame's pointer
// capture is finalized; UiTreePlugin installs it in Stage::PostUpdate.
void update_ui_tree(World& world);

} // namespace hierro

#pragma once

#include "hierro/ui/ui_components.hpp"

namespace hierro {

class World;

// Lays out every UiNode hierarchy, submits its draw and hit-test data, and
// updates UiInteraction state. Call after input and before the frame's pointer
// capture is finalized; UiRenderPlugin installs it in Stage::PostUpdate.
void update_ui_tree(World& world);

} // namespace hierro

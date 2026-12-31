#pragma once

#include "hierro/ipc/remote_plugin.hpp"

namespace hierro {

class App;

// Registers unified input/clipboard injection RPCs and the Stage::First
// auto-release driver for tap/click injection.
void register_input_remote_methods(RemoteServer& server, App& app);

} // namespace hierro

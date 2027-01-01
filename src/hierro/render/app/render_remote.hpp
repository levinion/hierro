#pragma once

namespace hierro {

class RemoteServer;

// Registers render/* debug and benchmarking RPC methods when IPC is built.
void register_render_remote_methods(RemoteServer& remote);

} // namespace hierro

#pragma once

#include "hierro/ipc/server.hpp"
#include <functional>
#include <utility>
#include <vector>

namespace hierro {

class World;

// World resource that collects deferred IPC method registrars. Plugins can
// add registrars during build() and the transport owner can register_all()
// once all plugins are ready.
class IpcMethodRegistry {
public:
  using Registrar = std::function<void(IpcServer&, World&)>;

  void add_registrar(Registrar registrar) {
    if (registrar) {
      this->registrars_.push_back(std::move(registrar));
    }
  }

  void register_all(IpcServer& server, World& world) const {
    for (const auto& registrar : this->registrars_) {
      if (registrar) {
        registrar(server, world);
      }
    }
  }

private:
  std::vector<Registrar> registrars_;
};

} // namespace hierro

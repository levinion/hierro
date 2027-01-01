#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/core/asset/type_registry.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/ipc/json_helpers.hpp"
#include "hierro/ipc/server.hpp"
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>

namespace hierro {

struct RemoteConfig {
  std::string socket_path;
  bool enabled = true;
};

class RemotePlugin;

// World resource owning the IPC server and the component/resource registry.
// All handlers execute on the main thread during Stage::First polling.
class RemoteServer {
public:
  using MethodHandler = std::function<StatusOr<IpcJson>(World&, const IpcJson&)>;
  using AsyncMethodHandler = std::function<void(World&, const IpcJson&, IpcReplyFn)>;

  RemoteServer() = default;
  explicit RemoteServer(World* world) : world_(world) {}

  RemoteServer(const RemoteServer&) = delete;
  RemoteServer& operator=(const RemoteServer&) = delete;

  IpcServer& ipc() {
    return this->ipc_;
  }

  const IpcServer& ipc() const {
    return this->ipc_;
  }

  TypeRegistry& registry() {
    return this->world_->ensure_resource<TypeRegistry>();
  }

  const TypeRegistry& registry() const {
    static const TypeRegistry empty;
    if (!this->world_) {
      return empty;
    }
    const auto* types = this->world_->try_resource<TypeRegistry>();
    return types ? *types : empty;
  }

  void register_method(std::string name, MethodHandler handler) {
    const auto key = name;
    this->methods_.insert_or_assign(key, std::move(handler));
    this->ipc_.register_method(
      std::move(name),
      [this, key](const IpcJson& params) -> StatusOr<IpcJson> {
        return this->dispatch_local(key, params);
      }
    );
  }

  void register_async_method(std::string name, AsyncMethodHandler handler) {
    this->ipc_.register_async_method(
      std::move(name),
      [this, handler = std::move(handler)](const IpcJson& params, IpcReplyFn reply) mutable {
        if (!this->world_) {
          reply.error(Code::FailedPrecondition, "remote server is not bound to a World");
          return;
        }
        handler(*this->world_, params, std::move(reply));
      }
    );
  }

  template<typename T>
  void register_component(std::string name) {
    this->registry().register_component<T>(std::move(name));
  }

  template<typename T>
  void register_resource(std::string name) {
    this->registry().register_resource<T>(std::move(name));
  }

  void publish_event(std::string_view event, const IpcJson& data) {
    this->ipc_.publish_event(event, data);
  }

  // Invokes a registered synchronous method without a socket. Useful for
  // tooling and pure in-memory tests.
  StatusOr<IpcJson> call(std::string_view method, const IpcJson& params = {}) {
    return this->dispatch_local(method, params);
  }

private:
  friend class RemotePlugin;

  void bind_world(World& world) {
    this->world_ = &world;
  }

  StatusOr<IpcJson> dispatch_local(std::string_view method, const IpcJson& params) {
    if (!this->world_) {
      return NotInitialized("remote server is not bound to a World");
    }
    const auto found = this->methods_.find(method);
    if (found == this->methods_.end()) {
      return NotFound("unknown method: " + std::string(method));
    }
    return found->second(*this->world_, params);
  }

  IpcServer ipc_;
  std::map<std::string, MethodHandler, std::less<>> methods_;
  World* world_ = nullptr;
};

class RemotePlugin final: public Plugin {
public:
  explicit RemotePlugin(RemoteConfig config = {});

  std::string_view name() const override;
  hierro::Status build(App& app) override;
  hierro::Status finish(App& app) override;

private:
  RemoteConfig config_;
};

} // namespace hierro

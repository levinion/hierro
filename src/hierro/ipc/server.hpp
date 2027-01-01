#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/core/asset/type_registry.hpp"
#include "hierro/core/base/unique_fd.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <unordered_map>
#include <vector>

namespace hierro {

using IpcJson = JsonValue;

class IpcServer;

// Completion callback for async methods. Reply at most once with either a
// result or an error message.
class IpcReplyFn {
public:
  IpcReplyFn() = default;

  void operator()(const IpcJson& result) const;
  void error(std::string message) const;
  void error(Code code, std::string message) const;

private:
  friend class IpcServer;

  IpcReplyFn(IpcServer* server, uint64_t client_id, uint64_t request_id)
    : server_(server), client_id_(client_id), request_id_(request_id) {}

  IpcServer* server_ = nullptr;
  uint64_t client_id_ = 0;
  uint64_t request_id_ = 0;
};

namespace ipc_typed_detail {

template<typename T>
struct ExpectedTraits {
  static constexpr bool is_expected = false;
  using value_type = void;
};

template<typename T>
struct ExpectedTraits<std::expected<T, Error>> {
  static constexpr bool is_expected = true;
  using value_type = T;
};

template<typename Request>
inline Status decode_params(const IpcJson& params, Request& request) {
  const auto encoded = glz::write_json(params);
  if (!encoded) {
    return Internal("failed to encode IPC request params");
  }
  const auto ec = glz::read<glz::opts { .error_on_unknown_keys = false }>(request, *encoded);
  if (ec) {
    std::string message = "invalid IPC request params";
    if (!ec.custom_error_message.empty()) {
      message += ": ";
      message += ec.custom_error_message;
    }
    return InvalidArgument(std::move(message));
  }
  return Ok();
}

template<typename Response>
inline StatusOr<IpcJson> encode_result(const Response& response) {
  if constexpr (std::is_same_v<std::decay_t<Response>, IpcJson>) {
    return response;
  } else {
    const auto encoded = glz::write_json(response);
    if (!encoded) {
      return Internal("failed to encode typed IPC response");
    }
    auto parsed = glz::read_json<IpcJson>(*encoded);
    if (!parsed) {
      return Internal("failed to decode typed IPC response");
    }
    return std::move(*parsed);
  }
}

template<typename Response, typename Handler, typename... Args>
inline StatusOr<IpcJson> invoke_handler(Handler& handler, Args&&... args) {
  using Return = std::decay_t<std::invoke_result_t<Handler&, Args...>>;
  using Traits = ExpectedTraits<Return>;
  using Unwrapped = std::conditional_t<Traits::is_expected, typename Traits::value_type, Return>;
  if constexpr (std::is_void_v<Response>) {
    static_assert(
      std::is_void_v<Unwrapped>,
      "register_typed<Request, void> handler must return void or Status"
    );
  } else {
    static_assert(
      !std::is_void_v<Unwrapped> && std::is_convertible_v<Unwrapped, Response>,
      "register_typed<Request, Response> handler return type must match Response"
    );
  }
  if constexpr (Traits::is_expected) {
    auto result = std::invoke(handler, std::forward<Args>(args)...);
    if (!result) {
      return std::unexpected(result.error());
    }
    if constexpr (std::is_void_v<typename Traits::value_type>) {
      return IpcJson {};
    } else {
      return encode_result(static_cast<Response>(std::move(*result)));
    }
  } else if constexpr (std::is_void_v<Return>) {
    std::invoke(handler, std::forward<Args>(args)...);
    return IpcJson {};
  } else {
    return encode_result(static_cast<Response>(std::invoke(handler, std::forward<Args>(args)...)));
  }
}

} // namespace ipc_typed_detail

// Line-delimited JSON-RPC server on a caller-supplied Unix domain socket path.
// Methods are either synchronous (returning a StatusOr<IpcJson>) or
// asynchronous (receiving an IpcReplyFn that may be called from another
// thread).
class IpcServer {
public:
  using SyncHandler = std::function<StatusOr<IpcJson>(const IpcJson& params)>;
  using AsyncHandler = std::function<void(const IpcJson& params, IpcReplyFn reply)>;
  using ClientHandler = std::function<void(int fd)>;
  using WriteStateHandler = std::function<void(int fd, bool writable)>;

  IpcServer();
  ~IpcServer();

  IpcServer(const IpcServer&) = delete;
  IpcServer& operator=(const IpcServer&) = delete;

  Status listen(std::string path);
  void close();

  int fd() const {
    return this->listen_fd_.get();
  }

  const std::string& path() const {
    return this->path_;
  }

  void poll_once(int timeout_ms);
  void handle_listen_readable();
  void handle_client_readable(int fd);
  void handle_client_writable(int fd);
  void handle_client_event(int fd, uint32_t events);

  void register_method(std::string name, SyncHandler handler);
  void register_async_method(std::string name, AsyncHandler handler);
  void register_builtin_methods(std::string_view version);

  template<typename Request, typename Response, typename Fn>
  void register_typed(std::string name, Fn&& handler) {
    using Handler = std::decay_t<Fn>;
    Handler fn(std::forward<Fn>(handler));
    this->register_method(
      std::move(name),
      [fn = std::move(fn)](const IpcJson& params) mutable -> StatusOr<IpcJson> {
        if constexpr (std::is_void_v<Request>) {
          return ipc_typed_detail::invoke_handler<Response>(fn);
        } else {
          Request request {};
          HIERRO_RETURN_IF_ERROR(ipc_typed_detail::decode_params(params, request));
          if constexpr (std::is_invocable_v<Handler&, Request&>) {
            return ipc_typed_detail::invoke_handler<Response>(fn, request);
          } else {
            return ipc_typed_detail::invoke_handler<Response>(fn, std::move(request));
          }
        }
      }
    );
  }

  std::vector<std::string> methods() const;

  void subscribe(uint64_t client_id, std::vector<std::string> events);
  bool has_event_subscribers(std::string_view event_name) const;

  uint64_t current_client_id() const {
    return this->active_client_id_;
  }

  void publish_event(std::string_view event_name, const IpcJson& data);

  void set_client_open_handler(ClientHandler handler);
  void set_client_close_handler(ClientHandler handler);
  void set_write_state_handler(WriteStateHandler handler);

private:
  friend class IpcReplyFn;

  struct Client {
    UniqueFd fd;
    uint64_t id = 0;
    std::string input;
    std::string output;
    std::set<std::string, std::less<>> subscriptions;
    bool discarding = false;
  };

  struct Method {
    SyncHandler sync;
    AsyncHandler async;
  };

  void accept_clients();
  void close_client(int fd);
  void read_client(Client& client);
  void dispatch_line(Client& client, std::string_view line);
  void queue_response(uint64_t client_id, uint64_t request_id, const IpcJson& result);
  void queue_error(uint64_t client_id, uint64_t request_id, Code code, std::string message);
  bool queue_line(Client& client, std::string line);
  bool flush_client(Client& client);
  void notify_write_state(int fd, bool writable);

  UniqueFd listen_fd_;
  std::string path_;
  uint64_t next_client_id_ = 1;
  uint64_t active_client_id_ = 0;

  struct Mutex;
  std::unique_ptr<Mutex> mutex_;

  std::unordered_map<int, Client> clients_;
  std::unordered_map<std::string, Method> methods_;
  ClientHandler client_open_;
  ClientHandler client_close_;
  WriteStateHandler write_state_;
};

} // namespace hierro

#include "hierro/ipc/registry.hpp"

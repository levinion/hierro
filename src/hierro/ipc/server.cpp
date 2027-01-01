#include "hierro/ipc/server.hpp"

#include "hierro/ipc/internal/json.hpp"
#include "hierro/ipc/internal/socket_util.hpp"
#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

namespace hierro {

namespace {

uint64_t request_id_value(const IpcJson& request) {
  if (const auto* id = ipc_detail::object_member(request, "id")) {
    if (const auto value = ipc_detail::json_id(*id)) {
      return *value;
    }
  }
  return 0;
}

IpcJson ok_response(const IpcJson& id, const IpcJson& result) {
  return IpcJson {
    { "id", id },
    { "ok", true },
    { "result", result },
  };
}

IpcJson error_response(const IpcJson& id, Code code, std::string_view message) {
  return IpcJson {
    { "id", id },
    { "ok", false },
    { "code", std::string(to_string(code)) },
    { "error", std::string(message) },
  };
}

// Reports whether some process is currently accepting connections on
// `address`. A socket file whose owner died (crash, SIGKILL) refuses the
// connection with ECONNREFUSED and may be replaced; anything we cannot prove
// dead -- EACCES, a full backlog -- counts as live so a second server can
// never take over a running instance's socket.
bool ipc_socket_is_live(const sockaddr_un& address) {
  UniqueFd probe(::socket(AF_UNIX, SOCK_STREAM, 0));
  // Fail closed: without a probe socket we cannot prove the path is dead, so
  // refuse to replace it rather than risk stealing a live server's socket.
  if (!probe.valid()) {
    return true;
  }
  (void)::fcntl(probe.get(), F_SETFD, FD_CLOEXEC);
  const int connected = ::connect(
    probe.get(),
    reinterpret_cast<const sockaddr*>(&address),
    sizeof(address)
  );
  const int error = errno;
  if (connected == 0) {
    return true;
  }
  return error != ECONNREFUSED && error != ENOENT;
}

} // namespace

struct IpcServer::Mutex {
  std::recursive_mutex value;
};

IpcServer::IpcServer() : mutex_(std::make_unique<Mutex>()) {}

IpcServer::~IpcServer() {
  this->close();
}

Status IpcServer::listen(std::string path) {
  this->close();
  const auto parsed_address = ipc_detail::make_unix_address(path);
  if (!parsed_address) {
    return std::unexpected(parsed_address.error());
  }
  sockaddr_un address = *parsed_address;

  // Refuse to replace a socket that a live process still serves. An
  // unconditional unlink() would let a second server steal a running
  // instance's path, leaving the first server listening on an unlinked inode
  // that no client could reach.
  struct stat existing {};
  if (::lstat(path.c_str(), &existing) == 0) {
    if (!S_ISSOCK(existing.st_mode)) {
      return IoError("refusing to replace non-socket IPC path: " + path);
    }
    if (ipc_socket_is_live(address)) {
      return IoError("IPC socket is already served by a live process: " + path);
    }
  }

  UniqueFd fd(::socket(AF_UNIX, SOCK_STREAM, 0));
  if (!fd.valid()) {
    return IoError(
      std::string("failed to create IPC socket: ") + std::strerror(errno)
    );
  }
  if (!ipc_detail::configure_socket(fd.get())) {
    return IoError(
      std::string("failed to configure IPC socket: ") + std::strerror(errno)
    );
  }

  ::unlink(path.c_str());
  if (::bind(fd.get(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) == -1) {
    return IoError(
      std::string("failed to bind IPC socket: ") + std::strerror(errno)
    );
  }
  if (::listen(fd.get(), 16) == -1) {
    const auto error =
      std::string("failed to listen on IPC socket: ") + std::strerror(errno);
    ::unlink(path.c_str());
    return IoError(error);
  }

  this->listen_fd_ = std::move(fd);
  this->path_ = std::move(path);
  return Ok();
}

void IpcServer::close() {
  std::scoped_lock lock(this->mutex_->value);
  std::vector<int> closed_fds;
  closed_fds.reserve(this->clients_.size());
  for (auto& [fd, client] : this->clients_) {
    client.fd.reset();
    closed_fds.push_back(fd);
  }
  this->clients_.clear();
  for (const int fd : closed_fds) {
    if (this->client_close_) {
      this->client_close_(fd);
    }
  }
  this->listen_fd_.reset();
  if (!this->path_.empty()) {
    ::unlink(this->path_.c_str());
    this->path_.clear();
  }
}

void IpcServer::set_client_open_handler(ClientHandler handler) {
  std::scoped_lock lock(this->mutex_->value);
  this->client_open_ = std::move(handler);
}

void IpcServer::set_client_close_handler(ClientHandler handler) {
  std::scoped_lock lock(this->mutex_->value);
  this->client_close_ = std::move(handler);
}

void IpcServer::set_write_state_handler(WriteStateHandler handler) {
  std::scoped_lock lock(this->mutex_->value);
  this->write_state_ = std::move(handler);
}

void IpcServer::register_method(std::string name, SyncHandler handler) {
  std::scoped_lock lock(this->mutex_->value);
  this->methods_.insert_or_assign(
    std::move(name),
    Method { .sync = std::move(handler), .async = nullptr }
  );
}

void IpcServer::register_async_method(std::string name, AsyncHandler handler) {
  std::scoped_lock lock(this->mutex_->value);
  this->methods_.insert_or_assign(
    std::move(name),
    Method { .sync = nullptr, .async = std::move(handler) }
  );
}

void IpcServer::register_builtin_methods(std::string_view version) {
  const std::string version_text(version);
  this->register_method(
    "ping",
    [version_text](const IpcJson&) -> StatusOr<IpcJson> {
      return IpcJson {
        { "pong", true },
        { "version", version_text },
      };
    }
  );
  this->register_method(
    "methods",
    [this](const IpcJson&) -> StatusOr<IpcJson> {
      auto names = this->methods();
      std::sort(names.begin(), names.end());
      IpcJson::array_t array;
      array.reserve(names.size());
      for (auto& name : names) {
        array.emplace_back(std::move(name));
      }
      return IpcJson(std::move(array));
    }
  );
  this->register_method(
    "subscribe",
    [this](const IpcJson& params) -> StatusOr<IpcJson> {
      std::vector<std::string> events;
      if (params.is_null()) {
        events.push_back("*");
      } else if (!params.is_object()) {
        return InvalidArgument("subscribe 'params' must be an object");
      } else {
        const auto* value = ipc_detail::object_member(params, "events");
        if (!value || value->is_null()) {
          events.push_back("*");
        } else {
          const auto* array = value->get_if<IpcJson::array_t>();
          if (!array) {
            return InvalidArgument("subscribe 'events' must be an array of strings");
          }
          events.reserve(array->size());
          for (const auto& item : *array) {
            if (!item.is_string()) {
              return InvalidArgument("subscribe 'events' must contain only strings");
            }
            events.push_back(item.get<std::string>());
          }
        }
      }
      this->subscribe(this->current_client_id(), events);
      IpcJson::array_t subscribed;
      subscribed.reserve(events.size());
      for (auto& event : events) {
        subscribed.emplace_back(std::move(event));
      }
      IpcJson result;
      result["subscribed"] = IpcJson(std::move(subscribed));
      return result;
    }
  );
}

std::vector<std::string> IpcServer::methods() const {
  std::scoped_lock lock(this->mutex_->value);
  std::vector<std::string> result;
  result.reserve(this->methods_.size());
  for (const auto& [name, _] : this->methods_) {
    result.push_back(name);
  }
  return result;
}

bool IpcServer::has_event_subscribers(std::string_view event_name) const {
  std::scoped_lock lock(this->mutex_->value);
  for (const auto& [_, client] : this->clients_) {
    if (
      client.subscriptions.contains(event_name)
      || client.subscriptions.contains("*")
    ) {
      return true;
    }
  }
  return false;
}

void IpcServer::subscribe(uint64_t client_id, std::vector<std::string> events) {
  std::scoped_lock lock(this->mutex_->value);
  for (auto& [_, client] : this->clients_) {
    if (client.id != client_id) {
      continue;
    }
    for (auto& event : events) {
      client.subscriptions.insert(std::move(event));
    }
    return;
  }
}

void IpcServer::accept_clients() {
  std::scoped_lock lock(this->mutex_->value);
  if (!this->listen_fd_.valid()) {
    return;
  }

  while (true) {
    const int fd = ::accept(this->listen_fd_.get(), nullptr, nullptr);
    if (fd == -1) {
      if (errno == EINTR) {
        continue;
      }
      break;
    }

    UniqueFd accepted(fd);
    if (!ipc_detail::configure_socket(accepted.get())) {
      continue;
    }
    Client client;
    client.fd = std::move(accepted);
    client.id = this->next_client_id_++;
    const int client_fd = client.fd.get();
    this->clients_.emplace(client_fd, std::move(client));
    if (this->client_open_) {
      this->client_open_(client_fd);
    }
  }
}

void IpcServer::close_client(int fd) {
  auto it = this->clients_.find(fd);
  if (it == this->clients_.end()) {
    return;
  }
  this->clients_.erase(it);
  if (this->client_close_) {
    this->client_close_(fd);
  }
}

void IpcServer::notify_write_state(int fd, bool writable) {
  if (this->write_state_) {
    this->write_state_(fd, writable);
  }
}

bool IpcServer::queue_line(Client& client, std::string line) {
  line.push_back('\n');
  const bool was_empty = client.output.empty();
  client.output += std::move(line);
  if (was_empty) {
    this->notify_write_state(client.fd.get(), true);
  }
  return this->flush_client(client);
}

bool IpcServer::flush_client(Client& client) {
  while (!client.output.empty()) {
    const auto n = ipc_detail::send_nosigpipe(
      client.fd.get(),
      client.output.data(),
      client.output.size()
    );
    if (n > 0) {
      client.output.erase(0, static_cast<std::size_t>(n));
      continue;
    }
    if (n == -1 && errno == EINTR) {
      continue;
    }
    if (n == -1 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      return true;
    }
    const int fd = client.fd.get();
    this->close_client(fd);
    return false;
  }
  this->notify_write_state(client.fd.get(), false);
  return true;
}

void IpcServer::queue_response(
  uint64_t client_id,
  uint64_t request_id,
  const IpcJson& result
) {
  std::scoped_lock lock(this->mutex_->value);
  for (auto& [_, client] : this->clients_) {
    if (client.id != client_id) {
      continue;
    }
    auto line = ipc_detail::stringify_generic_json(
      ok_response(IpcJson(request_id), result)
    );
    if (!line.empty()) {
      this->queue_line(client, std::move(line));
    }
    return;
  }
}

void IpcServer::queue_error(
  uint64_t client_id,
  uint64_t request_id,
  Code code,
  std::string message
) {
  std::scoped_lock lock(this->mutex_->value);
  for (auto& [_, client] : this->clients_) {
    if (client.id != client_id) {
      continue;
    }
    auto line = ipc_detail::stringify_generic_json(
      error_response(IpcJson(request_id), code, message)
    );
    if (!line.empty()) {
      this->queue_line(client, std::move(line));
    }
    return;
  }
}

void IpcServer::dispatch_line(Client& client, std::string_view line) {
  IpcJson request;
  if (!ipc_detail::parse_generic_json(line, request) || !request.is_object()) {
    const IpcJson id(uint64_t { 0 });
    auto response = ipc_detail::stringify_generic_json(
      error_response(id, Code::InvalidArgument, "invalid JSON request")
    );
    if (!response.empty()) {
      this->queue_line(client, std::move(response));
    }
    return;
  }

  const uint64_t id = request_id_value(request);
  const auto* method = ipc_detail::object_member(request, "method");
  if (!method || !method->is_string()) {
    auto response = ipc_detail::stringify_generic_json(
      error_response(IpcJson(id), Code::InvalidArgument, "missing method")
    );
    if (!response.empty()) {
      this->queue_line(client, std::move(response));
    }
    return;
  }

  const IpcJson* params = ipc_detail::object_member(request, "params");
  static const IpcJson empty_params;

  auto method_name = method->get<std::string>();
  auto it = this->methods_.find(method_name);
  if (it == this->methods_.end()) {
    auto response = ipc_detail::stringify_generic_json(
      error_response(IpcJson(id), Code::NotFound, "unknown method: " + method_name)
    );
    if (!response.empty()) {
      this->queue_line(client, std::move(response));
    }
    return;
  }

  this->active_client_id_ = client.id;
  auto& entry = it->second;
  if (entry.sync) {
    auto result = entry.sync(params ? *params : empty_params);
    this->active_client_id_ = 0;
    if (result) {
      this->queue_response(client.id, id, *result);
    } else {
      this->queue_error(client.id, id, result.error().code, result.error().message);
    }
    return;
  }

  if (entry.async) {
    entry.async(
      params ? *params : empty_params,
      IpcReplyFn(this, client.id, id)
    );
    this->active_client_id_ = 0;
    return;
  }

  this->active_client_id_ = 0;
  auto response = ipc_detail::stringify_generic_json(
    error_response(IpcJson(id), Code::Internal, "method has no handler")
  );
  if (!response.empty()) {
    this->queue_line(client, std::move(response));
  }
}

void IpcServer::read_client(Client& client) {
  const int fd = client.fd.get();
  char buffer[8192];
  while (true) {
    const auto n = ::recv(fd, buffer, sizeof(buffer), 0);
    if (n > 0) {
      client.input.append(buffer, static_cast<std::size_t>(n));
      continue;
    }
    if (n == 0) {
      this->close_client(fd);
      return;
    }
    if (errno == EINTR) {
      continue;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK) {
      break;
    }
    this->close_client(fd);
    return;
  }

  while (true) {
    if (client.discarding) {
      const auto newline = client.input.find('\n');
      if (newline == std::string::npos) {
        if (client.input.size() > ipc_detail::max_line_size) {
          client.input.clear();
        }
        break;
      }
      client.input.erase(0, newline + 1);
      client.discarding = false;
      continue;
    }

    const auto newline = client.input.find('\n');
    if (newline == std::string::npos) {
      if (client.input.size() > ipc_detail::max_line_size) {
        auto response = ipc_detail::stringify_generic_json(
          error_response(IpcJson(uint64_t { 0 }), Code::ResourceExhausted, "request line too large")
        );
        if (!response.empty() && !this->queue_line(client, std::move(response))) {
          return;
        }
        client.input.clear();
        client.discarding = true;
      }
      break;
    }

    auto line = client.input.substr(0, newline);
    client.input.erase(0, newline + 1);
    if (line.size() > ipc_detail::max_line_size) {
      auto response = ipc_detail::stringify_generic_json(
        error_response(IpcJson(uint64_t { 0 }), Code::ResourceExhausted, "request line too large")
      );
      if (!response.empty() && !this->queue_line(client, std::move(response))) {
        return;
      }
      continue;
    }
    if (line.empty() || line == "\r") {
      continue;
    }
    if (line.back() == '\r') {
      line.pop_back();
    }
    this->dispatch_line(client, line);
    if (this->clients_.find(fd) == this->clients_.end()) {
      return;
    }
  }
}

void IpcServer::handle_listen_readable() {
  this->accept_clients();
}

void IpcServer::handle_client_readable(int fd) {
  std::scoped_lock lock(this->mutex_->value);
  auto it = this->clients_.find(fd);
  if (it == this->clients_.end()) {
    return;
  }
  this->read_client(it->second);
}

void IpcServer::handle_client_writable(int fd) {
  std::scoped_lock lock(this->mutex_->value);
  auto it = this->clients_.find(fd);
  if (it == this->clients_.end()) {
    return;
  }
  this->flush_client(it->second);
}

void IpcServer::handle_client_event(int fd, uint32_t events) {
  if (events & (POLLIN | POLLHUP | POLLERR)) {
    this->handle_client_readable(fd);
  }
  if (events & POLLOUT) {
    this->handle_client_writable(fd);
  }
}

void IpcServer::poll_once(int timeout_ms) {
  const int listen_fd = this->listen_fd_.get();
  std::vector<pollfd> fds;
  {
    std::scoped_lock lock(this->mutex_->value);
    if (listen_fd != -1) {
      fds.push_back({ listen_fd, POLLIN, 0 });
    }
    for (auto& [fd, client] : this->clients_) {
      short events = POLLIN;
      if (!client.output.empty()) {
        events |= POLLOUT;
      }
      fds.push_back({ fd, events, 0 });
    }
  }

  if (fds.empty()) {
    if (timeout_ms > 0) {
      ::poll(nullptr, 0, timeout_ms);
    }
    return;
  }

  if (::poll(fds.data(), fds.size(), timeout_ms) == -1) {
    return;
  }

  for (auto& entry : fds) {
    if (entry.revents == 0) {
      continue;
    }
    if (entry.fd == listen_fd) {
      this->handle_listen_readable();
      continue;
    }
    this->handle_client_event(entry.fd, entry.revents);
  }
}

void IpcServer::publish_event(std::string_view event_name, const IpcJson& data) {
  auto line = ipc_detail::stringify_generic_json(
    IpcJson {
      { "event", std::string(event_name) },
      { "data", data },
    }
  );
  if (line.empty()) {
    return;
  }

  std::scoped_lock lock(this->mutex_->value);
  std::vector<int> targets;
  for (auto& [fd, client] : this->clients_) {
    if (
      client.subscriptions.contains(event_name)
      || client.subscriptions.contains("*")
    ) {
      targets.push_back(fd);
    }
  }
  for (const int fd : targets) {
    auto it = this->clients_.find(fd);
    if (it != this->clients_.end()) {
      this->queue_line(it->second, line);
    }
  }
}

void IpcReplyFn::operator()(const IpcJson& result) const {
  if (this->server_) {
    this->server_->queue_response(this->client_id_, this->request_id_, result);
  }
}

void IpcReplyFn::error(std::string message) const {
  this->error(Code::Internal, std::move(message));
}

void IpcReplyFn::error(Code code, std::string message) const {
  if (this->server_) {
    this->server_->queue_error(
      this->client_id_,
      this->request_id_,
      code,
      std::move(message)
    );
  }
}

} // namespace hierro

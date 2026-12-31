#include "hierro/ipc/client.hpp"

#include "hierro/ipc/internal/json.hpp"
#include "hierro/ipc/internal/socket_util.hpp"
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

namespace hierro {

StatusOr<IpcClient> IpcClient::connect(std::string_view socket_path) {
  const auto parsed_address = ipc_detail::make_unix_address(socket_path);
  if (!parsed_address) {
    return std::unexpected(parsed_address.error());
  }
  sockaddr_un address = *parsed_address;

  UniqueFd fd(::socket(AF_UNIX, SOCK_STREAM, 0));
  if (!fd.valid()) {
    return IoError(
      std::string("failed to create IPC client socket: ") + std::strerror(errno)
    );
  }
  if (!ipc_detail::configure_socket(fd.get())) {
    return IoError(
      std::string("failed to configure IPC client socket: ") + std::strerror(errno)
    );
  }

  if (
    ::connect(fd.get(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) == -1
  ) {
    if (errno != EINPROGRESS) {
      return IoError(
        std::string("failed to connect IPC socket: ") + std::strerror(errno)
      );
    }

    pollfd pfd { fd.get(), POLLOUT, 0 };
    if (::poll(&pfd, 1, 5000) <= 0) {
      return IoError("timed out connecting to IPC socket");
    }
    int socket_error = 0;
    socklen_t length = sizeof(socket_error);
    if (::getsockopt(fd.get(), SOL_SOCKET, SO_ERROR, &socket_error, &length) == -1) {
      return IoError(
        std::string("failed to query IPC socket: ") + std::strerror(errno)
      );
    }
    if (socket_error != 0) {
      return IoError(
        std::string("failed to connect IPC socket: ")
        + std::strerror(socket_error)
      );
    }
  }

  IpcClient client;
  client.fd_ = std::move(fd);
  return client;
}

void IpcClient::close() {
  this->fd_.reset();
  this->buffer_.clear();
  this->pending_events_.clear();
}

void IpcClient::set_timeout(int timeout_ms) {
  this->timeout_ms_ = timeout_ms;
}

Status IpcClient::send_all(std::string_view data) {
  std::size_t sent = 0;
  while (sent < data.size()) {
    const auto n = ipc_detail::send_nosigpipe(
      this->fd_.get(),
      data.data() + sent,
      data.size() - sent
    );
    if (n > 0) {
      sent += static_cast<std::size_t>(n);
      continue;
    }
    if (n == -1 && errno == EINTR) {
      continue;
    }
    if (n == -1 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      pollfd pfd { this->fd_.get(), POLLOUT, 0 };
      if (::poll(&pfd, 1, this->timeout_ms_) <= 0) {
        return IoError("timed out writing IPC request");
      }
      continue;
    }
    return IoError(
      std::string("failed to write IPC request: ") + std::strerror(errno)
    );
  }
  return Ok();
}

StatusOr<std::string> IpcClient::read_line() {
  while (true) {
    if (const auto newline = this->buffer_.find('\n'); newline != std::string::npos) {
      auto line = this->buffer_.substr(0, newline);
      this->buffer_.erase(0, newline + 1);
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      return line;
    }

    if (this->buffer_.size() > ipc_detail::max_line_size) {
      return IoError("IPC response line too large");
    }

    pollfd pfd { this->fd_.get(), POLLIN, 0 };
    if (::poll(&pfd, 1, this->timeout_ms_) <= 0) {
      return IoError("timed out waiting for IPC response");
    }

    char chunk[8192];
    const auto n = ::recv(this->fd_.get(), chunk, sizeof(chunk), 0);
    if (n > 0) {
      this->buffer_.append(chunk, static_cast<std::size_t>(n));
      continue;
    }
    if (n == 0) {
      return IoError("IPC connection closed");
    }
    if (errno == EINTR) {
      continue;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK) {
      continue;
    }
    return IoError(
      std::string("failed to read IPC response: ") + std::strerror(errno)
    );
  }
}

StatusOr<IpcJson> IpcClient::call(std::string_view method, const IpcJson& params) {
  if (!this->connected()) {
    return NotInitialized("IPC client is not connected");
  }

  const uint64_t id = this->next_id_++;
  IpcJson request;
  request["id"] = id;
  request["method"] = std::string(method);
  request["params"] = params;

  auto line = ipc_detail::stringify_generic_json(request);
  if (line.empty()) {
    return Internal("failed to serialize IPC request");
  }
  line.push_back('\n');
  if (auto status = this->send_all(line); !status) {
    return std::unexpected(status.error());
  }

  while (true) {
    auto response_line = this->read_line();
    if (!response_line) {
      return std::unexpected(response_line.error());
    }

    IpcJson response;
    if (!ipc_detail::parse_generic_json(*response_line, response)) {
      return IoError("invalid JSON from IPC server");
    }

    if (ipc_detail::object_member(response, "event")) {
      this->pending_events_.push_back(std::move(response));
      continue;
    }

    const auto* response_id = ipc_detail::object_member(response, "id");
    if (!response_id) {
      return IoError("IPC response is missing id");
    }
    const auto value = ipc_detail::json_id(*response_id);
    if (!value || *value != id) {
      this->pending_events_.push_back(std::move(response));
      continue;
    }

    const auto* ok = ipc_detail::object_member(response, "ok");
    if (!ok || !ok->is_boolean()) {
      return IoError("IPC response is missing ok");
    }
    if (!ok->get<bool>()) {
      const auto* error = ipc_detail::object_member(response, "error");
      const auto message = error && error->is_string()
        ? error->get<std::string>()
        : std::string("IPC request failed");
      Code code = Code::Internal;
      if (const auto* encoded = ipc_detail::object_member(response, "code");
          encoded && encoded->is_string()) {
        const auto name = encoded->get<std::string>();
        if (name == "InvalidArgument") {
          code = Code::InvalidArgument;
        } else if (name == "NotFound") {
          code = Code::NotFound;
        } else if (name == "FailedPrecondition") {
          code = Code::FailedPrecondition;
        } else if (name == "IoError") {
          code = Code::IoError;
        } else if (name == "Unsupported") {
          code = Code::Unsupported;
        } else if (name == "ResourceExhausted") {
          code = Code::ResourceExhausted;
        } else if (name == "DeviceError") {
          code = Code::DeviceError;
        } else if (name == "NotInitialized") {
          code = Code::NotInitialized;
        } else if (name == "DeadlineExceeded") {
          code = Code::DeadlineExceeded;
        }
      }
      return std::unexpected(Error { code, message });
    }

    if (const auto* result = ipc_detail::object_member(response, "result")) {
      return *result;
    }
    return IpcJson {};
  }
}

StatusOr<IpcJson> IpcClient::read_event() {
  if (!this->pending_events_.empty()) {
    auto event = std::move(this->pending_events_.front());
    this->pending_events_.pop_front();
    return event;
  }
  if (!this->connected()) {
    return NotInitialized("IPC client is not connected");
  }

  auto line = this->read_line();
  if (!line) {
    return std::unexpected(line.error());
  }

  IpcJson event;
  if (!ipc_detail::parse_generic_json(*line, event)) {
    return IoError("invalid JSON from IPC server");
  }
  if (!ipc_detail::object_member(event, "event")) {
    return IoError("IPC message is not an event");
  }
  return event;
}

} // namespace hierro

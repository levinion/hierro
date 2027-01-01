#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/core/base/unique_fd.hpp"
#include "hierro/ipc/server.hpp"
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>

namespace hierro {

// Blocking line-delimited JSON-RPC client for IpcServer.
class IpcClient {
public:
  IpcClient() = default;
  ~IpcClient() = default;

  IpcClient(IpcClient&& other) noexcept = default;
  IpcClient& operator=(IpcClient&& other) noexcept = default;
  IpcClient(const IpcClient&) = delete;
  IpcClient& operator=(const IpcClient&) = delete;

  static StatusOr<IpcClient> connect(std::string_view socket_path);

  bool connected() const {
    return this->fd_.valid();
  }

  int fd() const {
    return this->fd_.get();
  }

  void close();
  void set_timeout(int timeout_ms);

  StatusOr<IpcJson> call(std::string_view method, const IpcJson& params = {});
  StatusOr<IpcJson> read_event();

private:
  StatusOr<std::string> read_line();
  Status send_all(std::string_view data);

  UniqueFd fd_;
  int timeout_ms_ = 5000;
  uint64_t next_id_ = 1;
  std::string buffer_;
  std::deque<IpcJson> pending_events_;
};

} // namespace hierro

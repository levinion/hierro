#pragma once

#include "hierro/core/base/status.hpp"

#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <string_view>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

namespace hierro::ipc_detail {

// Builds a sockaddr_un from a caller-supplied path, rejecting empty and
// over-long paths in one place for both server and client.
inline StatusOr<sockaddr_un> make_unix_address(std::string_view path) {
  if (path.empty()) {
    return InvalidArgument("IPC socket path is empty");
  }
  sockaddr_un address {};
  address.sun_family = AF_UNIX;
  if (path.size() >= sizeof(address.sun_path)) {
    return InvalidArgument("IPC socket path is too long");
  }
  std::memcpy(address.sun_path, path.data(), path.size());
  address.sun_path[path.size()] = '\0';
  return address;
}

// POSIX fcntl works on Linux and macOS, unlike accept4/SOCK_NONBLOCK/
// SOCK_CLOEXEC flags. macOS also needs SO_NOSIGPIPE so writes to a closed peer
// report EPIPE instead of raising SIGPIPE.
inline bool configure_socket(int fd) {
  const int status = ::fcntl(fd, F_GETFL, 0);
  if (status == -1 || ::fcntl(fd, F_SETFL, status | O_NONBLOCK) == -1) {
    return false;
  }
  const int flags = ::fcntl(fd, F_GETFD, 0);
  if (flags == -1 || ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == -1) {
    return false;
  }
#if defined(SO_NOSIGPIPE)
  const int enabled = 1;
  if (
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) == -1
  ) {
    return false;
  }
#endif
  return true;
}

// Uses MSG_NOSIGNAL where available; SO_NOSIGPIPE set in configure_socket
// covers platforms (such as macOS builds without MSG_NOSIGNAL) that lack it.
inline ssize_t send_nosigpipe(int fd, const void* data, std::size_t size) {
#if defined(MSG_NOSIGNAL)
  constexpr int flags = MSG_NOSIGNAL;
#else
  constexpr int flags = 0;
#endif
  return ::send(fd, data, size, flags);
}

} // namespace hierro::ipc_detail

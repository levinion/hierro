#pragma once

#include <fcntl.h>

namespace hierro::ipc_detail {

// POSIX fcntl works on Linux and macOS, unlike accept4/SOCK_NONBLOCK/
// SOCK_CLOEXEC flags which are not portable across both.
inline bool set_nonblocking_cloexec(int fd) {
  const int status = ::fcntl(fd, F_GETFL, 0);
  if (status == -1 || ::fcntl(fd, F_SETFL, status | O_NONBLOCK) == -1) {
    return false;
  }
  const int flags = ::fcntl(fd, F_GETFD, 0);
  if (flags == -1 || ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == -1) {
    return false;
  }
  return true;
}

} // namespace hierro::ipc_detail

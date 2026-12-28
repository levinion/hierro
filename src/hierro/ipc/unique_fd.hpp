#pragma once

#include <unistd.h>
#include <utility>

namespace hierro::ipc_detail {

// Minimal move-only owner for a Unix file descriptor. Closing in the
// destructor keeps early returns and map erasure leak-free.
class UniqueFd {
public:
  UniqueFd() = default;

  explicit UniqueFd(int fd) : fd_(fd) {}

  ~UniqueFd() {
    this->reset();
  }

  UniqueFd(const UniqueFd&) = delete;
  UniqueFd& operator=(const UniqueFd&) = delete;

  UniqueFd(UniqueFd&& other) noexcept : fd_(other.release()) {}

  UniqueFd& operator=(UniqueFd&& other) noexcept {
    if (this != &other) {
      this->reset(other.release());
    }
    return *this;
  }

  int get() const {
    return this->fd_;
  }

  bool valid() const {
    return this->fd_ != -1;
  }

  explicit operator bool() const {
    return this->valid();
  }

  void reset(int fd = -1) {
    if (this->fd_ != -1) {
      ::close(this->fd_);
    }
    this->fd_ = fd;
  }

  int release() {
    const int fd = this->fd_;
    this->fd_ = -1;
    return fd;
  }

private:
  int fd_ = -1;
};

} // namespace hierro::ipc_detail

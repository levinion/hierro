#pragma once

#include <span>
#include <utility>
#include <vector>

namespace hierro {

// Double-buffered per-frame events. send() writes the current frame; the
// Stage::First update promotes them to previous so later stages can observe
// both the previous and current frames.
template<typename T>
class Events {
public:
  void send(T event) {
    this->current_.push_back(std::move(event));
  }

  void update() {
    this->previous_ = std::move(this->current_);
    this->current_.clear();
  }

  std::span<const T> previous() const {
    return std::span<const T>(this->previous_.data(), this->previous_.size());
  }

  std::span<const T> current() const {
    return std::span<const T>(this->current_.data(), this->current_.size());
  }

  bool empty() const {
    return this->previous_.empty() && this->current_.empty();
  }

  template<typename F>
  void for_each(F&& fn) const {
    for (const auto& event : this->previous_) {
      fn(event);
    }
    for (const auto& event : this->current_) {
      fn(event);
    }
  }

  void clear() {
    this->previous_.clear();
    this->current_.clear();
  }

private:
  std::vector<T> previous_;
  std::vector<T> current_;
};

struct AppExit {
  int code = 0;
};

} // namespace hierro

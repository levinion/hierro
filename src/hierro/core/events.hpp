#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <utility>
#include <vector>

namespace hierro {

template<typename T>
struct StoredEvent {
  uint64_t seq = 0;
  T value;
};

template<typename T>
struct EventCursor {
  uint64_t next_seq = 0;
};

// Read-only view over the values in a double-buffered event list. It keeps the
// range-based API of the old std::span-returning implementation without
// exposing the internal sequence numbers.
template<typename T>
class EventView {
public:
  class const_iterator {
  public:
    using iterator_category = std::forward_iterator_tag;
    using value_type = T;
    using difference_type = std::ptrdiff_t;
    using pointer = const T*;
    using reference = const T&;

    const_iterator() = default;

    explicit const_iterator(const StoredEvent<T>* value) : value_(value) {}

    reference operator*() const {
      return this->value_->value;
    }

    pointer operator->() const {
      return &this->value_->value;
    }

    const_iterator& operator++() {
      ++this->value_;
      return *this;
    }

    const_iterator operator++(int) {
      auto copy = *this;
      ++*this;
      return copy;
    }

    friend bool operator==(const const_iterator& a, const const_iterator& b) {
      return a.value_ == b.value_;
    }

  private:
    const StoredEvent<T>* value_ = nullptr;
  };

  EventView() = default;

  EventView(const StoredEvent<T>* data, size_t size) : data_(data), size_(size) {}

  const_iterator begin() const {
    return const_iterator(this->data_);
  }

  const_iterator end() const {
    return const_iterator(this->size_ == 0 ? nullptr : this->data_ + this->size_);
  }

  size_t size() const {
    return this->size_;
  }

  bool empty() const {
    return this->size_ == 0;
  }

  const T& operator[](size_t index) const {
    return this->data_[index].value;
  }

  const T& front() const {
    return this->data_->value;
  }

  const T& back() const {
    return this->data_[this->size_ - 1].value;
  }

private:
  const StoredEvent<T>* data_ = nullptr;
  size_t size_ = 0;
};

// Double-buffered per-frame events. send() writes the current frame; the
// Stage::First update promotes them to previous so later stages can observe
// both the previous and current frames. Sequence numbers are monotonic and are
// never reused, even after clear().
template<typename T>
class Events {
public:
  void send(T event) {
    this->current_.push_back(StoredEvent<T> { this->next_seq_++, std::move(event) });
  }

  void update() {
    this->previous_ = std::move(this->current_);
    this->current_.clear();
  }

  EventView<T> previous() const {
    return EventView<T>(this->previous_.data(), this->previous_.size());
  }

  EventView<T> current() const {
    return EventView<T>(this->current_.data(), this->current_.size());
  }

  bool empty() const {
    return this->previous_.empty() && this->current_.empty();
  }

  template<typename F>
  void for_each(F&& fn) const {
    for (const auto& event : this->previous_) {
      fn(event.value);
    }
    for (const auto& event : this->current_) {
      fn(event.value);
    }
  }

  template<typename F>
  void read(EventCursor<T>& cursor, F&& fn) const {
    const uint64_t oldest = this->oldest_sequence();
    if (cursor.next_seq < oldest) {
      cursor.next_seq = oldest;
    }
    for (const auto& event : this->previous_) {
      if (event.seq >= cursor.next_seq) {
        fn(std::as_const(event.value));
      }
    }
    for (const auto& event : this->current_) {
      if (event.seq >= cursor.next_seq) {
        fn(std::as_const(event.value));
      }
    }
    if (cursor.next_seq < this->next_seq_) {
      cursor.next_seq = this->next_seq_;
    }
  }

  std::vector<const T*> read_all(EventCursor<T>& cursor) const {
    std::vector<const T*> result;
    result.reserve(this->unread_count(cursor));
    this->read(cursor, [&result](const T& event) { result.push_back(&event); });
    return result;
  }

  size_t unread_count(const EventCursor<T>& cursor) const {
    const uint64_t oldest = this->oldest_sequence();
    const uint64_t begin = std::max(cursor.next_seq, oldest);
    size_t count = 0;
    for (const auto& event : this->previous_) {
      if (event.seq >= begin) {
        ++count;
      }
    }
    for (const auto& event : this->current_) {
      if (event.seq >= begin) {
        ++count;
      }
    }
    return count;
  }

  void clear() {
    this->previous_.clear();
    this->current_.clear();
  }

  uint64_t next_sequence() const {
    return this->next_seq_;
  }

private:
  uint64_t oldest_sequence() const {
    if (!this->previous_.empty()) {
      return this->previous_.front().seq;
    }
    if (!this->current_.empty()) {
      return this->current_.front().seq;
    }
    return this->next_seq_;
  }

  std::vector<StoredEvent<T>> previous_;
  std::vector<StoredEvent<T>> current_;
  uint64_t next_seq_ = 0;
};

struct AppExit {
  int code = 0;
};

} // namespace hierro

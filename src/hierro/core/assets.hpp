#pragma once

#include "hierro/core/handle.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace hierro {

// Generational asset pool. Handles remain stable across slot reuse and stale
// handles resolve to nullptr.
template<typename T>
class Assets {
public:
  Handle<T> add(T value) {
    uint32_t index = 0;
    if (!this->free_list_.empty()) {
      index = this->free_list_.back();
      this->free_list_.pop_back();
    } else {
      index = static_cast<uint32_t>(this->slots_.size());
      this->slots_.emplace_back();
    }
    auto& slot = this->slots_[index];
    slot.value.emplace(std::move(value));
    ++this->size_;
    return Handle<T> { index, slot.generation };
  }

  T* get(Handle<T> handle) {
    auto* slot = this->slot(handle);
    return slot && slot->value ? &*slot->value : nullptr;
  }

  const T* get(Handle<T> handle) const {
    auto* slot = this->slot(handle);
    return slot && slot->value ? &*slot->value : nullptr;
  }

  bool remove(Handle<T> handle) {
    auto* slot = this->slot(handle);
    if (!slot || !slot->value) {
      return false;
    }
    slot->value.reset();
    ++slot->generation;
    if (slot->generation == 0) {
      slot->generation = 1;
    }
    this->free_list_.push_back(handle.index);
    --this->size_;
    return true;
  }

  size_t size() const {
    return this->size_;
  }

private:
  struct Slot {
    uint32_t generation = 1;
    std::optional<T> value;
  };

  Slot* slot(Handle<T> handle) {
    if (!handle.valid() || handle.index >= this->slots_.size()) {
      return nullptr;
    }
    auto& slot = this->slots_[handle.index];
    return slot.generation == handle.generation ? &slot : nullptr;
  }

  const Slot* slot(Handle<T> handle) const {
    if (!handle.valid() || handle.index >= this->slots_.size()) {
      return nullptr;
    }
    const auto& slot = this->slots_[handle.index];
    return slot.generation == handle.generation ? &slot : nullptr;
  }

  std::vector<Slot> slots_;
  std::vector<uint32_t> free_list_;
  size_t size_ = 0;
};

} // namespace hierro

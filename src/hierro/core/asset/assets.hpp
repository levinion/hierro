#pragma once

#include "hierro/core/asset/handle.hpp"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace hierro {

enum class AssetEventKind : uint8_t { Added = 0, Modified = 1, Removed = 2, Failed = 3 };

template<typename T>
struct AssetEvent {
  Handle<T> handle;
  AssetEventKind kind = AssetEventKind::Added;
  std::string error;
};

// Generational asset pool. Handles remain stable across slot reuse and stale
// handles resolve to nullptr. reserve() creates an empty live slot for async
// producers; set() fills it in place without changing generations.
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

  Handle<T> reserve() {
    uint32_t index = 0;
    if (!this->free_list_.empty()) {
      index = this->free_list_.back();
      this->free_list_.pop_back();
    } else {
      index = static_cast<uint32_t>(this->slots_.size());
      this->slots_.emplace_back();
    }
    return Handle<T> { index, this->slots_[index].generation };
  }

  bool set(Handle<T> handle, T value) {
    auto* slot = this->slot(handle);
    if (!slot) {
      return false;
    }
    const bool had_value = slot->value.has_value();
    slot->value.emplace(std::move(value));
    if (!had_value) {
      ++this->size_;
    }
    return true;
  }

  bool contains(Handle<T> handle) const {
    const auto* slot = this->slot(handle);
    return slot && slot->value.has_value();
  }

  bool is_reserved(Handle<T> handle) const {
    const auto* slot = this->slot(handle);
    return slot && !slot->value.has_value();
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

  template<typename Fn>
  void each(Fn&& fn) {
    for (uint32_t index = 0; index < this->slots_.size(); ++index) {
      auto& slot = this->slots_[index];
      if (slot.value) {
        std::invoke(fn, Handle<T> { index, slot.generation }, *slot.value);
      }
    }
  }

  template<typename Fn>
  void each(Fn&& fn) const {
    for (uint32_t index = 0; index < this->slots_.size(); ++index) {
      const auto& slot = this->slots_[index];
      if (slot.value) {
        std::invoke(fn, Handle<T> { index, slot.generation }, *slot.value);
      }
    }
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

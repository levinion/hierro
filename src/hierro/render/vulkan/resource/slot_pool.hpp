#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace hierro {

template<typename HandleT, typename ValueT>
class SlotPool {
public:
  HandleT emplace(ValueT&& value) {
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
    ++this->count_;
    return HandleT { index, slot.generation };
  }

  ValueT* get(HandleT handle) {
    auto* slot = this->slot(handle);
    return slot && slot->value ? &*slot->value : nullptr;
  }

  const ValueT* get(HandleT handle) const {
    auto* slot = this->slot(handle);
    return slot && slot->value ? &*slot->value : nullptr;
  }

  std::optional<ValueT> remove(HandleT handle) {
    auto* slot = this->slot(handle);
    if (!slot || !slot->value) {
      return std::nullopt;
    }
    std::optional<ValueT> removed = std::move(slot->value);
    slot->value.reset();
    ++slot->generation;
    if (slot->generation == 0) {
      slot->generation = 1;
    }
    this->free_list_.push_back(handle.index);
    --this->count_;
    return removed;
  }

  size_t size() const {
    return this->count_;
  }

  void clear() {
    this->slots_.clear();
    this->free_list_.clear();
    this->count_ = 0;
  }

private:
  struct Slot {
    uint32_t generation = 1;
    std::optional<ValueT> value;
  };

  Slot* slot(HandleT handle) {
    if (!handle.valid() || handle.index >= this->slots_.size()) {
      return nullptr;
    }
    auto& slot = this->slots_[handle.index];
    return slot.generation == handle.generation ? &slot : nullptr;
  }

  const Slot* slot(HandleT handle) const {
    if (!handle.valid() || handle.index >= this->slots_.size()) {
      return nullptr;
    }
    const auto& slot = this->slots_[handle.index];
    return slot.generation == handle.generation ? &slot : nullptr;
  }

  std::vector<Slot> slots_;
  std::vector<uint32_t> free_list_;
  size_t count_ = 0;
};

} // namespace hierro

#pragma once

#include <entt/entt.hpp>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hierro {

// Lightweight cursor for non-destructive change observation. A cursor stores
// the last tick it consumed; multiple cursors can independently observe the
// same tracker.
struct ChangeCursor {
  uint64_t last_tick = 0;

  void advance(uint64_t tick) {
    if (tick > this->last_tick) {
      this->last_tick = tick;
    }
  }
};

// Signal-driven component change tracking. World disconnects all trackers
// before registry storage is destroyed.
class ChangeTrackerBase {
public:
  virtual ~ChangeTrackerBase() = default;
  virtual void disconnect() = 0;
  virtual void prune_removed(uint64_t min_tick) = 0;

  std::function<void(ChangeTrackerBase*)> on_dispose;
};

template<typename T>
class ChangeTracker final: public ChangeTrackerBase {
public:
  explicit ChangeTracker(entt::registry& registry, uint64_t* change_tick) :
    change_tick_(change_tick),
    on_construct_(registry.on_construct<T>().template connect<&ChangeTracker::on_construct>(*this)),
    on_update_(registry.on_update<T>().template connect<&ChangeTracker::on_update>(*this)),
    on_destroy_(registry.on_destroy<T>().template connect<&ChangeTracker::on_destroy>(*this)) {}

  ~ChangeTracker() override {
    this->disconnect();
    if (this->on_dispose) {
      this->on_dispose(this);
    }
  }

  ChangeTracker(const ChangeTracker&) = delete;
  ChangeTracker& operator=(const ChangeTracker&) = delete;
  ChangeTracker(ChangeTracker&&) = delete;
  ChangeTracker& operator=(ChangeTracker&&) = delete;

  bool is_added(entt::entity entity, const ChangeCursor& cursor) const {
    const auto found = this->ticks_.find(entity);
    return found != this->ticks_.end() && found->second.added > cursor.last_tick;
  }

  bool is_changed(entt::entity entity, const ChangeCursor& cursor) const {
    const auto found = this->ticks_.find(entity);
    return found != this->ticks_.end() && found->second.changed > cursor.last_tick;
  }

  bool any_since(const ChangeCursor& cursor) const {
    for (const auto& [entity, ticks] : this->ticks_) {
      if (ticks.changed > cursor.last_tick) {
        return true;
      }
    }
    return this->any_removed_since(cursor);
  }

  bool any_removed_since(const ChangeCursor& cursor) const {
    for (const auto& entry : this->removed_) {
      if (entry.tick > cursor.last_tick) {
        return true;
      }
    }
    return false;
  }

  template<typename Fn>
  void for_each_added(const ChangeCursor& cursor, Fn&& fn) const {
    for (const auto& [entity, ticks] : this->ticks_) {
      if (ticks.added > cursor.last_tick) {
        std::invoke(fn, entity);
      }
    }
  }

  template<typename Fn>
  void for_each_changed(const ChangeCursor& cursor, Fn&& fn) const {
    for (const auto& [entity, ticks] : this->ticks_) {
      if (ticks.changed > cursor.last_tick) {
        std::invoke(fn, entity);
      }
    }
  }

  template<typename Fn>
  void for_each_removed(const ChangeCursor& cursor, Fn&& fn) const {
    for (const auto& entry : this->removed_) {
      if (entry.tick > cursor.last_tick) {
        std::invoke(fn, entry.entity);
      }
    }
  }

  void advance(ChangeCursor& cursor) const {
    cursor.advance(this->current_tick());
  }

  void prune_removed(uint64_t min_tick) override {
    std::erase_if(this->removed_, [min_tick](const RemovedEntry& entry) {
      return entry.tick < min_tick;
    });
  }

  void disconnect() override {
    if (!this->connected_) {
      return;
    }
    this->on_construct_.release();
    this->on_update_.release();
    this->on_destroy_.release();
    this->connected_ = false;
  }

private:
  struct ChangeTicks {
    uint64_t added = 0;
    uint64_t changed = 0;
  };

  struct RemovedEntry {
    uint64_t tick = 0;
    entt::entity entity = entt::null;
  };

  uint64_t current_tick() const {
    return *this->change_tick_;
  }

  void on_construct(entt::registry&, entt::entity entity) {
    const uint64_t tick = this->current_tick();
    this->ticks_[entity] = { tick, tick };
  }

  void on_update(entt::registry&, entt::entity entity) {
    const uint64_t tick = this->current_tick();
    this->ticks_[entity].changed = tick;
  }

  void on_destroy(entt::registry&, entt::entity entity) {
    this->ticks_.erase(entity);
    this->removed_.push_back({ this->current_tick(), entity });
  }

  uint64_t* change_tick_ = nullptr;
  bool connected_ = true;
  entt::connection on_construct_;
  entt::connection on_update_;
  entt::connection on_destroy_;
  std::unordered_map<entt::entity, ChangeTicks> ticks_;
  std::vector<RemovedEntry> removed_;
};

} // namespace hierro

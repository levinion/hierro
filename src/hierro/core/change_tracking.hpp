#pragma once

#include <entt/entt.hpp>
#include <functional>
#include <unordered_set>

namespace hierro {

// Signal-driven component change tracking. World disconnects all trackers
// before registry storage is destroyed.
class ChangeTrackerBase {
public:
  virtual ~ChangeTrackerBase() = default;
  virtual void disconnect() = 0;

  std::function<void(ChangeTrackerBase*)> on_dispose;
};

template<typename T>
class ChangeTracker final: public ChangeTrackerBase {
public:
  explicit ChangeTracker(entt::registry& registry) :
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

  const std::unordered_set<entt::entity>& added() const {
    return this->added_;
  }

  const std::unordered_set<entt::entity>& changed() const {
    return this->changed_;
  }

  const std::unordered_set<entt::entity>& removed() const {
    return this->removed_;
  }

  bool any() const {
    return !this->added_.empty() || !this->changed_.empty() || !this->removed_.empty();
  }

  bool is_changed(entt::entity entity) const {
    return this->added_.contains(entity) || this->changed_.contains(entity);
  }

  void clear() {
    this->added_.clear();
    this->changed_.clear();
    this->removed_.clear();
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
  void on_construct(entt::registry&, entt::entity entity) {
    this->removed_.erase(entity);
    this->added_.insert(entity);
    this->changed_.insert(entity);
  }

  void on_update(entt::registry&, entt::entity entity) {
    this->changed_.insert(entity);
  }

  void on_destroy(entt::registry&, entt::entity entity) {
    this->added_.erase(entity);
    this->changed_.erase(entity);
    this->removed_.insert(entity);
  }

  bool connected_ = true;
  entt::connection on_construct_;
  entt::connection on_update_;
  entt::connection on_destroy_;
  std::unordered_set<entt::entity> added_;
  std::unordered_set<entt::entity> changed_;
  std::unordered_set<entt::entity> removed_;
};

} // namespace hierro

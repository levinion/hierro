#pragma once

#include "hierro/core/commands.hpp"
#include "hierro/core/events.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/world.hpp"
#include <entt/entt.hpp>
#include <functional>
#include <memory>
#include <variant>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>

namespace hierro {

struct AccessSet {
  std::unordered_set<entt::id_type> reads;
  std::unordered_set<entt::id_type> writes;
  bool exclusive = false;
  bool uses_commands = false;

  bool conflicts_with(const AccessSet& other) const {
    if (this->exclusive || other.exclusive) {
      return true;
    }
    for (const auto id : this->writes) {
      if (other.reads.contains(id) || other.writes.contains(id)) {
        return true;
      }
    }
    for (const auto id : other.writes) {
      if (this->reads.contains(id)) {
        return true;
      }
    }
    return false;
  }

  void merge(const AccessSet& other) {
    this->reads.insert(other.reads.begin(), other.reads.end());
    this->writes.insert(other.writes.begin(), other.writes.end());
    this->exclusive = this->exclusive || other.exclusive;
    this->uses_commands = this->uses_commands || other.uses_commands;
  }
};

template<typename T>
class Res {
public:
  explicit Res(World& world) : value_(world.try_resource<T>()) {}

  bool available() const {
    return this->value_ != nullptr;
  }

  const T* get() const {
    return this->value_;
  }

  const T* operator->() const {
    return this->value_;
  }

  const T& operator*() const {
    return *this->value_;
  }

  explicit operator bool() const {
    return this->value_ != nullptr;
  }

private:
  const T* value_ = nullptr;
};

template<typename T>
class ResMut {
public:
  explicit ResMut(World& world) : value_(world.try_resource<T>()) {}

  bool available() const {
    return this->value_ != nullptr;
  }

  T* get() const {
    return this->value_;
  }

  T* operator->() const {
    return this->value_;
  }

  T& operator*() const {
    return *this->value_;
  }

  explicit operator bool() const {
    return this->value_ != nullptr;
  }

private:
  T* value_ = nullptr;
};

template<typename T>
class TryRes {
public:
  explicit TryRes(World& world) : value_(world.try_resource<T>()) {}

  bool available() const {
    return this->value_ != nullptr;
  }

  const T* get() const {
    return this->value_;
  }

  const T* operator->() const {
    return this->value_;
  }

  const T& operator*() const {
    return *this->value_;
  }

  explicit operator bool() const {
    return this->value_ != nullptr;
  }

  bool has_value() const {
    return this->value_ != nullptr;
  }

private:
  const T* value_ = nullptr;
};

template<typename T>
class TryResMut {
public:
  explicit TryResMut(World& world) : value_(world.try_resource<T>()) {}

  bool available() const {
    return this->value_ != nullptr;
  }

  T* get() const {
    return this->value_;
  }

  T* operator->() const {
    return this->value_;
  }

  T& operator*() const {
    return *this->value_;
  }

  explicit operator bool() const {
    return this->value_ != nullptr;
  }

  bool has_value() const {
    return this->value_ != nullptr;
  }

private:
  T* value_ = nullptr;
};

template<typename T>
class EventWriter {
public:
  explicit EventWriter(World& world) : events_(world.try_resource<Events<T>>()) {}

  bool available() const {
    return this->events_ != nullptr;
  }

  void send(T event) const {
    if (this->events_) {
      this->events_->send(std::move(event));
    }
  }

private:
  Events<T>* events_ = nullptr;
};

template<typename T>
class EventReader {
public:
  explicit EventReader(World& world, std::shared_ptr<EventCursor<T>> cursor) :
    events_(world.try_resource<Events<T>>()),
    cursor_(std::move(cursor)) {}

  explicit EventReader(World& world) : EventReader(world, std::make_shared<EventCursor<T>>()) {}

  bool available() const {
    return this->events_ != nullptr;
  }

  template<typename Fn>
  void for_each(Fn&& fn) const {
    if (this->events_ && this->cursor_) {
      this->events_->read(*this->cursor_, std::forward<Fn>(fn));
    }
  }

  std::vector<const T*> read() const {
    if (!this->events_ || !this->cursor_) {
      return {};
    }
    return this->events_->read_all(*this->cursor_);
  }

  bool is_empty() const {
    return this->len() == 0;
  }

  size_t len() const {
    return this->events_ && this->cursor_ ? this->events_->unread_count(*this->cursor_) : 0;
  }

private:
  const Events<T>* events_ = nullptr;
  std::shared_ptr<EventCursor<T>> cursor_;
};

template<typename P>
struct EventReaderParam: std::false_type {};

template<typename T>
struct EventReaderParam<EventReader<T>>: std::true_type {};

template<typename P>
struct ParamState {
  using Type = std::monostate;

  static Type make() {
    return {};
  }
};

template<typename T>
struct ParamState<EventReader<T>> {
  using Type = std::shared_ptr<EventCursor<T>>;

  static Type make() {
    return std::make_shared<EventCursor<T>>();
  }
};

template<typename P>
using ParamStateType = typename ParamState<std::remove_cvref_t<P>>::Type;

// Query tags. They are intentionally not components themselves.
template<typename T>
struct Read {};

template<typename T>
struct Write {};

template<typename Access>
struct QueryAccess;

template<typename T>
struct QueryAccess<Read<T>> {
  using Component = T;
  static constexpr bool read_only = true;
};

template<typename T>
struct QueryAccess<Write<T>> {
  using Component = T;
  static constexpr bool read_only = false;
};

template<typename... Access>
class Query {
public:
  explicit Query(World& world) : world_(&world) {}

  bool available() const {
    return true;
  }

  template<typename Fn>
  void each(Fn&& fn) {
    auto view =
      this->world_->registry().template view<typename QueryAccess<Access>::Component...>();
    view.each([&](auto entity, auto&... components) {
      if constexpr (
        std::is_invocable_v<Fn&, entt::entity, decltype(query_component<Access>(components))...>
      ) {
        std::invoke(fn, entity, query_component<Access>(components)...);
      } else {
        std::invoke(fn, query_component<Access>(components)...);
      }
    });
  }

  bool empty() const {
    return this->world_->registry()
      .template view<typename QueryAccess<Access>::Component...>()
      .empty();
  }

  template<typename C>
  void mark_changed(entt::entity entity) {
    this->world_->template mark_changed<C>(entity);
  }

private:
  template<typename A, typename T>
  static decltype(auto) query_component(T& component) {
    if constexpr (QueryAccess<A>::read_only) {
      return std::as_const(component);
    } else {
      return (component);
    }
  }

  World* world_ = nullptr;
};

template<typename P>
struct ParamTraits {
  using Type = std::remove_cvref_t<P>;

  static AccessSet access() {
    return {};
  }

  static bool available(const Type&) {
    return true;
  }
};

template<typename T>
struct ParamTraits<Read<T>> {
  static AccessSet access() {
    AccessSet result;
    result.reads.insert(entt::type_hash<T>::value());
    return result;
  }
};

template<typename T>
struct ParamTraits<Write<T>> {
  static AccessSet access() {
    AccessSet result;
    result.writes.insert(entt::type_hash<T>::value());
    return result;
  }
};

template<typename T>
struct ParamTraits<Res<T>> {
  static AccessSet access() {
    AccessSet result;
    result.reads.insert(entt::type_hash<T>::value());
    return result;
  }

  static bool available(const Res<T>& param) {
    return param.available();
  }
};

template<typename T>
struct ParamTraits<ResMut<T>> {
  static AccessSet access() {
    AccessSet result;
    result.writes.insert(entt::type_hash<T>::value());
    return result;
  }

  static bool available(const ResMut<T>& param) {
    return param.available();
  }
};

template<typename T>
struct ParamTraits<TryRes<T>> {
  static AccessSet access() {
    AccessSet result;
    result.reads.insert(entt::type_hash<T>::value());
    return result;
  }

  static bool available(const TryRes<T>&) {
    return true;
  }
};

template<typename T>
struct ParamTraits<TryResMut<T>> {
  static AccessSet access() {
    AccessSet result;
    result.writes.insert(entt::type_hash<T>::value());
    return result;
  }

  static bool available(const TryResMut<T>&) {
    return true;
  }
};

template<typename... Access>
struct ParamTraits<Query<Access...>> {
  static AccessSet access() {
    AccessSet result;
    (result.merge(ParamTraits<Access>::access()), ...);
    return result;
  }

  static bool available(const Query<Access...>&) {
    return true;
  }
};

template<typename T>
struct ParamTraits<EventWriter<T>> {
  static AccessSet access() {
    AccessSet result;
    result.writes.insert(entt::type_hash<Events<T>>::value());
    return result;
  }

  static bool available(const EventWriter<T>& param) {
    return param.available();
  }
};

template<typename T>
struct ParamTraits<EventReader<T>> {
  static AccessSet access() {
    AccessSet result;
    result.reads.insert(entt::type_hash<Events<T>>::value());
    return result;
  }

  static bool available(const EventReader<T>& param) {
    return param.available();
  }
};

template<>
struct ParamTraits<Commands> {
  static AccessSet access() {
    AccessSet result;
    result.uses_commands = true;
    return result;
  }

  static bool available(const Commands&) {
    return true;
  }
};

template<>
struct ParamTraits<Commands&>: ParamTraits<Commands> {};

template<typename P>
using ParamType = std::remove_cvref_t<P>;

template<typename P>
ParamType<P> make_param(World& world) {
  if constexpr (std::is_same_v<ParamType<P>, Commands>) {
    return Commands(&world);
  } else {
    return ParamType<P>(world);
  }
}

template<typename P, typename State>
ParamType<P> make_param_with_state(World& world, State& state) {
  if constexpr (EventReaderParam<ParamType<P>>::value) {
    return ParamType<P>(world, state);
  } else {
    return make_param<P>(world);
  }
}

template<typename P>
AccessSet param_access() {
  return ParamTraits<P>::access();
}

} // namespace hierro

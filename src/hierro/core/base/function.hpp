#pragma once

#include <memory>
#include <type_traits>
#include <utility>

namespace hierro {

// Minimal move-only callable used by the scheduler, commands and TaskPool.
// It deliberately avoids type-erased copyable callables and a newer standard
// equivalent that libc++ on older toolchains does not provide.
template<typename Signature>
class MoveOnlyFunction;

template<typename R, typename... Args>
class MoveOnlyFunction<R(Args...)> {
public:
  MoveOnlyFunction() = default;

  MoveOnlyFunction(std::nullptr_t) {}

  template<typename F>
    requires(!std::is_same_v<std::decay_t<F>, MoveOnlyFunction>)
  MoveOnlyFunction(F&& fn) : impl_(std::make_unique<Impl<std::decay_t<F>>>(std::forward<F>(fn))) {}

  MoveOnlyFunction(MoveOnlyFunction&&) noexcept = default;
  MoveOnlyFunction& operator=(MoveOnlyFunction&&) noexcept = default;
  MoveOnlyFunction(const MoveOnlyFunction&) = delete;
  MoveOnlyFunction& operator=(const MoveOnlyFunction&) = delete;

  explicit operator bool() const {
    return this->impl_ != nullptr;
  }

  R operator()(Args... args) const {
    return this->impl_->call(std::forward<Args>(args)...);
  }

private:
  struct Base {
    virtual ~Base() = default;
    virtual R call(Args... args) = 0;
  };

  template<typename F>
  struct Impl final: Base {
    explicit Impl(F fn) : fn(std::move(fn)) {}

    R call(Args... args) override {
      if constexpr (std::is_void_v<R>) {
        this->fn(std::forward<Args>(args)...);
      } else {
        return this->fn(std::forward<Args>(args)...);
      }
    }

    F fn;
  };

  std::unique_ptr<Base> impl_;
};

} // namespace hierro

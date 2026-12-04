#pragma once

#include "hierro/core/function.hpp"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <memory>
#include <optional>
#include <queue>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace hierro {

template<typename T>
class AsyncTask;

class TaskPool {
public:
  using TaskFn = MoveOnlyFunction<void()>;

  static uint32_t default_worker_count();
  explicit TaskPool(uint32_t worker_count = default_worker_count());
  ~TaskPool();

  TaskPool(const TaskPool&) = delete;
  TaskPool& operator=(const TaskPool&) = delete;

  void submit(TaskFn fn);

  template<typename F>
    requires(!std::is_same_v<std::decay_t<F>, TaskFn>)
  void submit(F&& fn) {
    this->submit(TaskFn(std::forward<F>(fn)));
  }

  uint32_t worker_count() const {
    return this->worker_count_;
  }

  template<typename F>
  auto spawn_async(F&& fn) -> AsyncTask<std::invoke_result_t<std::decay_t<F>>>;

private:
  struct AsyncStateBase {
    virtual ~AsyncStateBase() = default;
  };

  template<typename T>
  friend class AsyncTask;

  template<typename T>
  struct AsyncState final: AsyncStateBase {
    std::mutex mutex;
    std::optional<T> value;
    bool done = false;
  };

  void worker_loop();

  uint32_t worker_count_ = 0;
  std::mutex mutex_;
  std::condition_variable condition_;
  std::queue<TaskFn> tasks_;
  std::vector<std::thread> workers_;
  bool stopping_ = false;
};

template<typename T>
class AsyncTask {
public:
  AsyncTask() = default;

  bool ready() const {
    if (!this->state_) {
      return false;
    }
    std::lock_guard lock(this->state_->mutex);
    return this->state_->done;
  }

  std::optional<T> try_take() {
    if (!this->state_) {
      return std::nullopt;
    }
    std::lock_guard lock(this->state_->mutex);
    if (!this->state_->done || !this->state_->value) {
      return std::nullopt;
    }
    std::optional<T> result = std::move(this->state_->value);
    this->state_->value.reset();
    return result;
  }

private:
  friend class TaskPool;

  explicit AsyncTask(std::shared_ptr<TaskPool::AsyncState<T>> state) : state_(std::move(state)) {}

  std::shared_ptr<TaskPool::AsyncState<T>> state_;
};

template<typename F>
auto TaskPool::spawn_async(F&& fn) -> AsyncTask<std::invoke_result_t<std::decay_t<F>>> {
  using T = std::invoke_result_t<std::decay_t<F>>;
  static_assert(!std::is_void_v<T>, "spawn_async requires a non-void result");
  auto state = std::make_shared<AsyncState<T>>();
  auto task = std::forward<F>(fn);
  this->submit([state, task = std::move(task)]() mutable {
    T value = task();
    {
      std::lock_guard lock(state->mutex);
      state->value.emplace(std::move(value));
      state->done = true;
    }
  });
  return AsyncTask<T>(std::move(state));
}

inline TaskPool& default_task_pool() {
  static TaskPool pool;
  return pool;
}

template<typename F>
auto spawn_async(F&& fn) -> AsyncTask<std::invoke_result_t<std::decay_t<F>>> {
  return default_task_pool().spawn_async(std::forward<F>(fn));
}

} // namespace hierro

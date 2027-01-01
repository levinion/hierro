#pragma once

#include "hierro/core/base/function.hpp"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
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

  // A synchronous data-parallel loop. The calling thread participates, so
  // the work is complete when this function returns.
  template<typename Fn>
  void parallel_for(size_t count, size_t min_batch_size, Fn&& fn) {
    if (count == 0) {
      return;
    }
    const size_t batch = std::max<size_t>(min_batch_size, 1);
    if (this->worker_count_ <= 1 || count <= batch || TaskPool::current_worker_pool_ != nullptr) {
      fn(size_t { 0 }, count);
      return;
    }
    const size_t chunks = std::min<size_t>(this->worker_count_, (count + batch - 1) / batch);
    const size_t chunk_size = (count + chunks - 1) / chunks;
    std::atomic<size_t> next { 0 };
    std::atomic<size_t> done { 0 };
    std::mutex mutex;
    std::condition_variable condition;
    const auto work = [&] {
      while (true) {
        const size_t index = next.fetch_add(1, std::memory_order_relaxed);
        if (index >= chunks) {
          break;
        }
        const size_t begin = index * chunk_size;
        const size_t end = std::min(count, begin + chunk_size);
        fn(begin, end);
      }
      {
        std::lock_guard lock(mutex);
        done.fetch_add(1, std::memory_order_release);
        condition.notify_all();
      }
    };
    for (size_t i = 0; i + 1 < chunks; ++i) {
      this->submit(work);
    }
    work();
    std::unique_lock lock(mutex);
    condition.wait(lock, [&] { return done.load(std::memory_order_acquire) == chunks; });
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

  inline static thread_local TaskPool* current_worker_pool_ = nullptr;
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

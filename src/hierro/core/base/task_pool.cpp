#include "hierro/core/base/task_pool.hpp"
#include <algorithm>

namespace hierro {

uint32_t TaskPool::default_worker_count() {
  const uint32_t hardware = std::thread::hardware_concurrency();
  return std::max(1u, hardware > 1 ? hardware - 1 : 1u);
}

TaskPool::TaskPool(uint32_t worker_count) : worker_count_(worker_count) {
  this->workers_.reserve(this->worker_count_);
  for (uint32_t i = 0; i < this->worker_count_; ++i) {
    this->workers_.emplace_back([this]() { this->worker_loop(); });
  }
}

TaskPool::~TaskPool() {
  {
    std::lock_guard lock(this->mutex_);
    this->stopping_ = true;
  }
  this->condition_.notify_all();
  for (auto& worker : this->workers_) {
    if (worker.joinable()) {
      worker.join();
    }
  }
}

void TaskPool::submit(TaskFn fn) {
  if (this->worker_count_ == 0) {
    fn();
    return;
  }
  {
    std::lock_guard lock(this->mutex_);
    if (this->stopping_) {
      return;
    }
    this->tasks_.push(std::move(fn));
  }
  this->condition_.notify_one();
}

void TaskPool::worker_loop() {
  TaskPool::current_worker_pool_ = this;
  while (true) {
    TaskFn task;
    {
      std::unique_lock lock(this->mutex_);
      this->condition_.wait(lock, [this]() { return this->stopping_ || !this->tasks_.empty(); });
      if (this->tasks_.empty()) {
        if (this->stopping_) {
          return;
        }
        continue;
      }
      task = std::move(this->tasks_.front());
      this->tasks_.pop();
    }
    task();
  }
  TaskPool::current_worker_pool_ = nullptr;
}

} // namespace hierro

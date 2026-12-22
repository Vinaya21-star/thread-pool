#include "thread_pool.h"

#include <stdexcept>
#include <utility>

namespace {

// The pool whose worker is running this code, or null on any other thread.
thread_local const ThreadPool* current_pool = nullptr;

}  // namespace

ThreadPool::ThreadPool(std::size_t threads) {
  if (threads == 0) {
    throw std::invalid_argument("ThreadPool needs at least one thread");
  }
  // Can throw as well, but no thread is running yet.
  workers_.reserve(threads);
  try {
    for (std::size_t i = 0; i < threads; ++i) {
      workers_.emplace_back([this] { worker_loop(); });
    }
  } catch (...) {
    // The destructor doesn't run for an object that was never fully built, so
    // the workers that did start have to be joined here. They must not outlive
    // the mutex and condition variable they use.
    shutdown();
    throw;
  }
}

ThreadPool::~ThreadPool() { shutdown(); }

void ThreadPool::shutdown() {
  // Checked first, so that a refused call leaves the pool running.
  if (current_pool == this) {
    throw std::logic_error("ThreadPool::shutdown called from its own task");
  }
  {
    std::lock_guard lock(mutex_);
    stopping_ = true;
  }
  not_empty_.notify_all();

  // A std::thread can be joined only once. The first caller joins them all
  // while any other caller waits here, then finds nothing left to join. mutex_
  // can't be used for this, because the workers need it to finish the queue.
  std::lock_guard join_lock(join_mutex_);
  for (std::thread& worker : workers_) {
    if (worker.joinable()) {
      worker.join();
    }
  }
}

void ThreadPool::enqueue(std::function<void()> task) {
  {
    std::lock_guard lock(mutex_);
    if (stopping_) {
      throw std::runtime_error("submit on a ThreadPool that was shut down");
    }
    tasks_.push(std::move(task));
  }
  // Notifying after unlocking means the woken worker doesn't immediately block
  // on a mutex we still hold.
  not_empty_.notify_one();
}

void ThreadPool::worker_loop() {
  current_pool = this;
  while (true) {
    // Declared inside the loop so that whatever the task captured is released
    // before this worker goes back to waiting.
    std::function<void()> task;
    {
      std::unique_lock lock(mutex_);
      // The condition guards against spurious wake-ups, and against a task
      // that was pushed before this worker started waiting.
      not_empty_.wait(lock, [this] { return stopping_ || !tasks_.empty(); });
      if (tasks_.empty()) {
        return;  // stopping, and nothing is left to finish
      }
      task = std::move(tasks_.front());
      tasks_.pop();
    }
    // Run without the lock, or only one task could run at a time.
    task();
  }
}

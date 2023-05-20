#pragma once

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

// A fixed group of threads that run tasks from one shared queue.
class ThreadPool {
 public:
  // Throws std::invalid_argument if `threads` is 0: no task would ever run.
  // If the system can't start one of the threads, the ones already running are
  // joined and the std::system_error is passed on.
  explicit ThreadPool(std::size_t threads);

  // Finishes every queued task, then stops the workers.
  ~ThreadPool();

  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;

  void submit(std::function<void()> task);

 private:
  void worker_loop();
  void stop_and_join();

  std::vector<std::thread> workers_;

  std::mutex mutex_;  // guards tasks_ and stopping_
  std::condition_variable not_empty_;
  std::queue<std::function<void()>> tasks_;
  bool stopping_ = false;
};

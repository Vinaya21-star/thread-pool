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

  // Calls shutdown().
  ~ThreadPool();

  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;

  // Throws std::runtime_error once shutdown has begun.
  void submit(std::function<void()> task);

  // Finishes every queued task, then stops the workers. Safe to call more than
  // once and from several threads at once: every call returns only when all
  // tasks are done and all workers have stopped.
  void shutdown();

 private:
  void worker_loop();

  std::vector<std::thread> workers_;
  std::mutex join_mutex_;  // held while joining workers_

  std::mutex mutex_;  // guards tasks_ and stopping_
  std::condition_variable not_empty_;
  std::queue<std::function<void()>> tasks_;
  bool stopping_ = false;
};

#pragma once

#include <condition_variable>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <type_traits>
#include <utility>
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

  // Queues `f` and returns a future for its result. If the task throws, the
  // exception comes out of future.get() and the worker carries on. Unlike the
  // future from std::async, this one can be dropped without waiting.
  // Throws std::runtime_error once shutdown has begun.
  template <typename F>
  auto submit(F&& f) -> std::future<std::invoke_result_t<std::decay_t<F>>>;

  // Finishes every queued task, then stops the workers. Safe to call more than
  // once and from several threads at once: every call returns only when all
  // tasks are done and all workers have stopped.
  void shutdown();

 private:
  void enqueue(std::function<void()> task);
  void worker_loop();

  std::vector<std::thread> workers_;
  std::mutex join_mutex_;  // held while joining workers_

  std::mutex mutex_;  // guards tasks_ and stopping_
  std::condition_variable not_empty_;
  std::queue<std::function<void()>> tasks_;
  bool stopping_ = false;
};

template <typename F>
auto ThreadPool::submit(F&& f)
    -> std::future<std::invoke_result_t<std::decay_t<F>>> {
  using Result = std::invoke_result_t<std::decay_t<F>>;
  // packaged_task stores the result or the exception for the future. It can be
  // moved but not copied, while std::function only holds copyable things. A
  // shared_ptr to it is copyable, so the queue stores that.
  auto task =
      std::make_shared<std::packaged_task<Result()>>(std::forward<F>(f));
  std::future<Result> result = task->get_future();
  enqueue([task] { (*task)(); });
  return result;
}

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

// A fixed group of threads that run tasks from one shared queue of limited
// length.
//
// Rule for users: a task must not wait for work on its own pool. If every
// worker waits for the future of a task that is still queued, or waits in
// submit for space in a full queue, no worker is left to make progress and the
// pool is deadlocked.
class ThreadPool {
 public:
  // `max_queue` is how many tasks can wait to be started; running tasks don't
  // count.
  //
  // Throws std::invalid_argument if `threads` is 0, because no task would ever
  // run, or if `max_queue` is 0. Zero can't mean "no queue", since every task
  // passes through the queue, and letting it mean "no limit" would make it easy
  // to lose the memory limit by accident.
  // If the system can't start one of the threads, the ones already running are
  // joined and the std::system_error is passed on.
  ThreadPool(std::size_t threads, std::size_t max_queue);

  // Calls shutdown(). Don't let one of the pool's own tasks destroy it, for
  // example by dropping the last shared_ptr to it: that ends the program.
  ~ThreadPool();

  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;

  // Queues f(args...) and returns a future for its result. If the task throws,
  // the exception comes out of future.get() and the worker carries on. Unlike
  // the future from std::async, this one can be dropped without waiting.
  //
  // `f` and the arguments are copied or moved into the task, as std::thread
  // does. Wrap an argument in std::ref to pass a reference; the caller then has
  // to keep that object alive until the task is done.
  //
  // Waits while the queue is full. Throws std::runtime_error once shutdown has
  // begun, also if it was already waiting for space.
  template <typename F, typename... Args>
  auto submit(F&& f, Args&&... args) -> std::future<
      std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>>;

  // Finishes every queued task, then stops the workers. Safe to call more than
  // once and from several threads at once: every call returns only when all
  // tasks are done and all workers have stopped.
  // Throws std::logic_error, and changes nothing, when called from one of this
  // pool's own tasks: that task would be waiting for itself to finish.
  void shutdown();

 private:
  void enqueue(std::function<void()> task);
  void worker_loop();

  std::vector<std::thread> workers_;
  std::mutex join_mutex_;  // held while joining workers_

  std::mutex mutex_;  // guards tasks_ and stopping_
  std::condition_variable not_empty_;  // workers wait here for a task
  std::condition_variable not_full_;   // submit waits here for space
  std::queue<std::function<void()>> tasks_;
  const std::size_t max_queue_;
  bool stopping_ = false;
};

template <typename F, typename... Args>
auto ThreadPool::submit(F&& f, Args&&... args) -> std::future<
    std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>> {
  using Result = std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>;
  // The task owns its function and arguments, because the caller's originals
  // may be gone by the time it runs. It runs only once, so it can move them
  // into the call; that is what makes move-only arguments work.
  auto call = [f = std::forward<F>(f),
               ... args = std::forward<Args>(args)]() mutable -> Result {
    return std::invoke(std::move(f), std::move(args)...);
  };
  // packaged_task stores the result or the exception for the future. It can be
  // moved but not copied, while std::function only holds copyable things. A
  // shared_ptr to it is copyable, so the queue stores that.
  auto task =
      std::make_shared<std::packaged_task<Result()>>(std::move(call));
  std::future<Result> result = task->get_future();
  enqueue([task] { (*task)(); });
  return result;
}

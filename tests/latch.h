#pragma once

#include <condition_variable>
#include <mutex>

// Does the same as std::latch, built from a mutex and a condition variable.
//
// With GCC 16, ThreadSanitizer sometimes reports a false data race on data that
// is handed over through std::latch: the load that ends wait() happens inside
// libstdc++.so, which isn't built with ThreadSanitizer, so it doesn't see that
// the threads synchronized. It does understand mutexes.
class Latch {
 public:
  explicit Latch(int count) : count_(count) {}

  void count_down() {
    std::lock_guard lock(mutex_);
    if (--count_ == 0) {
      // Notified under the lock, because a woken thread may destroy the latch.
      zero_.notify_all();
    }
  }

  void wait() {
    std::unique_lock lock(mutex_);
    zero_.wait(lock, [this] { return count_ == 0; });
  }

  void arrive_and_wait() {
    count_down();
    wait();
  }

 private:
  std::mutex mutex_;
  std::condition_variable zero_;
  int count_;
};

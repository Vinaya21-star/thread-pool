#include "thread_pool.h"

#include <gtest/gtest.h>

#include <atomic>
#include <latch>
#include <stdexcept>

TEST(Constructor, RejectsZeroThreads) {
  EXPECT_THROW(ThreadPool(0), std::invalid_argument);
}

TEST(Submit, RunsEveryTaskExactlyOnce) {
  constexpr int kTasks = 10'000;
  std::atomic<int> counter{0};
  std::latch all_done(kTasks);
  ThreadPool pool(4);
  for (int i = 0; i < kTasks; ++i) {
    pool.submit([&] {
      ++counter;
      all_done.count_down();
    });
  }
  all_done.wait();
  EXPECT_EQ(counter, kTasks);
}

TEST(Submit, RunsTasksOnAllWorkersAtOnce) {
  // Each task waits for all the others, so this only finishes if four tasks
  // really are running at the same time.
  constexpr int kThreads = 4;
  std::latch everyone_running(kThreads);
  ThreadPool pool(kThreads);
  for (int i = 0; i < kThreads; ++i) {
    pool.submit([&] { everyone_running.arrive_and_wait(); });
  }
  everyone_running.wait();
}

TEST(Destructor, FinishesQueuedTasks) {
  constexpr int kTasks = 100;
  std::atomic<int> finished{0};
  std::latch gate(1);
  {
    ThreadPool pool(1);
    // Holds the only worker, so the other tasks are still queued when the
    // destructor starts.
    pool.submit([&] { gate.wait(); });
    for (int i = 0; i < kTasks; ++i) {
      pool.submit([&] { ++finished; });
    }
    gate.count_down();
  }
  EXPECT_EQ(finished, kTasks);
}

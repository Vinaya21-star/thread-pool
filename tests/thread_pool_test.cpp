#include "thread_pool.h"

#include "latch.h"

#include <gtest/gtest.h>
#include <pthread.h>
#include <sys/resource.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <fstream>
#include <functional>
#include <future>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {

// Long enough that submit never has to wait, for tests about something else.
constexpr std::size_t kRoomyQueue = 1000;

// Leaves the process with room for only a few more threads: it gives each new
// thread a 1 GiB stack (address space, not real memory) and caps the address
// space 4.5 GiB above what is in use now. Undone when it goes out of scope.
class RoomForFourThreads {
 public:
  RoomForFourThreads() {
    pthread_getattr_default_np(&old_attributes_);
    getrlimit(RLIMIT_AS, &old_limit_);

    pthread_attr_t big_stack;
    pthread_attr_init(&big_stack);
    pthread_attr_setstacksize(&big_stack, kGiB);
    pthread_setattr_default_np(&big_stack);
    pthread_attr_destroy(&big_stack);

    rlimit limit = old_limit_;
    limit.rlim_cur = address_space_in_use() + 4 * kGiB + kGiB / 2;
    setrlimit(RLIMIT_AS, &limit);
  }

  ~RoomForFourThreads() {
    setrlimit(RLIMIT_AS, &old_limit_);
    pthread_setattr_default_np(&old_attributes_);
    pthread_attr_destroy(&old_attributes_);
  }

  RoomForFourThreads(const RoomForFourThreads&) = delete;
  RoomForFourThreads& operator=(const RoomForFourThreads&) = delete;

 private:
  static constexpr std::size_t kGiB = std::size_t{1} << 30;

  static std::size_t address_space_in_use() {
    std::size_t pages = 0;
    std::ifstream("/proc/self/statm") >> pages;
    return pages * 4096;
  }

  pthread_attr_t old_attributes_;
  rlimit old_limit_;
};

}  // namespace

TEST(Constructor, RejectsZeroThreads) {
  EXPECT_THROW(ThreadPool(0, 1), std::invalid_argument);
}

TEST(Constructor, RejectsAQueueWithoutRoom) {
  EXPECT_THROW(ThreadPool(1, 0), std::invalid_argument);
}

TEST(Constructor, RejectsMoreThreadsThanAVectorCanHold) {
  EXPECT_THROW(ThreadPool(std::numeric_limits<std::size_t>::max(), 1),
               std::length_error);
}

TEST(Constructor, JoinsStartedWorkersWhenAThreadCannotStart) {
  RoomForFourThreads limit;
  // Two threads do start under the limit, so the failure with eight comes
  // after some workers are already running.
  EXPECT_NO_THROW(ThreadPool(2, 1));
  // Without the join, this hangs or ends the whole program.
  EXPECT_THROW(ThreadPool(8, 1), std::system_error);
}

TEST(Submit, RunsEveryTaskExactlyOnce) {
  constexpr int kTasks = 10'000;
  std::atomic<int> counter{0};
  // A short queue, so that submit often has to wait for space.
  ThreadPool pool(4, 16);
  std::vector<std::future<void>> done;
  for (int i = 0; i < kTasks; ++i) {
    done.push_back(pool.submit([&] { ++counter; }));
  }
  for (std::future<void>& task : done) {
    task.get();
  }
  EXPECT_EQ(counter, kTasks);
}

TEST(Submit, RunsTasksOnAllWorkersAtOnce) {
  // Each task waits for all the others, so this only finishes if four tasks
  // really are running at the same time.
  constexpr int kThreads = 4;
  Latch everyone_running(kThreads);
  ThreadPool pool(kThreads, kRoomyQueue);
  for (int i = 0; i < kThreads; ++i) {
    pool.submit([&] { everyone_running.arrive_and_wait(); });
  }
  everyone_running.wait();
}

TEST(Submit, ReturnsTheResultThroughTheFuture) {
  ThreadPool pool(2, kRoomyQueue);
  std::future<std::string> text = pool.submit([] { return std::string("hi"); });
  std::future<std::unique_ptr<int>> move_only =
      pool.submit([] { return std::make_unique<int>(7); });
  EXPECT_EQ(text.get(), "hi");
  EXPECT_EQ(*move_only.get(), 7);
}

int add(int a, int b) { return a + b; }

struct Account {
  int balance;
  int balance_after(int deposit) const { return balance + deposit; }
};

TEST(Submit, PassesArgumentsToFunctionsAndMemberFunctions) {
  ThreadPool pool(2, kRoomyQueue);
  EXPECT_EQ(pool.submit(add, 2, 3).get(), 5);
  EXPECT_EQ(pool.submit(&Account::balance_after, Account{100}, 20).get(), 120);
}

TEST(Submit, AcceptsMoveOnlyFunctionsAndArguments) {
  ThreadPool pool(1, kRoomyQueue);
  auto by_value = [](std::unique_ptr<int> p) { return *p; };
  EXPECT_EQ(pool.submit(by_value, std::make_unique<int>(7)).get(), 7);

  auto move_only_function = [p = std::make_unique<int>(8)] { return *p; };
  EXPECT_EQ(pool.submit(std::move(move_only_function)).get(), 8);
}

TEST(Submit, CopiesArgumentsUnlessWrappedInRef) {
  Latch gate(1);
  ThreadPool pool(1, kRoomyQueue);
  // Holds the worker, so both variables change before the tasks read them.
  pool.submit([&] { gate.wait(); });

  int copied = 1;
  int referenced = 1;
  auto increment = [](int& value) { return ++value; };
  std::future<int> from_copy =
      pool.submit([](int value) { return value; }, copied);
  std::future<int> from_reference =
      pool.submit(increment, std::ref(referenced));
  copied = 10;
  referenced = 10;
  gate.count_down();

  EXPECT_EQ(from_copy.get(), 1);
  EXPECT_EQ(from_reference.get(), 11);
  EXPECT_EQ(referenced, 11);
}

TEST(Submit, CanReturnAReference) {
  int value = 1;
  ThreadPool pool(1, kRoomyQueue);
  std::future<int&> result =
      pool.submit([](int& v) -> int& { return v; }, std::ref(value));
  EXPECT_EQ(&result.get(), &value);
}

TEST(Submit, PassesExceptionsToTheCallerAndKeepsWorking) {
  // With one worker, the later task only runs if that worker survived.
  ThreadPool pool(1, kRoomyQueue);
  std::future<int> failing =
      pool.submit([]() -> int { throw std::out_of_range("no such row"); });
  std::future<int> later = pool.submit([] { return 5; });
  try {
    failing.get();
    FAIL() << "expected an exception";
  } catch (const std::out_of_range& error) {
    EXPECT_STREQ(error.what(), "no such row");
  }
  EXPECT_EQ(later.get(), 5);
}

TEST(QueueLimit, SubmitWaitsWhenTheQueueIsFull) {
  Latch worker_busy(1);
  Latch gate(1);
  ThreadPool pool(1, 2);
  pool.submit([&] {
    worker_busy.count_down();
    gate.wait();
  });
  worker_busy.wait();  // so the first task no longer takes up queue space
  pool.submit([] {});
  pool.submit([] {});

  std::promise<void> third_accepted;
  std::future<void> accepted = third_accepted.get_future();
  std::thread producer([&] {
    pool.submit([] {});
    third_accepted.set_value();
  });
  // Can't fail by accident on a slow machine: with the gate closed, the queue
  // never gets space, however long this waits.
  EXPECT_EQ(accepted.wait_for(std::chrono::milliseconds(50)),
            std::future_status::timeout);
  gate.count_down();
  accepted.wait();
  producer.join();
}

TEST(QueueLimit, HoldsWithSeveralProducers) {
  constexpr int kProducers = 4;
  constexpr int kTasksEach = 500;
  constexpr int kLimit = 2;
  std::atomic<int> submitted{0};
  std::atomic<int> started{0};
  std::atomic<int> most_waiting{0};
  {
    ThreadPool pool(1, kLimit);
    std::vector<std::thread> producers;
    for (int p = 0; p < kProducers; ++p) {
      producers.emplace_back([&] {
        for (int i = 0; i < kTasksEach; ++i) {
          pool.submit([&] {
            // Only the one worker writes most_waiting.
            most_waiting = std::max<int>(most_waiting, submitted - started);
            ++started;
          });
          ++submitted;
        }
      });
    }
    for (std::thread& producer : producers) {
      producer.join();
    }
  }
  EXPECT_EQ(started, kProducers * kTasksEach);
  // The tasks in the queue, plus the one that is doing the counting.
  EXPECT_LE(most_waiting, kLimit + 1);
}

TEST(Destructor, FinishesQueuedTasks) {
  constexpr int kTasks = 100;
  std::atomic<int> finished{0};
  Latch gate(1);
  {
    ThreadPool pool(1, kRoomyQueue);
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

TEST(Shutdown, FinishesQueuedTasks) {
  constexpr int kTasks = 100;
  std::atomic<int> finished{0};
  Latch gate(1);
  ThreadPool pool(1, kRoomyQueue);
  pool.submit([&] { gate.wait(); });
  for (int i = 0; i < kTasks; ++i) {
    pool.submit([&] { ++finished; });
  }
  gate.count_down();
  pool.shutdown();
  EXPECT_EQ(finished, kTasks);
}

TEST(Shutdown, MakesLaterSubmitsThrow) {
  ThreadPool pool(2, kRoomyQueue);
  pool.shutdown();
  EXPECT_THROW(pool.submit([] {}), std::runtime_error);
}

TEST(Shutdown, CanBeCalledTwice) {
  ThreadPool pool(2, kRoomyQueue);
  pool.shutdown();
  pool.shutdown();
}

TEST(Shutdown, CanBeCalledFromSeveralThreadsAtOnce) {
  constexpr int kCallers = 4;
  constexpr int kTasks = 100;
  std::atomic<int> finished{0};
  Latch gate(1);
  ThreadPool pool(2, kRoomyQueue);
  pool.submit([&] { gate.wait(); });
  for (int i = 0; i < kTasks; ++i) {
    pool.submit([&] { ++finished; });
  }

  Latch start(kCallers);
  std::vector<int> seen_by_caller(kCallers);
  std::vector<std::thread> callers;
  for (int i = 0; i < kCallers; ++i) {
    callers.emplace_back([&, i] {
      start.arrive_and_wait();
      pool.shutdown();
      seen_by_caller[i] = finished;
    });
  }
  // Open the gate only once every caller is about to call shutdown.
  start.wait();
  gate.count_down();
  for (std::thread& caller : callers) {
    caller.join();
  }
  // Every call waited for all the tasks, not only the call that came first.
  EXPECT_EQ(seen_by_caller, std::vector<int>(kCallers, kTasks));
}

TEST(Shutdown, IsRefusedInsideAPoolsOwnTask) {
  ThreadPool pool(1, kRoomyQueue);
  std::future<void> refused = pool.submit([&] { pool.shutdown(); });
  EXPECT_THROW(refused.get(), std::logic_error);
  // The refused call left the pool running.
  EXPECT_EQ(pool.submit([] { return 5; }).get(), 5);
}

TEST(Shutdown, WorksInsideATaskOfAnotherPool) {
  std::atomic<bool> finished{false};
  ThreadPool inner(1, kRoomyQueue);
  ThreadPool outer(1, kRoomyQueue);
  inner.submit([&] { finished = true; });
  outer.submit([&] { inner.shutdown(); }).get();
  EXPECT_TRUE(finished);
}

TEST(Shutdown, WakesASubmitThatIsWaitingForSpace) {
  Latch worker_busy(1);
  Latch gate(1);
  ThreadPool pool(1, 1);
  pool.submit([&] {
    worker_busy.count_down();
    gate.wait();
  });
  worker_busy.wait();
  std::future<int> queued = pool.submit([] { return 5; });

  std::promise<void> producer_done;
  std::future<void> done = producer_done.get_future();
  std::thread producer([&] {
    EXPECT_THROW(pool.submit([] {}), std::runtime_error);
    producer_done.set_value();
  });
  // Gives the producer time to start waiting. The test is also correct if it
  // doesn't get that far: submit then throws without having waited.
  EXPECT_EQ(done.wait_for(std::chrono::milliseconds(50)),
            std::future_status::timeout);

  std::thread stopper([&] { pool.shutdown(); });
  // The worker is still held, so only shutdown can have ended the wait.
  done.wait();
  gate.count_down();
  producer.join();
  stopper.join();
  EXPECT_EQ(queued.get(), 5);
}

#include "thread_pool.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <future>
#include <numeric>
#include <thread>
#include <vector>

namespace {

constexpr int kRuns = 5;

double median_ms(const std::function<void()>& work) {
  std::vector<double> times;
  for (int run = 0; run < kRuns; ++run) {
    const auto start = std::chrono::steady_clock::now();
    work();
    const std::chrono::duration<double, std::milli> elapsed =
        std::chrono::steady_clock::now() - start;
    times.push_back(elapsed.count());
  }
  std::sort(times.begin(), times.end());
  return times[times.size() / 2];
}

void check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "wrong result: %s\n", what);
    std::exit(1);
  }
}

// Slow on purpose (trial division): the benchmark needs work that keeps the CPU
// busy without touching memory.
bool is_prime(int n) {
  if (n < 2) return false;
  if (n % 2 == 0) return n == 2;
  for (int d = 3; d * d <= n; d += 2) {
    if (n % d == 0) return false;
  }
  return true;
}

int count_primes(int begin, int end) {
  int count = 0;
  for (int n = begin; n < end; ++n) {
    if (is_prime(n)) ++count;
  }
  return count;
}

void bench_primes() {
  constexpr int kLimit = 10'000'000;
  constexpr int kParts = 100;
  constexpr int kPartSize = kLimit / kParts;
  constexpr int kPrimesBelowLimit = 664'579;

  std::printf("Primes below %d in %d parts\n", kLimit, kParts);
  const double loop_ms = median_ms([] {
    int total = 0;
    for (int part = 0; part < kParts; ++part) {
      total += count_primes(part * kPartSize, (part + 1) * kPartSize);
    }
    check(total == kPrimesBelowLimit, "primes, loop");
  });
  std::printf("  plain loop   %8.1f ms\n", loop_ms);

  double one_thread_ms = 0;
  // 8 is the number of fast cores on the test machine; 16 and 28 show what the
  // slower cores and hyper-threads add.
  for (std::size_t threads : {1, 2, 4, 8, 16, 28}) {
    const double ms = median_ms([threads] {
      ThreadPool pool(threads, kParts);
      std::vector<std::future<int>> counts;
      for (int part = 0; part < kParts; ++part) {
        counts.push_back(pool.submit(count_primes, part * kPartSize,
                                     (part + 1) * kPartSize));
      }
      int total = 0;
      for (std::future<int>& count : counts) {
        total += count.get();
      }
      check(total == kPrimesBelowLimit, "primes, pool");
    });
    if (threads == 1) one_thread_ms = ms;
    std::printf("  %2zu threads   %8.1f ms   speed-up %5.2f\n", threads, ms,
                one_thread_ms / ms);
  }
}

constexpr int kTinyTasks = 100'000;
constexpr int kWorkers = 8;

// Work that takes about `steps` times one nanosecond. noinline keeps the
// compiler from turning the plain loop into something other than separate calls.
[[gnu::noinline]] unsigned scramble(unsigned value, int steps) {
  for (int i = 0; i < steps; ++i) {
    value = value * 1664525u + 1013904223u;
  }
  return value;
}

unsigned scramble_in_loop(int steps) {
  unsigned sum = 0;
  for (int i = 0; i < kTinyTasks; ++i) {
    sum += scramble(i, steps);
  }
  return sum;
}

unsigned scramble_in_pool(int steps) {
  ThreadPool pool(kWorkers, 1000);
  std::vector<std::future<unsigned>> results;
  results.reserve(kTinyTasks);
  for (int i = 0; i < kTinyTasks; ++i) {
    results.push_back(pool.submit(scramble, i, steps));
  }
  unsigned sum = 0;
  for (std::future<unsigned>& result : results) {
    sum += result.get();
  }
  return sum;
}

// Runs as many threads at a time as the pool has, to keep the comparison fair.
unsigned scramble_in_new_threads(int steps) {
  std::vector<unsigned> results(kTinyTasks);
  for (int first = 0; first < kTinyTasks; first += kWorkers) {
    const int last = std::min(first + kWorkers, kTinyTasks);
    std::vector<std::thread> threads;
    for (int i = first; i < last; ++i) {
      threads.emplace_back(
          [&results, i, steps] { results[i] = scramble(i, steps); });
    }
    for (std::thread& thread : threads) {
      thread.join();
    }
  }
  return std::accumulate(results.begin(), results.end(), 0u);
}

double us_per_task(double ms) { return ms * 1000 / kTinyTasks; }

void bench_thread_creation() {
  const unsigned expected = scramble_in_loop(1);
  const double pool_ms = median_ms([expected] {
    check(scramble_in_pool(1) == expected, "tiny tasks, pool");
  });
  const double threads_ms = median_ms([expected] {
    check(scramble_in_new_threads(1) == expected, "tiny tasks, new threads");
  });
  std::printf("\n%d tiny tasks, %d threads at a time\n", kTinyTasks, kWorkers);
  std::printf("  pool                   %8.1f ms   %6.2f us per task\n",
              pool_ms, us_per_task(pool_ms));
  std::printf("  new thread for each    %8.1f ms   %6.2f us per task\n",
              threads_ms, us_per_task(threads_ms));
}

void bench_plain_loop() {
  std::printf("\n%d tasks of growing size, pool of %d compared with a loop\n",
              kTinyTasks, kWorkers);
  for (int steps : {1, 100, 1'000, 10'000}) {
    const unsigned expected = scramble_in_loop(steps);
    const double loop_ms = median_ms([steps, expected] {
      check(scramble_in_loop(steps) == expected, "task size, loop");
    });
    const double pool_ms = median_ms([steps, expected] {
      check(scramble_in_pool(steps) == expected, "task size, pool");
    });
    std::printf(
        "  %7.3f us per task   loop %8.2f ms   pool %8.2f ms   speed-up %7.4f\n",
        us_per_task(loop_ms), loop_ms, pool_ms, loop_ms / pool_ms);
  }
}

}  // namespace

int main() {
#ifndef NDEBUG
  std::puts("Warning: not a Release build, so these numbers mean little.");
#endif
  bench_primes();
  bench_thread_creation();
  bench_plain_loop();
}

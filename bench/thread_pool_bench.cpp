#include "thread_pool.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <future>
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

}  // namespace

int main() {
#ifndef NDEBUG
  std::puts("Warning: not a Release build, so these numbers mean little.");
#endif
  bench_primes();
}

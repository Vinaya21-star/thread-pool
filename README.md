# Thread pool

A fixed group of threads that run tasks from a shared queue, written in C++20
with only the standard library. `submit` returns a `std::future`, the queue has
a maximum length, and shutdown finishes every queued task first.

```cpp
ThreadPool pool(4, 100);  // 4 threads, at most 100 waiting tasks
std::future<int> sum = pool.submit([](int a, int b) { return a + b; }, 2, 3);
sum.get();                // 5, or rethrows what the task threw
```

## Build and test

```bash
cmake -B build -DASAN=ON && cmake --build build && ctest --test-dir build --output-on-failure

# Data race check: the whole suite, 100 times
cmake -B build-tsan -DTSAN=ON && cmake --build build-tsan && ./build-tsan/tests --gtest_repeat=100

# Benchmark
cmake -B build-release -DCMAKE_BUILD_TYPE=Release && cmake --build build-release && ./build-release/bench
```

## Design

- **One queue, one mutex, two condition variables.** Workers wait on `not_empty_`,
  and `submit` waits on `not_full_`. A worker takes a task under the lock and runs
  it without the lock.
- **Tasks** are a `std::packaged_task`, which puts the result or the exception in
  the future. The function and its arguments are stored by value and moved into the
  call, so move-only arguments work and `std::ref` passes a reference.
- **`shutdown` can be called twice, or by several threads at once.** Every call
  returns only when all tasks are done. A `submit` waiting for space wakes up and
  throws.
- **`shutdown` from one of the pool's own tasks throws** `std::logic_error` and
  leaves the pool running, because a thread can't join itself.
- **`max_queue` of 0 throws**, like 0 threads. Reading it as "no limit" would make
  it easy to lose the memory limit by accident.
- **If a thread can't be started**, the constructor joins those already running and
  passes the error on.

## Results

Intel Core i7-14700HX (8 performance cores with two hardware threads each, 12
efficiency cores), GCC 16.2.1, Release build (`-O3`), Linux, on mains power with the
"balanced" profile and a desktop session running. Each time is the median of 5 runs.

| Primes below 10 million, 100 parts | Time | Speed-up |
|---|---|---|
| Plain loop | 1413 ms | |
| Pool, 1 thread | 1416 ms | 1.00 |
| Pool, 2 threads | 715 ms | 1.98 |
| Pool, 4 threads | 369 ms | 3.84 |
| Pool, 8 threads | 199 ms | **7.12** |
| Pool, 16 threads | 124 ms | 11.38 |
| Pool, 28 threads | 110 ms | 12.84 |

| 100,000 tasks, 8 threads | Plain loop | Pool | New thread for each |
|---|---|---|---|
| 1 ns each | 0.08 ms | 144 ms | 1065 ms |
| 0.07 µs each | 6.9 ms | 144 ms | not run |
| 1.2 µs each | 123 ms | 170 ms | not run |
| 10.5 µs each | 1054 ms | 157 ms | not run |

**Why the curve bends.** The parts share no data and there are only 100 of them, so
the queue costs almost nothing: one pool thread is as fast as the plain loop. What
bends the curve is the cores. Pinned with `taskset`, one thread needs 1419 ms on a
performance core and 2469 ms on an efficiency core, so an efficiency core adds only
about 0.57 of a fast one. With 8 threads, Linux doesn't keep all of them on the fast
cores: in a separate sampled run, about a third of the samples were on efficiency
cores. Pinned to the 8 performance cores (`taskset -c 0,2,4,6,8,10,12,14`), the speed-up rises from 7.12 to 7.58. The
rest is probably lower clock speed when many cores are busy (sampled at 3.8 GHz with
one thread, 3.5 GHz with eight) and workers that sit idle while the last parts finish.
Past 8 threads the extra workers mostly get efficiency cores, so each adds less.
Hyper-threads add almost nothing here: 4 performance cores give 3.92 with 4 threads
and 3.99 with 8, probably because both hardware threads of a core share its divider.
The 28-thread time is the least stable: the sampled run took 158 ms.

**What a task costs.** Going through the pool costs about 1.4 µs per task, and a new
thread for each about 10.7 µs, so the pool is 7 times faster than new threads. For
tiny tasks the plain loop still wins by far. In these runs the pool lost at 1.2 µs of
work per task and won 6.7 times at 10.5 µs, so group small work into larger tasks.

**Checks.** All 22 tests passed 100 times in a row under ThreadSanitizer with no
reports, and once with AddressSanitizer. A pool of 8 idle workers used 0.16 ms of CPU
time in 5 seconds.

## Known limits

- **A task must not wait for work on its own pool.** If every worker waits for a task
  that is still queued, or for space in a full queue, the pool is deadlocked.
- The pool can't be destroyed by one of its own tasks (this ends the program), nor
  while another thread is still inside `submit`; call `shutdown` and join that thread
  first.
- All workers share one lock, which limits throughput for very small tasks.
- No priorities, cancelling or work stealing.
- The thread start failure test uses Linux and glibc calls, so the tests need Linux.

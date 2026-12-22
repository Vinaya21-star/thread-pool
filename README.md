# Thread Pool

A small C++ experiment with reusing worker threads. A worker sleeps when the queue is empty and wakes up when a task arrives.

## Run it

Use a C++20 compiler and CMake 3.20 or newer. The first build fetches GoogleTest.

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

## How it works

Read the worker loop in [thread_pool.cpp](src/thread_pool.cpp) first. A mutex guards the queue and a condition variable wakes workers. The worker takes a task out of the queue, releases the mutex, and then runs the task.

```cpp
ThreadPool pool(2);
auto result = pool.submit([] { return 6 * 7; });
std::cout << result.get() << '\n';
```

## Try changing it

Submit two independent tasks and print their results. Then make one throw and see what happens when you call its future’s `get()`.

## Scope

The thread count is fixed and the queue has no size limit. Shutdown finishes queued work before joining the workers.

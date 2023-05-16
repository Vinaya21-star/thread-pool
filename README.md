# Thread pool

A fixed group of threads that run tasks from a shared queue, written in C++20
with only the standard library. Work in progress.

## Build and test

```bash
cmake -B build -DASAN=ON && cmake --build build && ctest --test-dir build --output-on-failure
```

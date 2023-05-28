cmake_minimum_required(VERSION 3.20)
project(thread_pool CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -Wpedantic)

option(ASAN "Address and undefined behaviour checks" OFF)
option(TSAN "Data race checks" OFF)
if(ASAN AND TSAN)
  message(FATAL_ERROR "ASAN and TSAN can't be combined; use two build folders")
endif()
if(ASAN)
  add_compile_options(-fsanitize=address,undefined -g)
  add_link_options(-fsanitize=address,undefined)
endif()
if(TSAN)
  add_compile_options(-fsanitize=thread -g)
  add_link_options(-fsanitize=thread)
endif()

include(FetchContent)
FetchContent_Declare(googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.14.0)
FetchContent_MakeAvailable(googletest)

enable_testing()
find_package(Threads REQUIRED)

add_library(thread_pool src/thread_pool.cpp)
target_include_directories(thread_pool PUBLIC include)
target_link_libraries(thread_pool PUBLIC Threads::Threads)

add_executable(tests tests/thread_pool_test.cpp)
target_link_libraries(tests PRIVATE thread_pool GTest::gtest_main)

include(GoogleTest)
# A deadlock would otherwise hang the test run forever.
gtest_discover_tests(tests PROPERTIES TIMEOUT 60)

# Build this with -DCMAKE_BUILD_TYPE=Release and without a sanitizer.
add_executable(bench bench/thread_pool_bench.cpp)
target_link_libraries(bench PRIVATE thread_pool)

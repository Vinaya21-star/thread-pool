#include <gtest/gtest.h>

#include <thread>

TEST(Setup, ThreadsRunAndJoin) {
  int value = 0;
  std::thread thread([&value] { value = 42; });
  thread.join();
  EXPECT_EQ(value, 42);
}

#include <gtest/gtest.h>
#include <parakit/credit_window.h>

#include <atomic>
#include <chrono>
#include <stop_token>
#include <thread>

using namespace std::chrono_literals;

TEST(CreditWindowTest, TracksInFlightAndHighWater) {
    parakit::CreditWindow window(2);

    EXPECT_TRUE(window.acquire());
    EXPECT_TRUE(window.acquire());
    EXPECT_EQ(window.in_flight(), 2u);
    EXPECT_EQ(window.high_water(), 2u);

    window.release();
    EXPECT_EQ(window.in_flight(), 1u);

    window.release();
    EXPECT_EQ(window.in_flight(), 0u);
    EXPECT_EQ(window.high_water(), 2u);
}

TEST(CreditWindowTest, AcquireBlocksUntilRelease) {
    parakit::CreditWindow window(1);
    ASSERT_TRUE(window.acquire());

    std::atomic<bool> acquired{false};
    std::thread waiter([&] {
        acquired.store(window.acquire(), std::memory_order_relaxed);
        window.release();
    });

    std::this_thread::sleep_for(10ms);
    EXPECT_FALSE(acquired.load(std::memory_order_relaxed));

    window.release();
    waiter.join();

    EXPECT_TRUE(acquired.load(std::memory_order_relaxed));
    EXPECT_EQ(window.in_flight(), 0u);
}

TEST(CreditWindowTest, StopWakesBlockedAcquire) {
    parakit::CreditWindow window(1);
    ASSERT_TRUE(window.acquire());

    std::stop_source stop;
    std::atomic<bool> acquired{true};
    std::thread waiter(
        [&] { acquired.store(window.acquire(stop.get_token()), std::memory_order_relaxed); });

    std::this_thread::sleep_for(10ms);
    stop.request_stop();
    waiter.join();

    EXPECT_FALSE(acquired.load(std::memory_order_relaxed));
    EXPECT_EQ(window.in_flight(), 1u);
    window.release();
    EXPECT_EQ(window.in_flight(), 0u);
}

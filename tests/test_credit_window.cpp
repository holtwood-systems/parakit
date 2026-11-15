#include <gtest/gtest.h>
#include <parakit/credit_window.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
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

TEST(CreditWindowTest, SupportsWeightedCredits) {
    parakit::CreditWindow window(10);

    EXPECT_TRUE(window.acquire(4));
    EXPECT_TRUE(window.acquire(6));
    EXPECT_EQ(window.in_flight(), 10u);
    EXPECT_EQ(window.high_water(), 10u);

    window.release(4);
    EXPECT_EQ(window.in_flight(), 6u);

    window.release(6);
    EXPECT_EQ(window.in_flight(), 0u);
}

TEST(CreditWindowTest, ZeroWeightDoesNotConsumeBudget) {
    parakit::CreditWindow window(1);

    EXPECT_TRUE(window.acquire(0));
    EXPECT_EQ(window.in_flight(), 0u);
    window.release(0);
    EXPECT_EQ(window.in_flight(), 0u);
}

TEST(CreditWindowTest, RejectsWeightAboveMaximum) {
    parakit::CreditWindow window(8);

    EXPECT_THROW(static_cast<void>(window.acquire(9)), std::invalid_argument);
    EXPECT_EQ(window.in_flight(), 0u);
}

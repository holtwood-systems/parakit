#include <gtest/gtest.h>
#include <parakit/bounded_queue.h>

#include <atomic>
#include <chrono>
#include <optional>
#include <stop_token>
#include <thread>

using namespace std::chrono_literals;

TEST(BoundedQueueTest, PreservesFifoAndDrainsOnClose) {
    parakit::BoundedQueue<int> queue(2);

    EXPECT_TRUE(queue.push(1));
    EXPECT_TRUE(queue.push(2));
    queue.close();

    EXPECT_EQ(queue.pop(), std::optional<int>(1));
    EXPECT_EQ(queue.pop(), std::optional<int>(2));
    EXPECT_EQ(queue.pop(), std::nullopt);

    const auto stats = queue.stats();
    EXPECT_EQ(stats.pushes, 2u);
    EXPECT_EQ(stats.pops, 2u);
    EXPECT_EQ(stats.high_water, 2u);
}

TEST(BoundedQueueTest, StopWakesBlockedPop) {
    parakit::BoundedQueue<int> queue(1);
    std::stop_source stop;
    std::optional<int> result;

    std::thread consumer([&] { result = queue.pop(stop.get_token()); });

    std::this_thread::sleep_for(10ms);
    stop.request_stop();
    consumer.join();

    EXPECT_FALSE(result.has_value());
}

TEST(BoundedQueueTest, StopWakesBlockedPush) {
    parakit::BoundedQueue<int> queue(1);
    ASSERT_TRUE(queue.push(1));

    std::stop_source stop;
    std::atomic<bool> pushed{true};

    std::thread producer(
        [&] { pushed.store(queue.push(2, stop.get_token()), std::memory_order_relaxed); });

    std::this_thread::sleep_for(10ms);
    stop.request_stop();
    producer.join();

    EXPECT_FALSE(pushed.load(std::memory_order_relaxed));
    queue.close();
    EXPECT_EQ(queue.pop(), std::optional<int>(1));
}

#include <gtest/gtest.h>
#include <parakit/pipeline.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

TEST(PipelineTest, PreservesOrderWithOutOfOrderWorkers) {
    constexpr int count = 400;
    std::vector<int> sink;

    parakit::Pipeline<int, int> pipeline(
        {.workers = 4, .queue_capacity = 8, .max_in_flight = 32},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            if (next == count) {
                return std::nullopt;
            }
            return next++;
        },
        [](int value, std::stop_token) {
            std::this_thread::sleep_for(std::chrono::microseconds((value * 17) % 7));
            return value * value;
        },
        [&sink](int value) { sink.push_back(value); });

    const auto result = pipeline.run();

    ASSERT_TRUE(result.status) << result.status.message();
    ASSERT_EQ(sink.size(), static_cast<std::size_t>(count));
    for (int index = 0; index < count; ++index) {
        EXPECT_EQ(sink[static_cast<std::size_t>(index)], index * index);
    }
    EXPECT_EQ(result.metrics.committed_items, static_cast<std::uint64_t>(count));
    EXPECT_LE(result.metrics.in_flight_high_water, 32u);
}

TEST(PipelineTest, PropagatesTransformErrorWithoutHanging) {
    std::vector<int> sink;

    parakit::Pipeline<int, int> pipeline(
        {.workers = 4, .queue_capacity = 8, .max_in_flight = 32},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            if (next == 200) {
                return std::nullopt;
            }
            return next++;
        },
        [](int value, std::stop_token) -> int {
            if (value == 13) {
                throw std::runtime_error("transform failed");
            }
            return value;
        },
        [&sink](int value) { sink.push_back(value); });

    const auto result = pipeline.run();

    EXPECT_EQ(result.status.code(), parakit::StatusCode::error);
    EXPECT_NE(result.status.message().find("transform failed"), std::string::npos);
    EXPECT_LE(sink.size(), 13u);
    for (std::size_t index = 0; index < sink.size(); ++index) {
        EXPECT_EQ(sink[index], static_cast<int>(index));
    }
}

TEST(PipelineTest, PropagatesSourceError) {
    std::vector<int> sink;

    parakit::Pipeline<int, int> pipeline(
        {.workers = 2, .queue_capacity = 4, .max_in_flight = 8},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            if (next == 5) {
                throw std::runtime_error("source failed");
            }
            return next++;
        },
        [](int value, std::stop_token) { return value; },
        [&sink](int value) { sink.push_back(value); });

    const auto result = pipeline.run();

    EXPECT_EQ(result.status.code(), parakit::StatusCode::error);
    EXPECT_NE(result.status.message().find("source failed"), std::string::npos);
    EXPECT_LE(sink.size(), 5u);
    for (std::size_t index = 0; index < sink.size(); ++index) {
        EXPECT_EQ(sink[index], static_cast<int>(index));
    }
}

TEST(PipelineTest, RejectsInvalidConfig) {
    EXPECT_THROW((parakit::Pipeline<int, int>(
                     {.workers = 0, .queue_capacity = 1, .max_in_flight = 1},
                     [](std::stop_token) -> std::optional<int> { return std::nullopt; },
                     [](int value, std::stop_token) { return value; }, [](int) {})),
                 std::invalid_argument);
}

TEST(PipelineTest, PropagatesSinkError) {
    std::vector<int> sink;

    parakit::Pipeline<int, int> pipeline(
        {.workers = 2, .queue_capacity = 8, .max_in_flight = 16},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            if (next == 100) {
                return std::nullopt;
            }
            return next++;
        },
        [](int value, std::stop_token) { return value; },
        [&sink](int value) {
            if (value == 3) {
                throw std::runtime_error("sink failed");
            }
            sink.push_back(value);
        });

    const auto result = pipeline.run();

    EXPECT_EQ(result.status.code(), parakit::StatusCode::error);
    EXPECT_NE(result.status.message().find("sink failed"), std::string::npos);
    ASSERT_EQ(sink.size(), 3u);
    EXPECT_EQ(sink[0], 0);
    EXPECT_EQ(sink[1], 1);
    EXPECT_EQ(sink[2], 2);
}

TEST(PipelineTest, ExternalCancellationReturnsCancelled) {
    std::stop_source stop;
    std::atomic<int> produced{0};

    parakit::Pipeline<int, int> pipeline(
        {.workers = 2, .queue_capacity = 4, .max_in_flight = 8},
        [&produced](std::stop_token token) -> std::optional<int> {
            if (token.stop_requested()) {
                return std::nullopt;
            }
            return produced.fetch_add(1, std::memory_order_relaxed);
        },
        [](int value, std::stop_token) {
            std::this_thread::sleep_for(1ms);
            return value;
        },
        [](int) { std::this_thread::sleep_for(1ms); });

    std::thread canceller([&stop] {
        std::this_thread::sleep_for(20ms);
        stop.request_stop();
    });

    const auto result = pipeline.run(stop.get_token());
    canceller.join();

    EXPECT_EQ(result.status.code(), parakit::StatusCode::cancelled);
}

TEST(PipelineTest, SupportsMoveOnlyPayload) {
    std::vector<int> sink;

    parakit::Pipeline<std::unique_ptr<int>, std::unique_ptr<int>> pipeline(
        {.workers = 2, .queue_capacity = 4, .max_in_flight = 8},
        [next = 0](std::stop_token) mutable -> std::optional<std::unique_ptr<int>> {
            if (next == 10) {
                return std::nullopt;
            }
            return std::make_unique<int>(next++);
        },
        [](std::unique_ptr<int> value, std::stop_token) {
            *value += 1;
            return value;
        },
        [&sink](std::unique_ptr<int> value) { sink.push_back(*value); });

    const auto result = pipeline.run();

    ASSERT_TRUE(result.status) << result.status.message();
    ASSERT_EQ(sink.size(), 10u);
    for (int index = 0; index < 10; ++index) {
        EXPECT_EQ(sink[static_cast<std::size_t>(index)], index + 1);
    }
}

TEST(PipelineTest, InFlightAndReorderWindowsAreBounded) {
    constexpr std::size_t limit = 4;
    std::vector<int> sink;

    parakit::Pipeline<int, int> pipeline(
        {.workers = 4, .queue_capacity = 2, .max_in_flight = limit},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            if (next == 200) {
                return std::nullopt;
            }
            return next++;
        },
        [](int value, std::stop_token) {
            std::this_thread::sleep_for(1ms);
            return value;
        },
        [&sink](int value) {
            std::this_thread::sleep_for(1ms);
            sink.push_back(value);
        });

    const auto result = pipeline.run();

    ASSERT_TRUE(result.status) << result.status.message();
    EXPECT_EQ(sink.size(), 200u);
    EXPECT_LE(result.metrics.in_flight_high_water, limit);
    EXPECT_LE(result.metrics.reorder_high_water, limit);
}

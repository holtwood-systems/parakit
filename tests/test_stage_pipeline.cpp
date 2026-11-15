#include <gtest/gtest.h>
#include <parakit/stage_pipeline.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace {

auto make_stage_pipeline(int count, std::vector<int>& sink) -> parakit::StagePipeline<int> {
    return {
        {.queue_capacity = 8, .max_in_flight = 32},
        [next = 0, count](std::stop_token) mutable -> std::optional<int> {
            if (next == count) {
                return std::nullopt;
            }
            return next++;
        },
        {
            {.workers = 4,
             .transform =
                 [](int value, std::stop_token) {
                     std::this_thread::sleep_for(std::chrono::microseconds((value * 13) % 5));
                     return value + 1;
                 }},
            {.workers = 3,
             .transform =
                 [](int value, std::stop_token) {
                     std::this_thread::sleep_for(std::chrono::microseconds((value * 7) % 5));
                     return value * 2;
                 }},
            {.workers = 2,
             .transform =
                 [](int value, std::stop_token) {
                     std::this_thread::sleep_for(std::chrono::microseconds((value * 11) % 5));
                     return value - 3;
                 }},
        },
        [&sink](int value) { sink.push_back(value); },
    };
}

}  // namespace

TEST(StagePipelineTest, PreservesOrderAcrossStages) {
    constexpr int count = 600;
    std::vector<int> sink;
    auto pipeline = make_stage_pipeline(count, sink);

    const auto result = pipeline.run();

    ASSERT_TRUE(result.status) << result.status.message();
    ASSERT_EQ(sink.size(), static_cast<std::size_t>(count));
    for (int index = 0; index < count; ++index) {
        EXPECT_EQ(sink[static_cast<std::size_t>(index)], (index + 1) * 2 - 3);
    }
    EXPECT_EQ(result.metrics.source_items, static_cast<std::uint64_t>(count));
    EXPECT_EQ(result.metrics.transformed_items, static_cast<std::uint64_t>(count) * 3);
    EXPECT_EQ(result.metrics.committed_items, static_cast<std::uint64_t>(count));
    EXPECT_LE(result.metrics.in_flight_high_water, 32u);
    EXPECT_LE(result.metrics.reorder_high_water, 32u);
    EXPECT_EQ(result.metrics.input_queue.pushes, static_cast<std::uint64_t>(count));
    EXPECT_EQ(result.metrics.output_queue.pops, static_cast<std::uint64_t>(count));
}

TEST(StagePipelineTest, RespectsPerStageWorkerLimits) {
    constexpr int count = 80;
    std::atomic<int> stage0_active{0};
    std::atomic<int> stage0_peak{0};
    std::atomic<int> stage1_active{0};
    std::atomic<int> stage1_peak{0};

    auto enter = [](std::atomic<int>& active, std::atomic<int>& peak) {
        const int now = active.fetch_add(1, std::memory_order_relaxed) + 1;
        int previous = peak.load(std::memory_order_relaxed);
        while (now > previous &&
               !peak.compare_exchange_weak(previous, now, std::memory_order_relaxed)) {
        }
    };
    auto leave = [](std::atomic<int>& active) {
        active.fetch_sub(1, std::memory_order_relaxed);
    };

    std::vector<int> sink;
    parakit::StagePipeline<int> pipeline(
        {.queue_capacity = 4, .max_in_flight = 16},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            if (next == count) {
                return std::nullopt;
            }
            return next++;
        },
        {
            {.workers = 2,
             .transform =
                 [&](int value, std::stop_token) {
                     enter(stage0_active, stage0_peak);
                     std::this_thread::sleep_for(1ms);
                     leave(stage0_active);
                     return value;
                 }},
            {.workers = 1,
             .transform =
                 [&](int value, std::stop_token) {
                     enter(stage1_active, stage1_peak);
                     std::this_thread::sleep_for(1ms);
                     leave(stage1_active);
                     return value;
                 }},
        },
        [&sink](int value) { sink.push_back(value); });

    const auto result = pipeline.run();

    ASSERT_TRUE(result.status) << result.status.message();
    ASSERT_EQ(sink.size(), static_cast<std::size_t>(count));
    EXPECT_LE(stage0_peak.load(std::memory_order_relaxed), 2);
    EXPECT_EQ(stage1_peak.load(std::memory_order_relaxed), 1);
}

TEST(StagePipelineTest, PropagatesSourceError) {
    std::vector<int> sink;
    parakit::StagePipeline<int> pipeline(
        {.queue_capacity = 4, .max_in_flight = 8},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            if (next == 5) {
                throw std::runtime_error("stage source failed");
            }
            return next++;
        },
        {{.workers = 2, .transform = [](int value, std::stop_token) { return value; }}},
        [&sink](int value) { sink.push_back(value); });

    const auto result = pipeline.run();

    EXPECT_EQ(result.status.code(), parakit::StatusCode::error);
    EXPECT_NE(result.status.message().find("stage source failed"), std::string::npos);
    EXPECT_LE(sink.size(), 5u);
    for (std::size_t index = 0; index < sink.size(); ++index) {
        EXPECT_EQ(sink[index], static_cast<int>(index));
    }
}

TEST(StagePipelineTest, PropagatesMiddleStageError) {
    std::vector<int> sink;
    parakit::StagePipeline<int> pipeline(
        {.queue_capacity = 4, .max_in_flight = 16},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            if (next == 40) {
                return std::nullopt;
            }
            return next++;
        },
        {
            {.workers = 2, .transform = [](int value, std::stop_token) { return value; }},
            {.workers = 2,
             .transform = [](int value, std::stop_token) -> int {
                 if (value == 7) {
                     throw std::runtime_error("stage transform failed");
                 }
                 return value;
             }},
            {.workers = 2, .transform = [](int value, std::stop_token) { return value; }},
        },
        [&sink](int value) { sink.push_back(value); });

    const auto result = pipeline.run();

    EXPECT_EQ(result.status.code(), parakit::StatusCode::error);
    EXPECT_NE(result.status.message().find("stage transform failed"), std::string::npos);
    EXPECT_LE(sink.size(), 7u);
    for (std::size_t index = 0; index < sink.size(); ++index) {
        EXPECT_EQ(sink[index], static_cast<int>(index));
    }
}

TEST(StagePipelineTest, PropagatesSinkError) {
    std::vector<int> sink;
    parakit::StagePipeline<int> pipeline(
        {.queue_capacity = 8, .max_in_flight = 16},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            if (next == 100) {
                return std::nullopt;
            }
            return next++;
        },
        {
            {.workers = 2, .transform = [](int value, std::stop_token) { return value; }},
            {.workers = 2, .transform = [](int value, std::stop_token) { return value; }},
        },
        [&sink](int value) {
            if (value == 3) {
                throw std::runtime_error("stage sink failed");
            }
            sink.push_back(value);
        });

    const auto result = pipeline.run();

    EXPECT_EQ(result.status.code(), parakit::StatusCode::error);
    EXPECT_NE(result.status.message().find("stage sink failed"), std::string::npos);
    ASSERT_EQ(sink.size(), 3u);
    EXPECT_EQ(sink[0], 0);
    EXPECT_EQ(sink[1], 1);
    EXPECT_EQ(sink[2], 2);
}

TEST(StagePipelineTest, ExternalCancellationReturnsCancelled) {
    std::stop_source stop;
    std::atomic<int> produced{0};

    parakit::StagePipeline<int> pipeline(
        {.queue_capacity = 4, .max_in_flight = 8},
        [&produced](std::stop_token token) -> std::optional<int> {
            if (token.stop_requested()) {
                return std::nullopt;
            }
            return produced.fetch_add(1, std::memory_order_relaxed);
        },
        {
            {.workers = 2,
             .transform =
                 [](int value, std::stop_token) {
                     std::this_thread::sleep_for(1ms);
                     return value;
                 }},
            {.workers = 2,
             .transform =
                 [](int value, std::stop_token) {
                     std::this_thread::sleep_for(1ms);
                     return value;
                 }},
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

TEST(StagePipelineTest, BoundsInFlightItemsAndBytes) {
    constexpr std::size_t limit = 48;
    std::vector<int> sink;

    parakit::StagePipeline<int> pipeline(
        {.queue_capacity = 2, .max_in_flight = 4, .max_in_flight_bytes = limit},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            if (next == 200) {
                return std::nullopt;
            }
            return next++;
        },
        {
            {.workers = 3,
             .transform =
                 [](int value, std::stop_token) {
                     std::this_thread::sleep_for(std::chrono::microseconds(100));
                     return value + 1;
                 }},
            {.workers = 3,
             .transform =
                 [](int value, std::stop_token) {
                     std::this_thread::sleep_for(std::chrono::microseconds(100));
                     return value + 1;
                 }},
            {.workers = 3,
             .transform =
                 [](int value, std::stop_token) {
                     std::this_thread::sleep_for(std::chrono::microseconds(100));
                     return value + 1;
                 }},
        },
        [&sink](int value) {
            std::this_thread::sleep_for(std::chrono::microseconds(100));
            sink.push_back(value);
        },
        [](const int&) { return std::size_t{8}; });

    const auto result = pipeline.run();

    ASSERT_TRUE(result.status) << result.status.message();
    ASSERT_EQ(sink.size(), 200u);
    EXPECT_EQ(sink.front(), 3);
    EXPECT_EQ(sink.back(), 202);
    EXPECT_LE(result.metrics.in_flight_high_water, 4u);
    EXPECT_LE(result.metrics.in_flight_bytes_high_water, limit);
    EXPECT_LE(result.metrics.reorder_high_water, 4u);
}

TEST(StagePipelineTest, SupportsMoveOnlyPayload) {
    std::vector<int> sink;
    parakit::StagePipeline<std::unique_ptr<int>> pipeline(
        {.queue_capacity = 4, .max_in_flight = 8},
        [next = 0](std::stop_token) mutable -> std::optional<std::unique_ptr<int>> {
            if (next == 10) {
                return std::nullopt;
            }
            return std::make_unique<int>(next++);
        },
        {
            {.workers = 2,
             .transform =
                 [](std::unique_ptr<int> value, std::stop_token) {
                     *value += 1;
                     return value;
                 }},
            {.workers = 2,
             .transform =
                 [](std::unique_ptr<int> value, std::stop_token) {
                     *value += 10;
                     return value;
                 }},
        },
        [&sink](std::unique_ptr<int> value) { sink.push_back(*value); });

    const auto result = pipeline.run();

    ASSERT_TRUE(result.status) << result.status.message();
    ASSERT_EQ(sink.size(), 10u);
    for (int index = 0; index < 10; ++index) {
        EXPECT_EQ(sink[static_cast<std::size_t>(index)], index + 11);
    }
}

TEST(StagePipelineTest, RejectsInvalidConfig) {
    auto source = [](std::stop_token) -> std::optional<int> {
        return std::nullopt;
    };
    auto transform = [](int value, std::stop_token) {
        return value;
    };
    auto sink = [](int) {
    };

    EXPECT_THROW(
        (parakit::StagePipeline<int>({.queue_capacity = 1, .max_in_flight = 1}, source, {}, sink)),
        std::invalid_argument);
    EXPECT_THROW((parakit::StagePipeline<int>({.queue_capacity = 1, .max_in_flight = 1}, source,
                                              {{.workers = 0, .transform = transform}}, sink)),
                 std::invalid_argument);
    EXPECT_THROW((parakit::StagePipeline<int>({.queue_capacity = 1, .max_in_flight = 1}, source,
                                              {{.workers = 1, .transform = {}}}, sink)),
                 std::invalid_argument);
    EXPECT_THROW((parakit::StagePipeline<int>(
                     {.queue_capacity = 1, .max_in_flight = 1, .max_in_flight_bytes = 16}, source,
                     {{.workers = 1, .transform = transform}}, sink)),
                 std::invalid_argument);
    EXPECT_THROW((parakit::StagePipeline<int>({.queue_capacity = 1, .max_in_flight = 1}, {},
                                              {{.workers = 1, .transform = transform}}, sink)),
                 std::invalid_argument);
    EXPECT_THROW((parakit::StagePipeline<int>({.queue_capacity = 1, .max_in_flight = 1}, source,
                                              {{.workers = 1, .transform = transform}}, {})),
                 std::invalid_argument);
}

TEST(StagePipelineTest, RejectsItemLargerThanByteBudget) {
    std::vector<int> sink;
    parakit::StagePipeline<int> pipeline(
        {.queue_capacity = 2, .max_in_flight = 4, .max_in_flight_bytes = 16},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            if (next == 1) {
                return std::nullopt;
            }
            return next++;
        },
        {{.workers = 1, .transform = [](int value, std::stop_token) { return value; }}},
        [&sink](int value) { sink.push_back(value); }, [](const int&) { return std::size_t{32}; });

    const auto result = pipeline.run();

    EXPECT_EQ(result.status.code(), parakit::StatusCode::error);
    EXPECT_NE(result.status.message().find("weight exceeds"), std::string::npos);
    EXPECT_TRUE(sink.empty());
}

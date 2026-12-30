#include <gtest/gtest.h>
#include <parakit/executor.h>

#include <atomic>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

TEST(ExecutorTest, SequentialCoversEveryIndexExactlyOnce) {
    constexpr std::size_t count = 1000;
    std::vector<int> visits(count, 0);

    parakit::parallel_for(
        count,
        [&](std::size_t begin, std::size_t end) {
            for (std::size_t index = begin; index < end; ++index) {
                ++visits[index];
            }
        },
        parakit::ExecutorConfig{.backend = parakit::Backend::sequential, .grain_size = 17});

    for (const int visits_for_index : visits) {
        EXPECT_EQ(visits_for_index, 1);
    }
}

TEST(ExecutorTest, SequentialRangesEndAtSizeMaxWithoutWrapping) {
    constexpr auto count = std::numeric_limits<std::size_t>::max();
    constexpr auto grain = count / 2 + 1;
    constexpr parakit::ExecutorConfig config{.grain_size = grain};
    std::size_t cursor = 0;
    auto visit = [&](std::size_t begin, std::size_t end) {
        if (begin >= end) {
            throw std::logic_error("range wrapped");
        }
        EXPECT_EQ(begin, cursor);
        EXPECT_EQ(end, begin == 0 ? grain : count);
        cursor = end;
    };

    parakit::parallel_for(count, visit, config);
    EXPECT_EQ(cursor, count);

    cursor = 0;
    const auto total = parakit::parallel_reduce<std::size_t>(
        count, 0,
        [&](std::size_t begin, std::size_t end, std::size_t& partial) {
            visit(begin, end);
            partial += end - begin;
        },
        std::plus<>{}, config);
    EXPECT_EQ(total, count);
}

#ifndef PARAKIT_HAS_TBB
TEST(ExecutorTest, OneTbbUnavailableThrows) {
    EXPECT_THROW(
        parakit::parallel_for(
            1000, [](std::size_t, std::size_t) {},
            parakit::ExecutorConfig{.backend = parakit::Backend::one_tbb, .grain_size = 1}),
        std::runtime_error);
}
#endif

#ifdef PARAKIT_HAS_TBB
TEST(ExecutorTest, TbbMatchesSequentialSum) {
    constexpr std::size_t count = 100000;
    std::atomic<std::uint64_t> sum{0};

    parakit::parallel_for(
        count,
        [&](std::size_t begin, std::size_t end) {
            std::uint64_t local = 0;
            for (std::size_t index = begin; index < end; ++index) {
                local += index;
            }
            sum.fetch_add(local, std::memory_order_relaxed);
        },
        parakit::ExecutorConfig{.backend = parakit::Backend::one_tbb, .grain_size = 1024});

    const std::uint64_t n = count - 1;
    EXPECT_EQ(sum.load(std::memory_order_relaxed), n * (n + 1) / 2);
}

TEST(ExecutorTest, TbbPropagatesBodyException) {
    EXPECT_THROW(
        parakit::parallel_for(
            1000,
            [](std::size_t begin, std::size_t) {
                if (begin == 500) {
                    throw std::runtime_error("body failed");
                }
            },
            parakit::ExecutorConfig{.backend = parakit::Backend::one_tbb, .grain_size = 1}),
        std::runtime_error);
}
#endif

TEST(ExecutorTest, SequentialReduceMatchesExpectedSum) {
    constexpr std::size_t count = 10000;

    const auto sum = parakit::parallel_reduce<std::uint64_t>(
        count, 0,
        [](std::size_t begin, std::size_t end, std::uint64_t& accumulator) {
            for (std::size_t index = begin; index < end; ++index) {
                accumulator += index;
            }
        },
        [](std::uint64_t left, std::uint64_t right) { return left + right; },
        parakit::ExecutorConfig{.backend = parakit::Backend::sequential, .grain_size = 64});

    const std::uint64_t n = count - 1;
    EXPECT_EQ(sum, n * (n + 1) / 2);
}

TEST(ExecutorTest, ReduceSupportsCustomAccumulator) {
    struct Accumulator {
        std::uint64_t sum = 0;
        std::size_t count = 0;
    };

    constexpr std::size_t count = 4096;
    const auto result = parakit::parallel_reduce<Accumulator>(
        count, {},
        [](std::size_t begin, std::size_t end, Accumulator& accumulator) {
            for (std::size_t index = begin; index < end; ++index) {
                accumulator.sum += index;
                ++accumulator.count;
            }
        },
        [](Accumulator left, Accumulator right) {
            left.sum += right.sum;
            left.count += right.count;
            return left;
        },
        parakit::ExecutorConfig{.backend = parakit::Backend::sequential, .grain_size = 128});

    EXPECT_EQ(result.count, count);
    const std::uint64_t n = count - 1;
    EXPECT_EQ(result.sum, n * (n + 1) / 2);
}

TEST(ExecutorTest, ReduceEmptyRangeReturnsIdentity) {
    const auto result = parakit::parallel_reduce<std::uint64_t>(
        0, 42, [](std::size_t, std::size_t, std::uint64_t&) { FAIL(); },
        [](std::uint64_t left, std::uint64_t right) { return left + right; },
        parakit::ExecutorConfig{.backend = parakit::Backend::one_tbb, .grain_size = 32});

    EXPECT_EQ(result, 42u);
}

TEST(ExecutorTest, ReduceRejectsEmptyCallables) {
    EXPECT_THROW(
        (parakit::parallel_reduce<std::uint64_t>(
            10, 0, parakit::ReduceBody<std::uint64_t>{}, parakit::ReduceOp<std::uint64_t>{},
            parakit::ExecutorConfig{.backend = parakit::Backend::sequential, .grain_size = 1})),
        std::invalid_argument);
}

#ifndef PARAKIT_HAS_TBB
TEST(ExecutorTest, ReduceOneTbbUnavailableThrows) {
    EXPECT_THROW(
        (parakit::parallel_reduce<std::uint64_t>(
            1000, 0, [](std::size_t, std::size_t, std::uint64_t&) {},
            [](std::uint64_t left, std::uint64_t right) { return left + right; },
            parakit::ExecutorConfig{.backend = parakit::Backend::one_tbb, .grain_size = 1})),
        std::runtime_error);
}
#endif

#ifdef PARAKIT_HAS_TBB
TEST(ExecutorTest, TbbReduceMatchesSequentialSum) {
    constexpr std::size_t count = 100000;

    const auto sum = parakit::parallel_reduce<std::uint64_t>(
        count, 0,
        [](std::size_t begin, std::size_t end, std::uint64_t& accumulator) {
            for (std::size_t index = begin; index < end; ++index) {
                accumulator += index;
            }
        },
        [](std::uint64_t left, std::uint64_t right) { return left + right; },
        parakit::ExecutorConfig{.backend = parakit::Backend::one_tbb, .grain_size = 1024});

    const std::uint64_t n = count - 1;
    EXPECT_EQ(sum, n * (n + 1) / 2);
}

TEST(ExecutorTest, TbbReducePropagatesBodyException) {
    EXPECT_THROW(
        (parakit::parallel_reduce<std::uint64_t>(
            1000, 0,
            [](std::size_t begin, std::size_t end, std::uint64_t&) {
                if (begin == 500) {
                    throw std::runtime_error("reduce body failed");
                }
                (void)end;
            },
            [](std::uint64_t left, std::uint64_t right) { return left + right; },
            parakit::ExecutorConfig{.backend = parakit::Backend::one_tbb, .grain_size = 1})),
        std::runtime_error);
}
#endif

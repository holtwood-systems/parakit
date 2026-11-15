#include <gtest/gtest.h>
#include <parakit/executor.h>

#include <atomic>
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

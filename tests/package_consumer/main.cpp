#include <parakit/executor.h>
#include <parakit/stage_pipeline.h>

#include <cstdint>
#include <iostream>
#include <optional>
#include <stop_token>

int main() {
    const auto sum = parakit::parallel_reduce<std::uint64_t>(
        1000, 0,
        [](std::size_t begin, std::size_t end, std::uint64_t& accumulator) {
            for (std::size_t index = begin; index < end; ++index) {
                accumulator += index;
            }
        },
        [](std::uint64_t left, std::uint64_t right) { return left + right; },
        parakit::ExecutorConfig{.backend = parakit::Backend::sequential, .grain_size = 64});

    parakit::StagePipeline<int> pipeline(
        {.queue_capacity = 4, .max_in_flight = 8},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            if (next == 4) {
                return std::nullopt;
            }
            return next++;
        },
        {{.workers = 2, .transform = [](int value, std::stop_token) { return value + 1; }}},
        [](int) {});

    const auto result = pipeline.run();
    if (!result.status) {
        std::cerr << result.status.message() << '\n';
        return 1;
    }
    std::cout << "sum=" << sum << " committed=" << result.metrics.committed_items << '\n';
    return 0;
}

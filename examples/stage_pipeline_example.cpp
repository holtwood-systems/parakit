#include <parakit/stage_pipeline.h>

#include <iostream>
#include <optional>
#include <stop_token>

int main() {
    parakit::StagePipeline<int> pipeline(
        {.queue_capacity = 8, .max_in_flight = 32},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            constexpr int count = 20;
            if (next == count) {
                return std::nullopt;
            }
            return next++;
        },
        {
            {.workers = 4, .transform = [](int value, std::stop_token) { return value * value; }},
            {.workers = 2, .transform = [](int value, std::stop_token) { return value + 1; }},
        },
        [](int value) { std::cout << value << '\n'; });

    const auto result = pipeline.run();
    if (!result.status) {
        std::cerr << "stage pipeline failed: " << result.status.message() << '\n';
        return 1;
    }

    std::cerr << "committed=" << result.metrics.committed_items
              << " transformed=" << result.metrics.transformed_items
              << " in_flight_high_water=" << result.metrics.in_flight_high_water
              << " reorder_high_water=" << result.metrics.reorder_high_water << '\n';
    return 0;
}

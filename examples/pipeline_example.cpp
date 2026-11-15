#include <parakit/pipeline.h>

#include <iostream>
#include <optional>
#include <stop_token>

int main() {
    parakit::Pipeline<int, int> pipeline(
        {.workers = 4, .queue_capacity = 16, .max_in_flight = 64},
        [next = 0](std::stop_token) mutable -> std::optional<int> {
            constexpr int count = 20;
            if (next == count) {
                return std::nullopt;
            }
            return next++;
        },
        [](int value, std::stop_token) { return value * value; },
        [](int value) { std::cout << value << '\n'; });

    const auto result = pipeline.run();
    if (!result.status) {
        std::cerr << "pipeline failed: " << result.status.message() << '\n';
        return 1;
    }

    std::cerr << "committed=" << result.metrics.committed_items
              << " in_flight_high_water=" << result.metrics.in_flight_high_water
              << " reorder_high_water=" << result.metrics.reorder_high_water << '\n';
    return 0;
}

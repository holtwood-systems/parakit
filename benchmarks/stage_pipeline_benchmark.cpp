#include <parakit/stage_pipeline.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stop_token>
#include <utility>
#include <vector>

namespace {

constexpr std::size_t kBatchSize = 65536;

auto make_batch(std::size_t count) -> std::vector<std::uint64_t> {
    std::vector<std::uint64_t> batch;
    batch.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        batch.push_back(static_cast<std::uint64_t>(index));
    }
    return batch;
}

auto run_once(std::size_t stage0_workers, std::size_t stage1_workers, std::size_t items) -> double {
    std::uint64_t checksum = 0;
    const auto start = std::chrono::steady_clock::now();

    parakit::StagePipeline<std::vector<std::uint64_t>> pipeline(
        {.queue_capacity = 64, .max_in_flight = 256},
        [next = std::uint64_t{0},
         items](std::stop_token) mutable -> std::optional<std::vector<std::uint64_t>> {
            if (next >= items) {
                return std::nullopt;
            }
            const auto remaining = items - next;
            const auto count = std::min(kBatchSize, remaining);
            next += count;
            return make_batch(count);
        },
        {
            {.workers = stage0_workers,
             .transform =
                 [](std::vector<std::uint64_t> batch, std::stop_token) {
                     for (auto& value : batch) {
                         for (int iteration = 0; iteration < 32; ++iteration) {
                             value = value * 6364136223846793005ULL + 1;
                         }
                     }
                     return batch;
                 }},
            {.workers = stage1_workers,
             .transform =
                 [](std::vector<std::uint64_t> batch, std::stop_token) {
                     for (auto& value : batch) {
                         value ^= value >> 17;
                         value *= 0x9e3779b97f4a7c15ULL;
                     }
                     return batch;
                 }},
        },
        [&checksum](std::vector<std::uint64_t> batch) {
            for (const auto value : batch) {
                checksum += value;
            }
        });

    const auto result = pipeline.run();
    if (!result.status) {
        std::cerr << "stage pipeline benchmark failed: " << result.status.message() << '\n';
        std::exit(1);
    }

    const auto end = std::chrono::steady_clock::now();
    const std::chrono::duration<double> elapsed = end - start;
    const double throughput = static_cast<double>(items) / elapsed.count();
    std::cout << "stage0=" << stage0_workers << " stage1=" << stage1_workers
              << " items/s=" << throughput << " in_flight=" << result.metrics.in_flight_high_water
              << " reorder=" << result.metrics.reorder_high_water << " checksum=" << checksum
              << '\n';
    return throughput;
}

}  // namespace

int main() {
    constexpr std::size_t items = 2'000'000;
    for (const auto [stage0, stage1] :
         {std::pair<std::size_t, std::size_t>{1, 1}, std::pair<std::size_t, std::size_t>{2, 2},
          std::pair<std::size_t, std::size_t>{4, 4}, std::pair<std::size_t, std::size_t>{2, 4}}) {
        (void)run_once(stage0, stage1, items);
    }
    return 0;
}

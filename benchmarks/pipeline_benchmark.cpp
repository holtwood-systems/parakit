#include <parakit/pipeline.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stop_token>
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

auto run_once(std::size_t workers, std::size_t items, std::atomic<std::uint64_t>& checksum)
    -> double {
    const auto start = std::chrono::steady_clock::now();

    parakit::Pipeline<std::vector<std::uint64_t>, std::vector<std::uint64_t>> pipeline(
        {.workers = workers, .queue_capacity = 64, .max_in_flight = 256},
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
        [](std::vector<std::uint64_t> batch, std::stop_token) {
            for (auto& value : batch) {
                for (int i = 0; i < 64; ++i) {
                    value = value * 6364136223846793005ULL + 1;
                }
            }
            return batch;
        },
        [&checksum](std::vector<std::uint64_t> batch) {
            std::uint64_t local = 0;
            for (const auto value : batch) {
                local += value;
            }
            checksum.fetch_add(local, std::memory_order_relaxed);
        });

    const auto result = pipeline.run();
    if (!result.status) {
        std::cerr << "benchmark pipeline failed: " << result.status.message() << '\n';
        std::exit(1);
    }

    const auto end = std::chrono::steady_clock::now();
    const std::chrono::duration<double> elapsed = end - start;
    return static_cast<double>(items) / elapsed.count();
}

}  // namespace

int main() {
    constexpr std::size_t items = 4'000'000;
    std::atomic<std::uint64_t> checksum{0};
    for (const std::size_t workers : {1u, 2u, 4u, 8u}) {
        const double throughput = run_once(workers, items, checksum);
        std::cout << "workers=" << workers << " throughput=" << throughput
                  << " items/s checksum=" << checksum.load(std::memory_order_relaxed) << '\n';
    }
    return 0;
}

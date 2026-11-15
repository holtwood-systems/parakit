#include <parakit/pipeline.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stop_token>
#include <vector>

namespace {

constexpr std::size_t kReadsPerBatch = 4096;
constexpr std::size_t kReadLength = 150;
constexpr std::size_t kTotalReads = 1'000'000;
constexpr std::size_t kByteBudget = 64 * 1024 * 1024;
constexpr std::size_t kMiB = 1024 * 1024;

struct ReadBatch {
    std::vector<std::uint32_t> lengths;
    std::vector<char> sequence;
    std::vector<char> quality;

    [[nodiscard]] auto peak_bytes() const -> std::size_t {
        return lengths.capacity() * sizeof(std::uint32_t) + sequence.capacity() +
               quality.capacity();
    }
};

struct ReadStats {
    std::uint64_t reads = 0;
    std::uint64_t bases = 0;
    std::uint64_t gc = 0;
    std::uint64_t quality_sum = 0;
};

auto make_batch(std::size_t count) -> ReadBatch {
    ReadBatch batch;
    batch.lengths.assign(count, static_cast<std::uint32_t>(kReadLength));

    const auto base_count = count * kReadLength;
    batch.sequence.resize(base_count);
    batch.quality.resize(base_count, 'I');

    constexpr char kAlphabet[] = {'A', 'C', 'G', 'T'};
    for (std::size_t index = 0; index < base_count; ++index) {
        batch.sequence[index] = kAlphabet[index % 4];
    }
    return batch;
}

auto run_once(std::size_t workers) -> double {
    const auto start = std::chrono::steady_clock::now();
    ReadStats total;

    parakit::Pipeline<ReadBatch, ReadStats> pipeline(
        {.workers = workers,
         .queue_capacity = 8,
         .max_in_flight = 64,
         .max_in_flight_bytes = kByteBudget},
        [next_read = std::size_t{0}](std::stop_token token) mutable -> std::optional<ReadBatch> {
            if (token.stop_requested() || next_read >= kTotalReads) {
                return std::nullopt;
            }
            const auto count = std::min(kReadsPerBatch, kTotalReads - next_read);
            next_read += count;
            return make_batch(count);
        },
        [](ReadBatch batch, std::stop_token) {
            ReadStats stats{
                .reads = batch.lengths.size(),
                .bases = batch.sequence.size(),
            };
            for (const char base : batch.sequence) {
                if (base == 'G' || base == 'C') {
                    ++stats.gc;
                }
            }
            for (const char quality : batch.quality) {
                stats.quality_sum += static_cast<std::uint64_t>(quality);
            }
            return stats;
        },
        [&total](ReadStats stats) {
            total.reads += stats.reads;
            total.bases += stats.bases;
            total.gc += stats.gc;
            total.quality_sum += stats.quality_sum;
        },
        [](const ReadBatch& batch) { return batch.peak_bytes(); });

    const auto result = pipeline.run();
    if (!result.status) {
        std::cerr << "read-batch pipeline failed: " << result.status.message() << '\n';
        std::exit(1);
    }
    if (total.reads != kTotalReads) {
        std::cerr << "read-batch pipeline lost reads: expected " << kTotalReads << ", got "
                  << total.reads << '\n';
        std::exit(1);
    }

    const auto end = std::chrono::steady_clock::now();
    const std::chrono::duration<double> elapsed = end - start;
    const auto bases = static_cast<double>(total.bases);
    const auto reads_per_second = static_cast<double>(total.reads) / elapsed.count();
    const auto bases_per_second = bases / elapsed.count();
    const auto mib_per_second = bases / static_cast<double>(kMiB) / elapsed.count();

    std::cout << "workers=" << workers << " reads/s=" << reads_per_second
              << " bases/s=" << bases_per_second << " MiB/s=" << mib_per_second
              << " in_flight_bytes_high_water=" << result.metrics.in_flight_bytes_high_water
              << " reorder_high_water=" << result.metrics.reorder_high_water << " gc=" << total.gc
              << " quality_sum=" << total.quality_sum << '\n';

    return reads_per_second;
}

}  // namespace

int main() {
    for (const std::size_t workers : {1u, 2u, 4u, 8u}) {
        run_once(workers);
    }
    return 0;
}

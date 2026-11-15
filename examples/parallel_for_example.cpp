#include <parakit/executor.h>

#include <atomic>
#include <cstdint>
#include <iostream>

int main() {
    constexpr std::size_t count = 10'000'000;
    std::atomic<std::uint64_t> sum{0};

    const parakit::ExecutorConfig config{
#ifdef PARAKIT_HAS_TBB
        .backend = parakit::Backend::one_tbb,
#else
        .backend = parakit::Backend::sequential,
#endif
        .grain_size = 4096,
    };

    parakit::parallel_for(
        count,
        [&sum](std::size_t begin, std::size_t end) {
            std::uint64_t local = 0;
            for (std::size_t index = begin; index < end; ++index) {
                local += index;
            }
            sum.fetch_add(local, std::memory_order_relaxed);
        },
        config);

    std::cout << "sum=" << sum.load(std::memory_order_relaxed) << '\n';
    return 0;
}

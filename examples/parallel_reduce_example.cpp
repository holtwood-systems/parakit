#include <parakit/executor.h>

#include <cstdint>
#include <iostream>

int main() {
    constexpr std::size_t count = 10'000'000;

    const parakit::ExecutorConfig config{
#ifdef PARAKIT_HAS_TBB
        .backend = parakit::Backend::one_tbb,
#else
        .backend = parakit::Backend::sequential,
#endif
        .grain_size = 4096,
    };

    const auto sum = parakit::parallel_reduce<std::uint64_t>(
        count, 0,
        [](std::size_t begin, std::size_t end, std::uint64_t& accumulator) {
            for (std::size_t index = begin; index < end; ++index) {
                accumulator += index;
            }
        },
        [](std::uint64_t left, std::uint64_t right) { return left + right; }, config);

    std::cout << "sum=" << sum << '\n';
    return 0;
}

#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include "backend.h"

namespace parakit::detail {

void parallel_for_tbb(std::size_t count, std::size_t grain_size, const RangeBody& body) {
    tbb::parallel_for(
        tbb::blocked_range<std::size_t>(0, count, grain_size),
        [&](const tbb::blocked_range<std::size_t>& range) { body(range.begin(), range.end()); });
}

}  // namespace parakit::detail

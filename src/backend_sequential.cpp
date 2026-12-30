#include <algorithm>

#include "backend.h"

namespace parakit::detail {

void parallel_for_sequential(std::size_t count, std::size_t grain_size, const RangeBody& body) {
    for (std::size_t begin = 0; begin < count;) {
        const auto end = begin + std::min(grain_size, count - begin);
        body(begin, end);
        begin = end;
    }
}

}  // namespace parakit::detail

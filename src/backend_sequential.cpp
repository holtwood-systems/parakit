#include <algorithm>

#include "backend.h"

namespace parakit::detail {

void parallel_for_sequential(std::size_t count, std::size_t grain_size, const RangeBody& body) {
    for (std::size_t begin = 0; begin < count; begin += grain_size) {
        body(begin, std::min(begin + grain_size, count));
    }
}

}  // namespace parakit::detail

#pragma once

#include <cstddef>
#include <functional>

namespace parakit::detail {

using RangeBody = std::function<void(std::size_t begin, std::size_t end)>;

void parallel_for_sequential(std::size_t count, std::size_t grain_size, const RangeBody& body);

#ifdef PARAKIT_HAS_TBB
void parallel_for_tbb(std::size_t count, std::size_t grain_size, const RangeBody& body);
#endif

}  // namespace parakit::detail

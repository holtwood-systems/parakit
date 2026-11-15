#pragma once

#include <cstddef>
#include <functional>

#include "parakit/config.h"

namespace parakit {

using RangeBody = std::function<void(std::size_t begin, std::size_t end)>;

/// Parallelize a half-open index range. The body receives a contiguous
/// subrange, not a single index, so callers can decide their own work unit.
///
/// The oneTBB backend is the production path. The Sequential backend exists
/// as a deterministic baseline and as a fallback when oneTBB is unavailable.
void parallel_for(std::size_t count, const RangeBody& body, const ExecutorConfig& config = {});

}  // namespace parakit

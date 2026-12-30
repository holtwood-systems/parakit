#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <stdexcept>
#include <utility>

#ifdef PARAKIT_HAS_TBB
#include <tbb/blocked_range.h>
#include <tbb/parallel_reduce.h>
#endif

#include "parakit/config.h"

namespace parakit {

using RangeBody = std::function<void(std::size_t begin, std::size_t end)>;

/// A per-range accumulator body for parallel_reduce. Each call receives a
/// contiguous subrange and an accumulator initialized from the identity value.
template <typename Value>
using ReduceBody = std::function<void(std::size_t begin, std::size_t end, Value& accumulator)>;

/// Combines two partial results. `left` precedes `right` in the sequential
/// backend; the parallel backend may combine in a different order.
template <typename Value>
using ReduceOp = std::function<Value(Value left, Value right)>;

/// Parallelize a half-open index range. The body receives a contiguous
/// subrange, not a single index, so callers can decide their own work unit.
///
/// The oneTBB backend is the production path. The Sequential backend exists
/// as a deterministic baseline and as a fallback when oneTBB is unavailable.
void parallel_for(std::size_t count, const RangeBody& body, const ExecutorConfig& config = {});

/// Reduce a half-open index range.
///
/// `init` must be the identity for `combine` (`combine(init, value) == value`
/// and `combine(value, init) == value`). The reduction operation must be
/// associative; oneTBB may combine partial results in a different order than
/// the sequential backend. `Value` must be copy constructible and assignable.
/// The body receives a copy of `init` and mutates it in place. Both body and
/// combine may run concurrently, so any captured mutable state must be
/// thread-safe.
template <typename Value>
auto parallel_reduce(std::size_t count, Value init, const ReduceBody<Value>& body,
                     const ReduceOp<Value>& combine, const ExecutorConfig& config = {}) -> Value {
    validate(config);
    if (!body || !combine) {
        throw std::invalid_argument("parallel_reduce callables must not be empty");
    }
    if (count == 0) {
        return init;
    }

    switch (config.backend) {
        case Backend::sequential: {
            Value result = init;
            bool first = true;
            for (std::size_t begin = 0; begin < count;) {
                const auto end = begin + std::min(config.grain_size, count - begin);
                Value partial = init;
                body(begin, end, partial);
                if (first) {
                    result = std::move(partial);
                    first = false;
                } else {
                    result = combine(std::move(result), std::move(partial));
                }
                begin = end;
            }
            return result;
        }
        case Backend::one_tbb:
#ifdef PARAKIT_HAS_TBB
            return tbb::parallel_reduce(
                tbb::blocked_range<std::size_t>(0, count, config.grain_size), init,
                [&body](const tbb::blocked_range<std::size_t>& range, Value local) {
                    body(range.begin(), range.end(), local);
                    return local;
                },
                [&combine](Value left, Value right) {
                    return combine(std::move(left), std::move(right));
                });
#else
            throw std::runtime_error("parakit was built without the oneTBB backend");
#endif
    }

    throw std::logic_error("unknown parallel backend");
}

}  // namespace parakit

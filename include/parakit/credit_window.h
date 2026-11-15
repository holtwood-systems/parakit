#pragma once

#include <algorithm>
#include <cassert>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <stdexcept>
#include <stop_token>

namespace parakit {

/// Bounds weighted in-flight work.
///
/// A weight may be an item count, a byte estimate, or any other resource unit.
/// The window is not a general-purpose allocator: callers must release exactly
/// the same weight they acquired.
class CreditWindow {
   public:
    explicit CreditWindow(std::size_t max_credits) : max_credits_(max_credits) {
        if (max_credits_ == 0) {
            throw std::invalid_argument("CreditWindow max_credits must be greater than zero");
        }
    }

    [[nodiscard]] auto acquire(std::stop_token stop = {}) -> bool {
        return acquire(1, stop);
    }

    /// Blocks until `weight` credits fit. Throws if a single acquisition can
    /// never fit, rather than waiting forever.
    [[nodiscard]] auto acquire(std::size_t weight, std::stop_token stop = {}) -> bool {
        if (weight == 0) {
            return !stop.stop_requested();
        }
        if (weight > max_credits_) {
            throw std::invalid_argument("CreditWindow weight exceeds max_credits");
        }

        std::unique_lock lock(mutex_);
        condition_.wait(lock, stop,
                        [&] { return stop.stop_requested() || used_ <= max_credits_ - weight; });
        if (stop.stop_requested()) {
            return false;
        }
        used_ += weight;
        high_water_ = std::max(high_water_, used_);
        return true;
    }

    void release() {
        release(1);
    }

    void release(std::size_t weight) {
        if (weight == 0) {
            return;
        }
        {
            const std::lock_guard lock(mutex_);
            assert(weight <= used_);
            used_ -= weight;
        }
        // Releasing a large weight can admit several smaller waiters.
        condition_.notify_all();
    }

    [[nodiscard]] auto in_flight() const -> std::size_t {
        const std::lock_guard lock(mutex_);
        return used_;
    }

    [[nodiscard]] auto high_water() const -> std::size_t {
        const std::lock_guard lock(mutex_);
        return high_water_;
    }

    [[nodiscard]] auto max_credits() const noexcept -> std::size_t {
        return max_credits_;
    }

   private:
    std::size_t max_credits_;
    std::size_t used_ = 0;
    std::size_t high_water_ = 0;
    mutable std::mutex mutex_;
    std::condition_variable_any condition_;
};

}  // namespace parakit

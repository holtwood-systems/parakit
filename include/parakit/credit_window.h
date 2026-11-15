#pragma once

#include <algorithm>
#include <cassert>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <stop_token>

namespace parakit {

/// Bounds the total number of items that may be in queues, workers, and the
/// reorder window at once. A source acquires one credit before submitting an
/// item; the ordered sink releases it after committing that item.
class CreditWindow {
   public:
    explicit CreditWindow(std::size_t max_credits) : max_credits_(max_credits) {
        assert(max_credits_ > 0);
    }

    [[nodiscard]] auto acquire(std::stop_token stop = {}) -> bool {
        std::unique_lock lock(mutex_);
        condition_.wait(lock, stop, [&] { return stop.stop_requested() || used_ < max_credits_; });
        if (stop.stop_requested()) {
            return false;
        }
        ++used_;
        high_water_ = std::max(high_water_, used_);
        return true;
    }

    void release() {
        {
            const std::lock_guard lock(mutex_);
            assert(used_ > 0);
            --used_;
        }
        condition_.notify_one();
    }

    [[nodiscard]] auto in_flight() const -> std::size_t {
        const std::lock_guard lock(mutex_);
        return used_;
    }

    [[nodiscard]] auto high_water() const -> std::size_t {
        const std::lock_guard lock(mutex_);
        return high_water_;
    }

   private:
    std::size_t max_credits_;
    std::size_t used_ = 0;
    std::size_t high_water_ = 0;
    mutable std::mutex mutex_;
    std::condition_variable_any condition_;
};

}  // namespace parakit

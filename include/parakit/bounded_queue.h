#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <utility>

namespace parakit {

struct QueueStats {
    std::uint64_t pushes = 0;
    std::uint64_t pops = 0;
    std::uint64_t push_waits = 0;
    std::uint64_t pop_waits = 0;
    std::size_t high_water = 0;
};

/// A bounded multi-producer, multi-consumer queue.
///
/// The queue is intentionally built from `std::mutex` and
/// `std::condition_variable_any`. For the coarse-grained batches this library
/// targets, a lock-free queue would add correctness risk without a measured
/// throughput benefit.
template <typename T>
class BoundedQueue {
   public:
    explicit BoundedQueue(std::size_t capacity) : capacity_(capacity) {
        if (capacity_ == 0) {
            throw std::invalid_argument("BoundedQueue capacity must be greater than zero");
        }
    }

    BoundedQueue(const BoundedQueue&) = delete;
    BoundedQueue& operator=(const BoundedQueue&) = delete;
    BoundedQueue(BoundedQueue&&) = delete;
    BoundedQueue& operator=(BoundedQueue&&) = delete;

    /// Blocks until the item is enqueued. Returns false when the queue is
    /// closed or the stop token is requested.
    [[nodiscard]] auto push(T item, std::stop_token stop = {}) -> bool {
        std::unique_lock lock(mutex_);
        if (closed_) {
            return false;
        }
        if (!stop.stop_requested() && storage_.size() >= capacity_) {
            counters_.push_waits.fetch_add(1, std::memory_order_relaxed);
        }
        condition_not_full_.wait(lock, stop, [&] {
            return stop.stop_requested() || closed_ || storage_.size() < capacity_;
        });
        if (stop.stop_requested() || closed_) {
            return false;
        }

        storage_.push_back(std::move(item));
        counters_.pushes.fetch_add(1, std::memory_order_relaxed);
        const auto occupancy = storage_.size();
        auto high_water = counters_.high_water.load(std::memory_order_relaxed);
        while (occupancy > high_water && !counters_.high_water.compare_exchange_weak(
                                             high_water, occupancy, std::memory_order_relaxed)) {
        }

        lock.unlock();
        condition_not_empty_.notify_one();
        return true;
    }

    /// Blocks until an item is available. Returns nullopt when the queue is
    /// closed and drained, or when the stop token is requested.
    [[nodiscard]] auto pop(std::stop_token stop = {}) -> std::optional<T> {
        std::unique_lock lock(mutex_);
        if (!stop.stop_requested() && !closed_ && storage_.empty()) {
            counters_.pop_waits.fetch_add(1, std::memory_order_relaxed);
        }
        condition_not_empty_.wait(
            lock, stop, [&] { return stop.stop_requested() || closed_ || !storage_.empty(); });
        if (stop.stop_requested() || storage_.empty()) {
            return std::nullopt;
        }

        T item = std::move(storage_.front());
        storage_.pop_front();
        counters_.pops.fetch_add(1, std::memory_order_relaxed);
        lock.unlock();
        condition_not_full_.notify_one();
        return item;
    }

    /// Signal end of production. Consumers without a requested stop token drain
    /// remaining items and then see nullopt. Producers blocked on a full queue
    /// wake and return false.
    void close() {
        {
            const std::lock_guard lock(mutex_);
            closed_ = true;
        }
        condition_not_empty_.notify_all();
        condition_not_full_.notify_all();
    }

    [[nodiscard]] auto stats() const -> QueueStats {
        return {
            .pushes = counters_.pushes.load(std::memory_order_relaxed),
            .pops = counters_.pops.load(std::memory_order_relaxed),
            .push_waits = counters_.push_waits.load(std::memory_order_relaxed),
            .pop_waits = counters_.pop_waits.load(std::memory_order_relaxed),
            .high_water = counters_.high_water.load(std::memory_order_relaxed),
        };
    }

   private:
    std::size_t capacity_;
    std::deque<T> storage_;
    mutable std::mutex mutex_;
    std::condition_variable_any condition_not_empty_;
    std::condition_variable_any condition_not_full_;
    bool closed_ = false;

    struct Counters {
        std::atomic<std::uint64_t> pushes{0};
        std::atomic<std::uint64_t> pops{0};
        std::atomic<std::uint64_t> push_waits{0};
        std::atomic<std::uint64_t> pop_waits{0};
        std::atomic<std::size_t> high_water{0};
    };
    Counters counters_;
};

}  // namespace parakit

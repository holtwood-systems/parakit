#pragma once

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <utility>

#include "parakit/bounded_queue.h"
#include "parakit/credit_window.h"

namespace parakit::detail {

template <typename T>
struct WorkItem {
    std::uint64_t sequence;
    std::size_t byte_weight;
    T value;
};

class CreditGuard {
   public:
    explicit CreditGuard(CreditWindow& items, CreditWindow* bytes = nullptr,
                         std::size_t byte_weight = 0)
        : items_(items), bytes_(bytes), byte_weight_(byte_weight) {}

    CreditGuard(const CreditGuard&) = delete;
    CreditGuard& operator=(const CreditGuard&) = delete;

    ~CreditGuard() {
        release();
    }

    void transfer() noexcept {
        active_ = false;
    }

    void attach_bytes(CreditWindow& bytes, std::size_t byte_weight) {
        assert(active_);
        assert(bytes_ == nullptr);
        bytes_ = &bytes;
        byte_weight_ = byte_weight;
    }

   private:
    void release() noexcept {
        if (!active_) {
            return;
        }
        active_ = false;
        items_.release();
        if (bytes_ != nullptr) {
            bytes_->release(byte_weight_);
        }
    }

    CreditWindow& items_;
    CreditWindow* bytes_ = nullptr;
    std::size_t byte_weight_ = 0;
    bool active_ = true;
};

/// Runs the ordered sink for one output queue. The queue must already be
/// closed by the upstream producer(s); this function drains it and commits
/// in sequence order.
template <typename T, typename RecordError>
void run_ordered_sink(BoundedQueue<WorkItem<T>>& output_queue, const std::function<void(T)>& sink,
                      CreditWindow& item_credits, CreditWindow* byte_window, std::stop_token stop,
                      std::atomic<std::uint64_t>& source_items,
                      std::atomic<std::uint64_t>& committed_items,
                      std::atomic<std::size_t>& reorder_high_water, std::atomic<bool>& failed,
                      RecordError&& record_error) {
    struct Pending {
        std::size_t byte_weight;
        T value;
    };

    std::map<std::uint64_t, Pending> reorder;
    std::uint64_t next_sequence = 0;

    auto release_reorder = [&] {
        for (auto& [sequence, pending] : reorder) {
            (void)sequence;
            CreditGuard guard(item_credits, byte_window, pending.byte_weight);
        }
        reorder.clear();
    };

    try {
        auto commit = [&](std::uint64_t sequence, T&& value) {
            if (sequence != next_sequence) {
                throw std::logic_error("ordered sink received a non-sequential commit");
            }
            sink(std::move(value));
            ++next_sequence;
            committed_items.fetch_add(1, std::memory_order_relaxed);
        };

        auto drain_reorder = [&] {
            while (true) {
                auto it = reorder.find(next_sequence);
                if (it == reorder.end()) {
                    break;
                }
                auto pending = std::move(it->second);
                reorder.erase(it);
                CreditGuard guard(item_credits, byte_window, pending.byte_weight);
                commit(next_sequence, std::move(pending.value));
            }
        };

        while (auto item = output_queue.pop(stop)) {
            CreditGuard guard(item_credits, byte_window, item->byte_weight);
            if (item->sequence < next_sequence) {
                throw std::logic_error("ordered sink received a duplicate sequence");
            }
            if (item->sequence == next_sequence) {
                commit(item->sequence, std::move(item->value));
                drain_reorder();
            } else {
                const auto [it, inserted] = reorder.emplace(
                    item->sequence, Pending{item->byte_weight, std::move(item->value)});
                (void)it;
                if (!inserted) {
                    throw std::logic_error("ordered sink received a duplicate pending sequence");
                }
                guard.transfer();
                const auto size = reorder.size();
                auto high_water = reorder_high_water.load(std::memory_order_relaxed);
                while (size > high_water && !reorder_high_water.compare_exchange_weak(
                                                high_water, size, std::memory_order_relaxed)) {
                }
            }
        }

        if (!failed.load(std::memory_order_acquire) && !stop.stop_requested()) {
            if (!reorder.empty()) {
                throw std::logic_error("pipeline ended with a gap in the sequence");
            }
            if (next_sequence != source_items.load(std::memory_order_acquire)) {
                throw std::logic_error("pipeline committed fewer items than produced");
            }
        }
    } catch (...) {
        release_reorder();
        record_error(std::current_exception());
    }

    release_reorder();
}

}  // namespace parakit::detail

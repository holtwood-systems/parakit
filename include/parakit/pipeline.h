#pragma once

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

#include "parakit/bounded_queue.h"
#include "parakit/config.h"
#include "parakit/credit_window.h"
#include "parakit/metrics.h"

namespace parakit {
namespace detail {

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

}  // namespace detail

/// A single-stage ordered pipeline:
///
///     Source -> bounded input queue -> Transform x N
///            -> bounded output queue -> ordered Sink
///
/// `Input` and `Output` are intentionally allowed to be move-only. Use a
/// batch as the item type rather than a single record; the callable boundary
/// is type-erased once per item, and batching keeps that cost amortized.
///
/// If `max_in_flight_bytes` is enabled, the byte-cost callback must return an
/// upper bound for the item's peak memory across the input queue, transform,
/// output queue, and reorder window. The source-local item is deliberately
/// outside the budget; that is the one item the source itself already owns.
template <typename Input, typename Output>
class Pipeline {
   public:
    using Source = std::function<std::optional<Input>(std::stop_token)>;
    using Transform = std::function<Output(Input, std::stop_token)>;
    using Sink = std::function<void(Output)>;
    using ByteCost = std::function<std::size_t(const Input&)>;

    Pipeline(PipelineConfig config, Source source, Transform transform, Sink sink,
             ByteCost byte_cost = {})
        : config_(config),
          source_(std::move(source)),
          transform_(std::move(transform)),
          sink_(std::move(sink)),
          byte_cost_(std::move(byte_cost)) {
        validate(config_);
        if (!source_ || !transform_ || !sink_) {
            throw std::invalid_argument("Pipeline callables must not be empty");
        }
        if (config_.max_in_flight_bytes > 0 && !byte_cost_) {
            throw std::invalid_argument("Pipeline byte budget requires a byte-cost callback");
        }
    }

    Pipeline(const Pipeline&) = delete;
    Pipeline& operator=(const Pipeline&) = delete;
    Pipeline(Pipeline&&) = default;
    Pipeline& operator=(Pipeline&&) = default;

    /// Run one pipeline instance. A second concurrent call on the same object
    /// is unsupported.
    [[nodiscard]] auto run(std::stop_token external_stop = {}) -> PipelineResult {
        if (external_stop.stop_requested()) {
            return {Status::cancelled("cancelled before start"), {}};
        }

        std::stop_source internal_stop;
        std::stop_callback external_callback(external_stop, [&] { internal_stop.request_stop(); });
        const auto stop = internal_stop.get_token();

        BoundedQueue<detail::WorkItem<Input>> input_queue(config_.queue_capacity);
        BoundedQueue<detail::WorkItem<Output>> output_queue(config_.queue_capacity);
        CreditWindow item_credits(config_.max_in_flight);

        std::unique_ptr<CreditWindow> byte_credits;
        CreditWindow* byte_window = nullptr;
        if (config_.max_in_flight_bytes > 0) {
            byte_credits = std::make_unique<CreditWindow>(config_.max_in_flight_bytes);
            byte_window = byte_credits.get();
        }

        std::mutex error_mutex;
        std::exception_ptr first_error;
        std::atomic<bool> failed{false};

        auto record_error = [&](std::exception_ptr error) {
            {
                const std::lock_guard lock(error_mutex);
                if (!first_error) {
                    first_error = std::move(error);
                }
            }
            failed.store(true, std::memory_order_release);
            internal_stop.request_stop();
        };

        std::atomic<std::uint64_t> source_items{0};
        std::atomic<std::uint64_t> transformed_items{0};
        std::atomic<std::uint64_t> committed_items{0};
        std::atomic<std::size_t> reorder_high_water{0};

        std::vector<std::thread> workers;
        workers.reserve(config_.workers);
        std::thread sink_thread;

        try {
            for (std::size_t i = 0; i < config_.workers; ++i) {
                workers.emplace_back([&] {
                    try {
                        while (auto item = input_queue.pop(stop)) {
                            detail::CreditGuard guard(item_credits, byte_window, item->byte_weight);
                            if (stop.stop_requested()) {
                                break;
                            }
                            auto output = transform_(std::move(item->value), stop);
                            transformed_items.fetch_add(1, std::memory_order_relaxed);
                            if (stop.stop_requested()) {
                                break;
                            }
                            if (!output_queue.push(
                                    detail::WorkItem<Output>{
                                        item->sequence,
                                        item->byte_weight,
                                        std::move(output),
                                    },
                                    stop)) {
                                break;
                            }
                            guard.transfer();
                        }
                    } catch (...) {
                        record_error(std::current_exception());
                    }
                });
            }

            sink_thread = std::thread([&] {
                struct Pending {
                    std::size_t byte_weight;
                    Output value;
                };

                std::map<std::uint64_t, Pending> reorder;
                std::uint64_t next_sequence = 0;

                auto release_reorder = [&] {
                    for (auto& [sequence, pending] : reorder) {
                        (void)sequence;
                        detail::CreditGuard guard(item_credits, byte_window, pending.byte_weight);
                    }
                    reorder.clear();
                };

                try {
                    auto commit = [&](std::uint64_t sequence, Output&& value) {
                        if (sequence != next_sequence) {
                            throw std::logic_error("ordered sink received a non-sequential commit");
                        }
                        sink_(std::move(value));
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
                            detail::CreditGuard guard(item_credits, byte_window,
                                                      pending.byte_weight);
                            commit(next_sequence, std::move(pending.value));
                        }
                    };

                    while (auto item = output_queue.pop(stop)) {
                        detail::CreditGuard guard(item_credits, byte_window, item->byte_weight);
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
                                throw std::logic_error(
                                    "ordered sink received a duplicate pending sequence");
                            }
                            guard.transfer();
                            const auto size = reorder.size();
                            auto high_water = reorder_high_water.load(std::memory_order_relaxed);
                            while (size > high_water &&
                                   !reorder_high_water.compare_exchange_weak(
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
            });
        } catch (...) {
            internal_stop.request_stop();
            input_queue.close();
            output_queue.close();
            for (auto& worker : workers) {
                if (worker.joinable()) {
                    worker.join();
                }
            }
            if (sink_thread.joinable()) {
                sink_thread.join();
            }
            return {Status::error("failed to start pipeline threads"), {}};
        }

        std::uint64_t sequence = 0;
        try {
            while (!stop.stop_requested()) {
                if (!item_credits.acquire(1, stop)) {
                    break;
                }
                detail::CreditGuard guard(item_credits);

                auto input = source_(stop);
                if (!input) {
                    break;
                }

                std::size_t byte_weight = 0;
                if (byte_window != nullptr) {
                    byte_weight = byte_cost_(*input);
                    if (!byte_window->acquire(byte_weight, stop)) {
                        break;
                    }
                    guard.attach_bytes(*byte_window, byte_weight);
                }

                if (!input_queue.push(
                        detail::WorkItem<Input>{sequence, byte_weight, std::move(*input)}, stop)) {
                    break;
                }

                guard.transfer();
                ++sequence;
                source_items.fetch_add(1, std::memory_order_relaxed);
            }
        } catch (...) {
            record_error(std::current_exception());
        }

        input_queue.close();
        for (auto& worker : workers) {
            worker.join();
        }
        output_queue.close();
        sink_thread.join();

        // Release credits for items that were never committed. This keeps the
        // credit windows meaningful for diagnostics after early cancellation.
        auto release_remaining = [&](auto& queue) {
            while (auto item = queue.pop()) {
                item_credits.release();
                if (byte_window != nullptr) {
                    byte_window->release(item->byte_weight);
                }
            }
        };
        release_remaining(input_queue);
        release_remaining(output_queue);

        std::exception_ptr error;
        {
            const std::lock_guard lock(error_mutex);
            error = first_error;
        }

        PipelineMetrics metrics{
            .source_items = source_items.load(std::memory_order_relaxed),
            .transformed_items = transformed_items.load(std::memory_order_relaxed),
            .committed_items = committed_items.load(std::memory_order_relaxed),
            .in_flight_high_water = item_credits.high_water(),
            .in_flight_bytes_high_water =
                byte_credits ? byte_credits->high_water() : std::size_t{0},
            .reorder_high_water = reorder_high_water.load(std::memory_order_relaxed),
            .input_queue = input_queue.stats(),
            .output_queue = output_queue.stats(),
        };

        if (error) {
            try {
                std::rethrow_exception(error);
            } catch (const std::exception& exception) {
                return {Status::error(exception.what()), metrics};
            } catch (...) {
                return {Status::error("unknown exception"), metrics};
            }
        }
        if (stop.stop_requested()) {
            return {Status::cancelled(), metrics};
        }
        return {Status::ok(), metrics};
    }

   private:
    PipelineConfig config_;
    Source source_;
    Transform transform_;
    Sink sink_;
    ByteCost byte_cost_;
};

}  // namespace parakit

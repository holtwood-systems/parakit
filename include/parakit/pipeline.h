#pragma once

#include <atomic>
#include <cstdint>
#include <exception>
#include <functional>
#include <map>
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
    T value;
};

class CreditGuard {
   public:
    explicit CreditGuard(CreditWindow& credits) : credits_(credits) {}

    CreditGuard(const CreditGuard&) = delete;
    CreditGuard& operator=(const CreditGuard&) = delete;

    ~CreditGuard() {
        if (active_) {
            credits_.release();
        }
    }

    void transfer() noexcept {
        active_ = false;
    }

   private:
    CreditWindow& credits_;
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
template <typename Input, typename Output>
class Pipeline {
   public:
    using Source = std::function<std::optional<Input>(std::stop_token)>;
    using Transform = std::function<Output(Input, std::stop_token)>;
    using Sink = std::function<void(Output)>;

    Pipeline(PipelineConfig config, Source source, Transform transform, Sink sink)
        : config_(config),
          source_(std::move(source)),
          transform_(std::move(transform)),
          sink_(std::move(sink)) {
        validate(config_);
        if (!source_ || !transform_ || !sink_) {
            throw std::invalid_argument("Pipeline callables must not be empty");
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
        CreditWindow credits(config_.max_in_flight);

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
                            detail::CreditGuard guard(credits);
                            if (stop.stop_requested()) {
                                break;
                            }
                            auto output = transform_(std::move(item->value), stop);
                            transformed_items.fetch_add(1, std::memory_order_relaxed);
                            if (stop.stop_requested()) {
                                break;
                            }
                            if (!output_queue.push(
                                    detail::WorkItem<Output>{item->sequence, std::move(output)},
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
                std::map<std::uint64_t, Output> reorder;
                std::uint64_t next_sequence = 0;

                auto release_reorder = [&] {
                    for (auto& [sequence, value] : reorder) {
                        (void)sequence;
                        (void)value;
                        credits.release();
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
                            auto value = std::move(it->second);
                            reorder.erase(it);
                            detail::CreditGuard guard(credits);
                            commit(next_sequence, std::move(value));
                        }
                    };

                    while (auto item = output_queue.pop(stop)) {
                        detail::CreditGuard guard(credits);
                        if (item->sequence < next_sequence) {
                            throw std::logic_error("ordered sink received a duplicate sequence");
                        }
                        if (item->sequence == next_sequence) {
                            commit(item->sequence, std::move(item->value));
                            drain_reorder();
                        } else {
                            const auto [it, inserted] =
                                reorder.emplace(item->sequence, std::move(item->value));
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
                if (!credits.acquire(stop)) {
                    break;
                }
                detail::CreditGuard guard(credits);

                auto input = source_(stop);
                if (!input) {
                    break;
                }
                if (!input_queue.push(detail::WorkItem<Input>{sequence, std::move(*input)}, stop)) {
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
        // credit window meaningful for diagnostics after early cancellation.
        while (auto item = input_queue.pop()) {
            (void)item;
            credits.release();
        }
        while (auto item = output_queue.pop()) {
            (void)item;
            credits.release();
        }

        std::exception_ptr error;
        {
            const std::lock_guard lock(error_mutex);
            error = first_error;
        }

        PipelineMetrics metrics{
            .source_items = source_items.load(std::memory_order_relaxed),
            .transformed_items = transformed_items.load(std::memory_order_relaxed),
            .committed_items = committed_items.load(std::memory_order_relaxed),
            .in_flight_high_water = credits.high_water(),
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
};

}  // namespace parakit

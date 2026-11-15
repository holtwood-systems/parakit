#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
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
#include "parakit/detail/pipeline_common.h"
#include "parakit/metrics.h"

namespace parakit {

/// A linear, same-type ordered pipeline:
///
///     Source -> Stage 0 x N0 -> Stage 1 x N1 -> ... -> ordered Sink
///
/// Every boundary is a bounded queue. All stages share one item credit window
/// and one optional byte credit window, so `max_in_flight` and
/// `max_in_flight_bytes` bound the complete multi-stage pipeline rather than
/// one queue at a time. Only the final output is reordered; intermediate queue
/// order is intentionally irrelevant because each item carries its source
/// sequence.
///
/// This is deliberately not a DAG or a heterogeneous task graph. If a stage
/// needs a different item type, compose separate pipelines or use the
/// single-stage `Pipeline<Input, Output>` instead.
template <typename T>
class StagePipeline {
   public:
    struct Stage {
        std::size_t workers = 1;
        std::function<T(T, std::stop_token)> transform;
    };

    using Source = std::function<std::optional<T>(std::stop_token)>;
    using Sink = std::function<void(T)>;
    using ByteCost = std::function<std::size_t(const T&)>;

    StagePipeline(StagePipelineConfig config, Source source, std::vector<Stage> stages, Sink sink,
                  ByteCost byte_cost = {})
        : config_(config),
          source_(std::move(source)),
          stages_(std::move(stages)),
          sink_(std::move(sink)),
          byte_cost_(std::move(byte_cost)) {
        validate(config_);
        if (!source_ || !sink_) {
            throw std::invalid_argument("StagePipeline source and sink must not be empty");
        }
        if (stages_.empty()) {
            throw std::invalid_argument("StagePipeline requires at least one stage");
        }
        for (const auto& stage : stages_) {
            if (stage.workers == 0) {
                throw std::invalid_argument(
                    "StagePipeline stage workers must be greater than zero");
            }
            if (!stage.transform) {
                throw std::invalid_argument("StagePipeline stage transform must not be empty");
            }
        }
        if (config_.max_in_flight_bytes > 0 && !byte_cost_) {
            throw std::invalid_argument("StagePipeline byte budget requires a byte-cost callback");
        }
    }

    StagePipeline(const StagePipeline&) = delete;
    StagePipeline& operator=(const StagePipeline&) = delete;
    StagePipeline(StagePipeline&&) = default;
    StagePipeline& operator=(StagePipeline&&) = default;

    /// Run one pipeline instance. A second concurrent call on the same object
    /// is unsupported.
    [[nodiscard]] auto run(std::stop_token external_stop = {}) -> PipelineResult {
        if (external_stop.stop_requested()) {
            return {Status::cancelled("cancelled before start"), {}};
        }

        std::stop_source internal_stop;
        std::stop_callback external_callback(external_stop, [&] { internal_stop.request_stop(); });
        const auto stop = internal_stop.get_token();

        std::deque<BoundedQueue<detail::WorkItem<T>>> queues;
        for (std::size_t index = 0; index <= stages_.size(); ++index) {
            queues.emplace_back(config_.queue_capacity);
        }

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

        auto release_remaining = [&](auto& queue) {
            while (auto item = queue.pop()) {
                if (byte_window != nullptr) {
                    byte_window->release(item->byte_weight);
                }
                item_credits.release();
            }
        };

        auto close_all_queues = [&] {
            for (auto& queue : queues) {
                queue.close();
            }
        };

        std::atomic<std::uint64_t> source_items{0};
        std::atomic<std::uint64_t> transformed_items{0};
        std::atomic<std::uint64_t> committed_items{0};
        std::atomic<std::size_t> reorder_high_water{0};

        std::vector<std::vector<std::thread>> stage_threads(stages_.size());
        std::thread sink_thread;

        try {
            sink_thread = std::thread([&] {
                detail::run_ordered_sink(queues.back(), sink_, item_credits, byte_window, stop,
                                         source_items, committed_items, reorder_high_water, failed,
                                         record_error);
            });

            for (std::size_t stage_index = 0; stage_index < stages_.size(); ++stage_index) {
                stage_threads[stage_index].reserve(stages_[stage_index].workers);
                for (std::size_t worker_index = 0; worker_index < stages_[stage_index].workers;
                     ++worker_index) {
                    stage_threads[stage_index].emplace_back([&, stage_index] {
                        auto& input_queue = queues[stage_index];
                        auto& output_queue = queues[stage_index + 1];
                        const auto& transform = stages_[stage_index].transform;

                        try {
                            while (auto item = input_queue.pop(stop)) {
                                detail::CreditGuard guard(item_credits, byte_window,
                                                          item->byte_weight);
                                if (stop.stop_requested()) {
                                    break;
                                }

                                auto output = transform(std::move(item->value), stop);
                                transformed_items.fetch_add(1, std::memory_order_relaxed);
                                if (stop.stop_requested()) {
                                    break;
                                }

                                if (!output_queue.push(
                                        detail::WorkItem<T>{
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
            }
        } catch (...) {
            internal_stop.request_stop();
            close_all_queues();
            for (auto& threads : stage_threads) {
                for (auto& thread : threads) {
                    if (thread.joinable()) {
                        thread.join();
                    }
                }
            }
            if (sink_thread.joinable()) {
                sink_thread.join();
            }
            for (auto& queue : queues) {
                release_remaining(queue);
            }
            return {Status::error("failed to start stage pipeline threads"), {}};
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

                if (!queues.front().push(
                        detail::WorkItem<T>{sequence, byte_weight, std::move(*input)}, stop)) {
                    break;
                }

                guard.transfer();
                ++sequence;
                source_items.fetch_add(1, std::memory_order_relaxed);
            }
        } catch (...) {
            record_error(std::current_exception());
        }

        queues.front().close();
        for (std::size_t stage_index = 0; stage_index < stages_.size(); ++stage_index) {
            for (auto& thread : stage_threads[stage_index]) {
                thread.join();
            }
            queues[stage_index + 1].close();
        }
        sink_thread.join();

        // Release credits for items left in any queue after cancellation or an
        // error. All producers and consumers have been joined at this point.
        for (auto& queue : queues) {
            release_remaining(queue);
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
            .in_flight_high_water = item_credits.high_water(),
            .in_flight_bytes_high_water =
                byte_credits ? byte_credits->high_water() : std::size_t{0},
            .reorder_high_water = reorder_high_water.load(std::memory_order_relaxed),
            .input_queue = queues.front().stats(),
            .output_queue = queues.back().stats(),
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
    StagePipelineConfig config_;
    Source source_;
    std::vector<Stage> stages_;
    Sink sink_;
    ByteCost byte_cost_;
};

}  // namespace parakit

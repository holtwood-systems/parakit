#pragma once

#include <cstddef>
#include <stdexcept>

namespace parakit {

enum class Backend {
    sequential,
    one_tbb,
};

struct ExecutorConfig {
    Backend backend = Backend::sequential;
    std::size_t grain_size = 1;
};

struct PipelineConfig {
    std::size_t workers = 1;
    std::size_t queue_capacity = 64;
    std::size_t max_in_flight = 256;
    /// 0 disables the byte budget. When enabled, Pipeline requires a byte-cost
    /// callback that returns an upper bound for the item's peak memory.
    std::size_t max_in_flight_bytes = 0;
};

/// Shared bounds for StagePipeline. Worker counts belong to each Stage rather
/// than to this config, so there is no global worker field to misread.
struct StagePipelineConfig {
    std::size_t queue_capacity = 64;
    std::size_t max_in_flight = 256;
    /// 0 disables the byte budget.
    std::size_t max_in_flight_bytes = 0;
};

inline void validate(const ExecutorConfig& config) {
    if (config.grain_size == 0) {
        throw std::invalid_argument("ExecutorConfig::grain_size must be greater than zero");
    }
}

inline void validate(const PipelineConfig& config) {
    if (config.workers == 0) {
        throw std::invalid_argument("PipelineConfig::workers must be greater than zero");
    }
    if (config.queue_capacity == 0) {
        throw std::invalid_argument("PipelineConfig::queue_capacity must be greater than zero");
    }
    if (config.max_in_flight == 0) {
        throw std::invalid_argument("PipelineConfig::max_in_flight must be greater than zero");
    }
}

inline void validate(const StagePipelineConfig& config) {
    if (config.queue_capacity == 0) {
        throw std::invalid_argument(
            "StagePipelineConfig::queue_capacity must be greater than zero");
    }
    if (config.max_in_flight == 0) {
        throw std::invalid_argument("StagePipelineConfig::max_in_flight must be greater than zero");
    }
}

}  // namespace parakit

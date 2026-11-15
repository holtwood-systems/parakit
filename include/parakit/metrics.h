#pragma once

#include <cstddef>
#include <cstdint>

#include "parakit/bounded_queue.h"
#include "parakit/status.h"

namespace parakit {

struct PipelineMetrics {
    std::uint64_t source_items = 0;
    /// For StagePipeline this is the sum of successful transform calls across
    /// all stages; for Pipeline it is the single transform's call count.
    std::uint64_t transformed_items = 0;
    std::uint64_t committed_items = 0;
    std::size_t in_flight_high_water = 0;
    std::size_t in_flight_bytes_high_water = 0;
    std::size_t reorder_high_water = 0;
    /// For StagePipeline these are the source-facing and sink-facing queues;
    /// intermediate queues are not exposed individually.
    QueueStats input_queue;
    QueueStats output_queue;
};

struct PipelineResult {
    Status status;
    PipelineMetrics metrics;
};

}  // namespace parakit

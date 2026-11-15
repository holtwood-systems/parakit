#include "parakit/executor.h"

#include <stdexcept>

#include "backend.h"

namespace parakit {

void parallel_for(std::size_t count, const RangeBody& body, const ExecutorConfig& config) {
    validate(config);
    if (!body) {
        throw std::invalid_argument("parallel_for body must not be empty");
    }
    if (count == 0) {
        return;
    }

    switch (config.backend) {
        case Backend::sequential:
            detail::parallel_for_sequential(count, config.grain_size, body);
            return;
        case Backend::one_tbb:
#ifdef PARAKIT_HAS_TBB
            detail::parallel_for_tbb(count, config.grain_size, body);
            return;
#else
            throw std::runtime_error("parakit was built without the oneTBB backend");
#endif
    }

    throw std::logic_error("unknown parallel backend");
}

}  // namespace parakit

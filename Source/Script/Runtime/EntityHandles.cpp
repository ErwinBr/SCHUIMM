#include "Script/Runtime/EntityHandles.h"

#include <atomic>
#include <cstdint>

namespace schuimm::script {

ObjectRef allocateEntityHandle() noexcept
{
    // Starts at 1: 0 is the null handle.
    static std::atomic<std::uint64_t> next{1};
    return ObjectRef{next.fetch_add(1, std::memory_order_relaxed)};
}

} // namespace schuimm::script

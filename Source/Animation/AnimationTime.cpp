#include "Animation/AnimationTime.h"

#include <cmath>

namespace schuimm::animation {

std::uint64_t animationFlicks(double seconds) noexcept
{
    if (!std::isfinite(seconds) || seconds <= 0.0) return 0;
    if (seconds >= maxAdvanceSeconds) return maxAdvanceFlicks;
    // At most 7.056e14: exact in a double's 53-bit mantissa, and far inside 64 bits.
    return static_cast<std::uint64_t>(std::llround(seconds * static_cast<double>(flicksPerSecond)));
}

} // namespace schuimm::animation

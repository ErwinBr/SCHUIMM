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

namespace schuimm::animation {

std::optional<std::uint32_t> playbackSpeedUnits(double speed) noexcept
{
    if (!std::isfinite(speed) || speed < minPlaybackSpeed || speed > maxPlaybackSpeed) return std::nullopt;
    // speed * 2^20 <= 1.048576e9: exact enough in a double, and llround cannot overflow.
    const auto units = static_cast<std::uint32_t>(std::llround(speed * static_cast<double>(playbackSpeedOne)));
    if (!isPlaybackSpeed(units)) return std::nullopt;
    return units;
}

} // namespace schuimm::animation

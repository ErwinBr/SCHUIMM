#pragma once

// Easing curves: map normalized progress t in [0, 1] to eased progress in [0, 1]. Each curve
// starts exactly at 0, ends exactly at 1, is continuous and increases monotonically (no
// overshoot). Used by timed operations (scripted camera movement and zoom, animated entity
// properties) on the elapsed fraction of their duration, never on frame counts.

#include <cmath>
#include <cstdint>

namespace schuimm {

enum class Easing : std::uint8_t {
    Linear,    // t
    EaseIn,    // t^2
    EaseOut,   // 1 - (1 - t)^2
    EaseInOut, // 2 t^2 below 0.5, 1 - 2 (1 - t)^2 from 0.5
};

inline constexpr std::uint8_t easingCount = 4;

[[nodiscard]] constexpr bool validEasing(std::uint8_t value) noexcept { return value < easingCount; }

// The eased progress. t is clamped to [0, 1]; a non-finite t counts as 0.
[[nodiscard]] inline double ease(Easing easing, double t) noexcept
{
    if (!(t > 0.0)) return 0.0; // Also NaN.
    if (!(t < 1.0)) return 1.0;
    const double u = 1.0 - t;
    switch (easing) {
    case Easing::Linear: return t;
    case Easing::EaseIn: return t * t;
    case Easing::EaseOut: return 1.0 - u * u;
    case Easing::EaseInOut: return t < 0.5 ? 2.0 * t * t : 1.0 - 2.0 * u * u;
    }
    return t;
}

// The eased progress of an operation at this elapsed time: exactly 1 once the time is up.
[[nodiscard]] inline double easedProgress(Easing easing, double elapsed, double duration) noexcept
{
    if (!(elapsed < duration)) return 1.0;
    return ease(easing, elapsed / duration);
}

// The value at this eased progress, in double precision; exactly the destination at the end
// (never an overshoot from rounding).
[[nodiscard]] inline double interpolate(double start, double destination, double progress) noexcept
{
    if (progress >= 1.0) return destination;
    return start + (destination - start) * progress;
}

[[nodiscard]] inline float interpolate(float start, float destination, double progress) noexcept
{
    if (progress >= 1.0) return destination;
    return static_cast<float>(interpolate(static_cast<double>(start), static_cast<double>(destination), progress));
}

} // namespace schuimm

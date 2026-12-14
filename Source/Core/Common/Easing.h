#pragma once

// Easing curves: map normalized progress t in [0, 1] to eased progress in [0, 1]. Each curve
// starts exactly at 0, ends exactly at 1, is continuous and increases monotonically (no
// overshoot). Used by timed operations (scripted camera movement and zoom, animated entity
// properties) on the elapsed fraction of their duration, never on frame counts.
//
// Every build computes the same bits (snapshots check restored values against them, and a save
// moves between platforms): each product that meets a sum is an explicit std::fma, a single
// correctly rounded operation on every compiler and processor, so no floating-point contraction
// is left to the compiler. Colour channels are interpolated in integers.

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
    case Easing::EaseOut: return std::fma(-u, u, 1.0);
    case Easing::EaseInOut: return t < 0.5 ? (2.0 * t) * t : std::fma(-2.0 * u, u, 1.0); // 2t and 2u are exact.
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
    return std::fma(destination - start, progress, start);
}

[[nodiscard]] inline float interpolate(float start, float destination, double progress) noexcept
{
    if (progress >= 1.0) return destination;
    return static_cast<float>(interpolate(static_cast<double>(start), static_cast<double>(destination), progress));
}

// One 8-bit colour channel at this eased progress, in integers: the progress as a 32-bit
// fraction P = floor(progress * 2^32) (exact: a power-of-two scale), then from + d * P / 2^32
// rounded to the nearest step, halves away from the start, with d = to - from. Rising and falling
// channels round alike; exactly `to` at the end, `from` at the start.
[[nodiscard]] inline std::uint8_t interpolateChannel(std::uint8_t from, std::uint8_t to, double progress) noexcept
{
    if (progress >= 1.0) return to;
    if (!(progress > 0.0)) return from; // Also NaN.
    const auto fraction = static_cast<std::uint64_t>(std::ldexp(progress, 32)); // < 2^32: truncation is the floor.
    const bool rising = to >= from;
    const std::uint64_t distance = rising ? to - from : from - to; // At most 255.
    const auto steps = static_cast<int>((distance * fraction + (std::uint64_t{1} << 31)) >> 32);
    return static_cast<std::uint8_t>(rising ? from + steps : from - steps);
}

} // namespace schuimm

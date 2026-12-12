#pragma once

// Animation time. Engine time (double seconds, as Application and ScriptHost pass it) is converted
// once per update to whole *flicks*: 1/705 600 000 of a second. A flick divides a second evenly
// for every common rate (24, 25, 30, 48, 50, 60, 72, 90, 100, 120, 144, 240 Hz, among others), so
// updates at those rates convert exactly and nothing accumulates.
//
// Playback positions are measured in the same unit per authored timeline frame: a position p is
// p / timelineUnitsPerFrame timeline frames into a clip. Advancing a clip of `fps` frames per
// second by d flicks adds exactly d * fps units, whatever the FPS, so exposure boundaries
// (k * timelineUnitsPerFrame) are exact integers and the fractional frame is never lost.
//
// Rounding: animationFlicks() rounds each update's seconds to the nearest flick, once. The error
// is at most half a flick (about 0.709 ns) per update and zero for the rates above. It can only
// add up over updates whose deltas are not whole flicks: in the worst case, 1000 irregular
// updates a second for an hour (3.6 million updates), at most 3.6e6 x 0.709 ns = about 2.55 ms,
// far below one frame at any FPS, and in practice the errors of irregular deltas largely cancel.
// Positions themselves are never rounded: a timeline frame starts at exactly
// k * timelineUnitsPerFrame for every FPS, so exposure boundaries are exact integers.
// Not every FPS divides the flick rate (13 does not), so the *time* of a boundary may fall between
// two flicks; the boundary is then crossed at the first update that reaches it, exactly as
// position arithmetic says. Documentation/Architecture/Animation.md.

#include <cstdint>
#include <optional>

namespace schuimm::animation {

inline constexpr std::uint64_t flicksPerSecond = 705'600'000;
// Units of playback position per authored timeline frame (see above).
inline constexpr std::uint64_t timelineUnitsPerFrame = flicksPerSecond;

// The longest interval one update can carry; longer ones count as this much (Application
// already clamps frame deltas to 0.25 s). 7.056e14 flicks.
inline constexpr double maxAdvanceSeconds = 1e6;
inline constexpr std::uint64_t maxAdvanceFlicks = 1'000'000 * flicksPerSecond;

// Playback speed (AnimationPlayer::setSpeed): a multiplier of a clip's authored rate, held as an
// unsigned fixed-point number with 20 fraction bits (1.0 is 2^20), so a script's speed is exact to
// 2^-20 (about 9.5e-7) and every advance is integer arithmetic. Valid speeds are 0.001 to 1000
// (2^20 / 1000 rounded, to 1000 * 2^20 < 2^31); zero, negatives and non-finite values are not
// speeds (pausing is pause()). Documentation/Architecture/Animation.md, "Playback speed".
inline constexpr unsigned playbackSpeedFractionBits = 20;
inline constexpr std::uint32_t playbackSpeedOne = std::uint32_t{1} << playbackSpeedFractionBits;
inline constexpr double minPlaybackSpeed = 0.001;
inline constexpr double maxPlaybackSpeed = 1000.0;
inline constexpr std::uint32_t minPlaybackSpeedUnits = 1049;          // round(0.001 * 2^20)
inline constexpr std::uint32_t maxPlaybackSpeedUnits = 1'048'576'000; // 1000 * 2^20

// A script speed in fixed-point units, rounded to the nearest; nullopt unless finite and within
// [minPlaybackSpeed, maxPlaybackSpeed].
[[nodiscard]] std::optional<std::uint32_t> playbackSpeedUnits(double speed) noexcept;
// Fixed-point units as a number (exact: every unit count is a double).
[[nodiscard]] constexpr double playbackSpeedValue(std::uint32_t units) noexcept
{
    return static_cast<double>(units) / static_cast<double>(playbackSpeedOne);
}
[[nodiscard]] constexpr bool isPlaybackSpeed(std::uint32_t units) noexcept
{
    return units >= minPlaybackSpeedUnits && units <= maxPlaybackSpeedUnits;
}

// `seconds` in whole flicks, rounded to the nearest. Negative and non-finite values count as 0,
// values over maxAdvanceSeconds as maxAdvanceSeconds.
[[nodiscard]] std::uint64_t animationFlicks(double seconds) noexcept;

} // namespace schuimm::animation

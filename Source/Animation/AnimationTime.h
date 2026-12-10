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
// is at most half a flick (0.71 ns) per update and zero for the rates above; at 1000 irregular
// updates a second it stays below a millisecond per hour. Documentation/Architecture/Animation.md.

#include <cstdint>

namespace schuimm::animation {

inline constexpr std::uint64_t flicksPerSecond = 705'600'000;
// Units of playback position per authored timeline frame (see above).
inline constexpr std::uint64_t timelineUnitsPerFrame = flicksPerSecond;

// The longest interval one update can carry; longer ones count as this much (Application
// already clamps frame deltas to 0.25 s). 7.056e14 flicks.
inline constexpr double maxAdvanceSeconds = 1e6;
inline constexpr std::uint64_t maxAdvanceFlicks = 1'000'000 * flicksPerSecond;

// `seconds` in whole flicks, rounded to the nearest. Negative and non-finite values count as 0,
// values over maxAdvanceSeconds as maxAdvanceSeconds.
[[nodiscard]] std::uint64_t animationFlicks(double seconds) noexcept;

} // namespace schuimm::animation

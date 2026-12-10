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

#pragma once

// Animation events (Animation.md, "Animation events"): named moments a designer marks on a clip's
// timeline, in sprite clips (*.anim.json) and keyframe clips (*.clip.json) alike:
//
//   "events": [ { "frame": 3, "event": "footstep" }, { "frame": 9, "event": "footstep" } ]
//
// An event at timeline frame f happens when playback reaches f: when the position moves from
// before f * timelineUnitsPerFrame to it or past it (forEachCrossedEvent, AnimationPlayer.h).
// Frame 0 happens when a playback starts and, on a looping clip, at every wrap. A non-looping
// clip may also mark its end (frame == length), which happens when it finishes; a looping clip's
// end is the same moment as its frame 0 and cannot be marked.

#include <cstddef>
#include <cstdint>
#include <string>

namespace schuimm::animation {

struct ClipEvent {
    std::uint32_t frame = 0; // Timeline frame: below the length, or the end of a non-looping clip.
    std::string name;        // An identifier, at most maxClipEventNameBytes long.

    friend bool operator==(const ClipEvent&, const ClipEvent&) = default;
};

inline constexpr std::size_t maxClipEvents = 1024;        // Per clip.
inline constexpr std::size_t maxClipEventNameBytes = 64;
// The most occurrences one channel reports in one advance; any beyond are dropped (and counted),
// although the timeline advances fully. Reached only by extreme speeds on very short clips.
inline constexpr std::size_t maxEventsPerAdvance = 1024;

} // namespace schuimm::animation

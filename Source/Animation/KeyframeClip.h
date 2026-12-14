#pragma once

// Keyframe clips (*.clip.json): reusable animations of rig nodes. A clip has its own frame rate,
// a length in timeline frames and a loop flag, like a sprite clip (AnimationResource.h), and
// plays with the same exact timing (AnimationTime.h). Instead of frames it has tracks: each
// track animates one property of one node, named by the node's name, with keyframes.
//
// Sampling a track at a (fractional) timeline position:
//   * before the first keyframe: the first keyframe's value; after the last: the last value;
//   * between two keyframes: the interpolation of the *earlier* keyframe (the outgoing segment)
//     decides: step keeps its value until the next keyframe, linear and the easings
//     (Core/Common/Easing.h) blend towards the next value by the elapsed fraction of the
//     segment, measured on the exact fractional position;
//   * a keyframe may sit on the clip's end (frame == length); a looping clip never blends from
//     its last keyframe back to its first (no implicit wrap): author a closing keyframe;
//   * a property without a track is not controlled by the clip at all.
// Discrete properties (Rig.h) step only. Rotation is never wrapped: 0 -> 720 is two turns.
//
// A clip names nodes; binding it to a rig (Pose.h) resolves the names to node indices once and
// rejects a clip that names a node the rig does not have. Documentation/Architecture/Rigs.md.
//
// The game build can also compile a clip into a binary (*.clipb, KeyframeClipBinary.h) that
// decodes into the same KeyframeClip; binding is the same either way.

#include "Animation/ClipEvent.h"
#include "Animation/Rig.h"
#include "Animation/Sprite.h"
#include "Resource/AssetPath.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace schuimm::animation {

inline constexpr int keyframeClipVersion = 1;
inline constexpr std::size_t maxClipTracks = 4096;
inline constexpr std::size_t maxClipKeyframes = 65536; // All tracks together.

enum class Interpolation : std::uint8_t {
    Step,
    Linear,
    EaseIn,
    EaseOut,
    EaseInOut,
};

[[nodiscard]] const char* interpolationName(Interpolation interpolation) noexcept;

// A keyframe value; which members are used depends on the track's property:
//   Sprite: integer (index into KeyframeClip::sprites, -1 for none); Position, Scale: vector;
//   Rotation, Opacity: scalar; Tint: tint; Visible, FlipX, FlipY: integer 0 or 1;
//   DrawOrder: integer.
struct KeyValue {
    Vec2 vector{};
    float scalar = 0.0f;
    TintColor tint = whiteTintColor;
    std::int32_t integer = 0;

    friend bool operator==(const KeyValue&, const KeyValue&) = default;
};

struct Keyframe {
    std::uint32_t frame = 0; // Timeline frame, 0 to the clip's length; increasing within a track.
    Interpolation interpolation = Interpolation::Step; // Of the segment to the next keyframe.
    KeyValue value;

    friend bool operator==(const Keyframe&, const Keyframe&) = default;
};

struct Track {
    std::string node;
    NodeProperty property = NodeProperty::Position;
    std::vector<Keyframe> keyframes; // At least one.

    friend bool operator==(const Track&, const Track&) = default;
};

struct KeyframeClip {
    std::uint32_t fps = 0;    // In [minClipFps, maxClipFps].
    std::uint32_t length = 0; // Timeline frames, 1 to maxClipLength.
    bool loop = false;
    // In file order; at most one per (node, property).
    std::vector<Track> tracks;
    // The sprites sprite keyframes show, without repeats.
    std::vector<SpriteDefinition> sprites;
    std::vector<AssetPath> spriteSheets; // The sheets it references, sorted, without repeats.
    std::vector<AssetPath> images;       // Images it names directly, sorted, without repeats.
    std::vector<ClipEvent> events;       // By frame (ClipEvent.h); same frames in file order.

    friend bool operator==(const KeyframeClip&, const KeyframeClip&) = default;
};

// The value of `track` at playback position `position` (AnimationPlayer units: 1/
// timelineUnitsPerFrame timeline frame). Sprite values come back as KeyframeClip::sprites indices.
[[nodiscard]] KeyValue sampleTrack(const Track& track, std::uint64_t position) noexcept;

} // namespace schuimm::animation

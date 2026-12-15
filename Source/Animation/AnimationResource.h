#pragma once

// Immutable, reusable frame animations: an animation resource (*.anim.json) holds named clips,
// each a timeline of sprites at an authored frame rate. Independent of actors, rooms, scripts and
// the GPU: a sprite names its image by asset path, and loading a resource needs no graphics
// context.
//
// A clip's timeline is measured in whole *timeline frames* at the clip's `fps`. Each frame of the
// clip shows one sprite (SpriteDefinition: image, source rectangle, pivot) for `hold` timeline
// frames, its exposure; a clip's length is the sum of its holds. Sprites from spritesheets and
// sprites written directly in a frame are the same type, so playback and rendering never tell
// them apart.

#include "Animation/ClipEvent.h"
#include "Animation/Sprite.h"
#include "Resource/AssetPath.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::animation {

inline constexpr int animationResourceVersion = 1;
inline constexpr std::size_t maxFramesPerClip = 1024;
inline constexpr std::size_t maxAnimationClips = 65536;
// The spritesheets, and the images, one animation resource reads (AnimationResource::spriteSheets
// and ::images).
inline constexpr std::size_t maxReferencedPaths = 65536;
inline constexpr int minClipFps = 1;
inline constexpr int maxClipFps = 240;
// The longest clip, in timeline frames (about 12 hours at 24 FPS). With maxClipFps this keeps all
// playback arithmetic far below 2^63 (AnimationPlayer).
inline constexpr std::uint32_t maxClipLength = 1u << 20;

struct AnimationFrame {
    SpriteDefinition sprite;
    std::uint32_t hold = 1; // Timeline frames, at least 1.

    friend bool operator==(const AnimationFrame&, const AnimationFrame&) = default;
};

struct AnimationClip {
    std::string name;
    std::uint32_t fps = 0; // In [minClipFps, maxClipFps].
    bool loop = false;
    std::vector<AnimationFrame> frames; // At least one.
    std::uint32_t length = 0;           // Timeline frames: the sum of the holds.
    std::vector<std::uint32_t> frameStarts; // frameStarts[i]: timeline frame at which frame i begins.
    std::vector<ClipEvent> events;          // By frame (ClipEvent.h); same frames in file order.

    // The frame shown at timeline frame `frame` (the last frame from `length` on).
    [[nodiscard]] std::size_t frameAt(std::uint64_t frame) const noexcept;

    friend bool operator==(const AnimationClip&, const AnimationClip&) = default;
};

struct AnimationResource {
    std::vector<AnimationClip> clips;      // Sorted by name; names are unique.
    std::vector<AssetPath> spriteSheets;   // The sheets it references, sorted, without repeats.
    std::vector<AssetPath> images;         // Images its frames name directly, sorted, without repeats.

    [[nodiscard]] std::optional<std::size_t> findClip(std::string_view name) const noexcept;

    friend bool operator==(const AnimationResource&, const AnimationResource&) = default;
};

struct BoundClip; // Pose.h: a keyframe clip bound to a rig.

// What a player plays: a clip of a shared animation resource (sprite frames), or a keyframe clip
// bound to a rig (Pose.h). Holding it keeps the clip alive however long it is played, even if
// the resource is unloaded from its cache meanwhile. AnimationPlayer needs only the timing (fps,
// length, loop), which both kinds have.
class AnimationClipRef {
public:
    AnimationClipRef() = default;
    // nullopt if `resource` is null or has no clip `name`.
    [[nodiscard]] static std::optional<AnimationClipRef> find(std::shared_ptr<const AnimationResource> resource,
                                                              std::string_view name);
    // A keyframe clip bound to a rig; invalid if `clip` is null.
    [[nodiscard]] static AnimationClipRef keyframes(std::shared_ptr<const BoundClip> clip);

    [[nodiscard]] bool isValid() const noexcept { return resource_ != nullptr || keyframes_ != nullptr; }
    [[nodiscard]] bool isKeyframes() const noexcept { return keyframes_ != nullptr; }
    // A sprite clip. Requires isValid() and !isKeyframes().
    [[nodiscard]] const AnimationClip& clip() const noexcept { return resource_->clips[index_]; }
    [[nodiscard]] const std::shared_ptr<const AnimationResource>& resource() const noexcept { return resource_; }
    [[nodiscard]] std::size_t index() const noexcept { return index_; }
    // A keyframe clip. Requires isKeyframes().
    [[nodiscard]] const BoundClip& bound() const noexcept { return *keyframes_; }

    // Timing of either kind. Require isValid().
    [[nodiscard]] std::uint32_t fps() const noexcept { return fps_; }
    [[nodiscard]] std::uint32_t length() const noexcept { return length_; }
    [[nodiscard]] bool loop() const noexcept { return loop_; }
    // The clip's events (ClipEvent.h), by frame; empty for an invalid reference.
    [[nodiscard]] std::span<const ClipEvent> events() const noexcept
    {
        return events_ != nullptr ? std::span<const ClipEvent>(*events_) : std::span<const ClipEvent>();
    }

    // The same clip of the same resource object, or the same bound keyframe clip.
    friend bool operator==(const AnimationClipRef& a, const AnimationClipRef& b) noexcept
    {
        return a.resource_ == b.resource_ && a.index_ == b.index_ && a.keyframes_ == b.keyframes_;
    }

private:
    std::shared_ptr<const AnimationResource> resource_;
    std::size_t index_ = 0;
    std::shared_ptr<const BoundClip> keyframes_;
    std::uint32_t fps_ = 0;
    std::uint32_t length_ = 0;
    bool loop_ = false;
    const std::vector<ClipEvent>* events_ = nullptr; // Owned by the clip the members above keep alive.
};

} // namespace schuimm::animation

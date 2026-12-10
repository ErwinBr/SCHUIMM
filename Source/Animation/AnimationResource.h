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

#include "Animation/Sprite.h"
#include "Resource/AssetPath.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::animation {

inline constexpr int animationResourceVersion = 1;
inline constexpr std::size_t maxFramesPerClip = 1024;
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

    // The frame shown at timeline frame `frame` (the last frame from `length` on).
    [[nodiscard]] std::size_t frameAt(std::uint64_t frame) const noexcept;

    friend bool operator==(const AnimationClip&, const AnimationClip&) = default;
};

struct AnimationResource {
    std::vector<AnimationClip> clips;      // Sorted by name; names are unique.
    std::vector<AssetPath> spriteSheets;   // The sheets it references, sorted, without repeats.

    [[nodiscard]] std::optional<std::size_t> findClip(std::string_view name) const noexcept;

    friend bool operator==(const AnimationResource&, const AnimationResource&) = default;
};

// A clip of a shared resource. Holding the resource keeps the clip alive however long it is
// played, even if the resource is unloaded from its cache meanwhile.
class AnimationClipRef {
public:
    AnimationClipRef() = default;
    // nullopt if `resource` is null or has no clip `name`.
    [[nodiscard]] static std::optional<AnimationClipRef> find(std::shared_ptr<const AnimationResource> resource,
                                                              std::string_view name);

    [[nodiscard]] bool isValid() const noexcept { return resource_ != nullptr; }
    // Requires isValid().
    [[nodiscard]] const AnimationClip& clip() const noexcept { return resource_->clips[index_]; }
    [[nodiscard]] const std::shared_ptr<const AnimationResource>& resource() const noexcept { return resource_; }
    [[nodiscard]] std::size_t index() const noexcept { return index_; }

    // The same clip of the same resource object.
    friend bool operator==(const AnimationClipRef& a, const AnimationClipRef& b) noexcept
    {
        return a.resource_ == b.resource_ && a.index_ == b.index_;
    }

private:
    AnimationClipRef(std::shared_ptr<const AnimationResource> resource, std::size_t index)
        : resource_(std::move(resource))
        , index_(index)
    {
    }

    std::shared_ptr<const AnimationResource> resource_;
    std::size_t index_ = 0;
};

} // namespace schuimm::animation

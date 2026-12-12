#include "Animation/AnimationResource.h"

#include "Animation/Pose.h"

#include <algorithm>

namespace schuimm::animation {

std::size_t AnimationClip::frameAt(std::uint64_t frame) const noexcept
{
    // frameStarts[0] == 0, so upper_bound never returns begin().
    const auto next = std::upper_bound(frameStarts.begin(), frameStarts.end(), frame,
                                       [](std::uint64_t value, std::uint32_t start) { return value < start; });
    return static_cast<std::size_t>(next - frameStarts.begin()) - 1;
}

std::optional<std::size_t> AnimationResource::findClip(std::string_view name) const noexcept
{
    const auto found = std::lower_bound(clips.begin(), clips.end(), name,
                                        [](const AnimationClip& clip, std::string_view n) { return clip.name < n; });
    if (found == clips.end() || found->name != name) return std::nullopt;
    return static_cast<std::size_t>(found - clips.begin());
}

std::optional<AnimationClipRef> AnimationClipRef::find(std::shared_ptr<const AnimationResource> resource,
                                                       std::string_view name)
{
    if (!resource) return std::nullopt;
    const auto index = resource->findClip(name);
    if (!index) return std::nullopt;
    AnimationClipRef ref;
    const AnimationClip& clip = resource->clips[*index];
    ref.fps_ = clip.fps;
    ref.length_ = clip.length;
    ref.loop_ = clip.loop;
    ref.events_ = &clip.events;
    ref.resource_ = std::move(resource);
    ref.index_ = *index;
    return ref;
}

AnimationClipRef AnimationClipRef::keyframes(std::shared_ptr<const BoundClip> clip)
{
    AnimationClipRef ref;
    if (!clip || !clip->clip) return ref;
    ref.fps_ = clip->clip->fps;
    ref.length_ = clip->clip->length;
    ref.loop_ = clip->clip->loop;
    ref.events_ = &clip->clip->events;
    ref.keyframes_ = std::move(clip);
    return ref;
}

} // namespace schuimm::animation

#include "Animation/KeyframeClip.h"

#include "Animation/AnimationTime.h"
#include "Core/Common/Easing.h"

#include <algorithm>

namespace schuimm::animation {

namespace {

float blend(float from, float to, double t) noexcept
{
    return static_cast<float>(static_cast<double>(from) + (static_cast<double>(to) - static_cast<double>(from)) * t);
}

} // namespace

const char* interpolationName(Interpolation interpolation) noexcept
{
    switch (interpolation) {
    case Interpolation::Step: return "step";
    case Interpolation::Linear: return "linear";
    case Interpolation::EaseIn: return "ease_in";
    case Interpolation::EaseOut: return "ease_out";
    case Interpolation::EaseInOut: return "ease_in_out";
    }
    return "unknown";
}

KeyValue sampleTrack(const Track& track, std::uint64_t position) noexcept
{
    const auto& keys = track.keyframes;
    if (keys.empty()) return {};
    // The first keyframe after the position; the one before it is in effect.
    const auto next = std::upper_bound(keys.begin(), keys.end(), position, [](std::uint64_t p, const Keyframe& key) {
        return p < static_cast<std::uint64_t>(key.frame) * timelineUnitsPerFrame;
    });
    if (next == keys.begin()) return keys.front().value; // Before the first keyframe.
    const Keyframe& from = *(next - 1);
    if (next == keys.end() || from.interpolation == Interpolation::Step) return from.value;
    const Keyframe& to = *next;
    // Exact integers (frames <= 2^20, units per frame < 2^30); only the fraction is a double.
    const std::uint64_t start = static_cast<std::uint64_t>(from.frame) * timelineUnitsPerFrame;
    const std::uint64_t span = static_cast<std::uint64_t>(to.frame - from.frame) * timelineUnitsPerFrame;
    const double fraction = static_cast<double>(position - start) / static_cast<double>(span);
    Easing easing = Easing::Linear;
    switch (from.interpolation) {
    case Interpolation::EaseIn: easing = Easing::EaseIn; break;
    case Interpolation::EaseOut: easing = Easing::EaseOut; break;
    case Interpolation::EaseInOut: easing = Easing::EaseInOut; break;
    default: break;
    }
    const double t = ease(easing, fraction);
    KeyValue value = from.value;
    value.vector = {blend(from.value.vector.x, to.value.vector.x, t), blend(from.value.vector.y, to.value.vector.y, t)};
    value.scalar = blend(from.value.scalar, to.value.scalar, t);
    for (std::size_t i = 0; i < value.tint.size(); ++i) value.tint[i] = blend(from.value.tint[i], to.value.tint[i], t);
    return value;
}

} // namespace schuimm::animation

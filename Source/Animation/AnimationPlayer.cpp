#include "Animation/AnimationPlayer.h"

#include <algorithm>

namespace schuimm::animation {

const char* playbackStatusName(PlaybackStatus status) noexcept
{
    switch (status) {
    case PlaybackStatus::Stopped: return "stopped";
    case PlaybackStatus::Playing: return "playing";
    case PlaybackStatus::Paused: return "paused";
    case PlaybackStatus::Finished: return "finished";
    }
    return "unknown";
}

bool AnimationPlayer::play(AnimationClipRef clip)
{
    if (!clip.isValid()) {
        if (clip_.isValid() || status_ != PlaybackStatus::Stopped) ++generation_;
        clip_ = AnimationClipRef();
        position_ = 0;
        status_ = PlaybackStatus::Stopped;
        return false;
    }
    if (clip == clip_ && (status_ == PlaybackStatus::Playing || status_ == PlaybackStatus::Paused)) return false;
    clip_ = std::move(clip);
    position_ = 0;
    status_ = PlaybackStatus::Playing;
    ++generation_;
    return true;
}

void AnimationPlayer::restart() noexcept
{
    if (!clip_.isValid()) return;
    position_ = 0;
    status_ = PlaybackStatus::Playing;
    ++generation_;
}

void AnimationPlayer::stop() noexcept
{
    if (status_ != PlaybackStatus::Stopped) ++generation_;
    position_ = 0;
    status_ = PlaybackStatus::Stopped;
}

void AnimationPlayer::pause() noexcept
{
    if (status_ == PlaybackStatus::Playing) status_ = PlaybackStatus::Paused;
}

void AnimationPlayer::resume() noexcept
{
    if (status_ == PlaybackStatus::Paused) status_ = PlaybackStatus::Playing;
}

bool AnimationPlayer::fits(const AnimationClipRef& clip, const State& state) noexcept
{
    if (state.hasClip != clip.isValid()) return false;
    if (state.status > PlaybackStatus::Finished) return false;
    if (!clip.isValid()) return state.status == PlaybackStatus::Stopped && state.position == 0;
    const AnimationClip& resolved = clip.clip();
    const std::uint64_t end = static_cast<std::uint64_t>(resolved.length) * timelineUnitsPerFrame;
    switch (state.status) {
    case PlaybackStatus::Stopped: return state.position == 0;
    case PlaybackStatus::Finished: return !resolved.loop && state.position == end;
    case PlaybackStatus::Playing:
    case PlaybackStatus::Paused: return state.position < end;
    }
    return false;
}

bool AnimationPlayer::restoreState(AnimationClipRef clip, const State& state) noexcept
{
    if (!fits(clip, state)) return false;
    clip_ = std::move(clip);
    status_ = state.status;
    position_ = state.position;
    generation_ = state.generation;
    return true;
}

AdvanceResult AnimationPlayer::advance(std::uint64_t flicks) noexcept
{
    if (status_ != PlaybackStatus::Playing || flicks == 0) return {};
    const AnimationClip& clip = clip_.clip();
    // length <= 2^20 and timelineUnitsPerFrame < 2^30: end < 2^50. flicks <= 7.056e14 < 2^50 and
    // fps <= 240 < 2^8: delta < 2^58. position_ <= end. No sum or product below can overflow.
    const std::uint64_t end = static_cast<std::uint64_t>(clip.length) * timelineUnitsPerFrame;
    const std::uint64_t delta = std::min(flicks, maxAdvanceFlicks) * clip.fps;
    if (clip.loop) {
        position_ = (position_ + delta % end) % end;
        return {};
    }
    if (delta >= end - position_) {
        position_ = end;
        status_ = PlaybackStatus::Finished;
        return {true};
    }
    position_ += delta;
    return {};
}

} // namespace schuimm::animation

#include "Animation/AnimationPlayer.h"

#include "Core/Common/WideMath.h"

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
        remainder_ = 0;
        startPending_ = false;
        status_ = PlaybackStatus::Stopped;
        return false;
    }
    if (clip == clip_ && (status_ == PlaybackStatus::Playing || status_ == PlaybackStatus::Paused)) return false;
    clip_ = std::move(clip);
    position_ = 0;
    remainder_ = 0;
    startPending_ = true;
    status_ = PlaybackStatus::Playing;
    ++generation_;
    return true;
}

void AnimationPlayer::restart() noexcept
{
    if (!clip_.isValid()) return;
    position_ = 0;
    remainder_ = 0;
    startPending_ = true;
    status_ = PlaybackStatus::Playing;
    ++generation_;
}

void AnimationPlayer::stop() noexcept
{
    if (status_ != PlaybackStatus::Stopped) ++generation_;
    position_ = 0;
    remainder_ = 0;
    startPending_ = false;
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
    if (!isPlaybackSpeed(state.speed) || state.remainder >= playbackSpeedOne) return false;
    // Only an advancing playback carries a remainder (AnimationPlayer.h, "Speed").
    if (state.remainder != 0 && state.status != PlaybackStatus::Playing && state.status != PlaybackStatus::Paused) {
        return false;
    }
    // A start still to be reached: a playback that has not moved since it started.
    if (state.startPending && (state.position != 0 || state.remainder != 0 ||
                               (state.status != PlaybackStatus::Playing && state.status != PlaybackStatus::Paused))) {
        return false;
    }
    if (!clip.isValid()) return state.status == PlaybackStatus::Stopped && state.position == 0;
    const std::uint64_t end = static_cast<std::uint64_t>(clip.length()) * timelineUnitsPerFrame;
    switch (state.status) {
    case PlaybackStatus::Stopped: return state.position == 0;
    case PlaybackStatus::Finished: return !clip.loop() && state.position == end;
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
    speed_ = state.speed;
    remainder_ = state.remainder;
    startPending_ = state.startPending;
    return true;
}

AdvanceResult AnimationPlayer::advance(std::uint64_t flicks) noexcept
{
    if (status_ != PlaybackStatus::Playing || flicks == 0) return {};
    const AnimationClipRef& clip = clip_;
    // The first advance with time passing reaches the start, even if the clip does not move yet.
    AdvanceResult result{.started = startPending_, .from = position_};
    startPending_ = false;
    // Clip time: (engine flicks * speed + remainder) / 2^20, in 128 bits (flicks < 2^50 and
    // speed < 2^31, so the product is below 2^81); the shift is exact, and the low 20 bits are
    // the new remainder (AnimationPlayer.h, "Speed").
    const wide::U128 scaled = wide::add(wide::multiply(std::min(flicks, maxAdvanceFlicks), speed_), remainder_);
    remainder_ = static_cast<std::uint32_t>(scaled.low & (playbackSpeedOne - 1));
    const std::uint64_t whole = (scaled.high << (64 - playbackSpeedFractionBits)) | (scaled.low >> playbackSpeedFractionBits);
    const std::uint64_t clipFlicks = (scaled.high >> playbackSpeedFractionBits) != 0 ? maxAdvanceFlicks
                                                                                     : std::min(whole, maxAdvanceFlicks);
    if (clipFlicks == 0) return result;
    // length <= 2^20 and timelineUnitsPerFrame < 2^30: end < 2^50. clipFlicks <= 7.056e14 < 2^50
    // and fps <= 240 < 2^8: delta < 2^58. position_ <= end. No sum or product below can overflow.
    const std::uint64_t end = static_cast<std::uint64_t>(clip.length()) * timelineUnitsPerFrame;
    const std::uint64_t delta = clipFlicks * clip.fps();
    if (clip.loop()) {
        position_ = (position_ + delta % end) % end;
        result.travelled = delta;
        return result;
    }
    if (delta >= end - position_) {
        result.travelled = end - position_;
        position_ = end;
        remainder_ = 0;
        status_ = PlaybackStatus::Finished;
        result.finished = true;
        return result;
    }
    position_ += delta;
    result.travelled = delta;
    return result;
}

} // namespace schuimm::animation

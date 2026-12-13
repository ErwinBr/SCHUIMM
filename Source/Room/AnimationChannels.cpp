#include "Room/AnimationChannels.h"

#include "Core/Common/Assert.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Common/WideMath.h"

#include <algorithm>
#include <array>
#include <set>
#include <utility>

namespace schuimm::room {

AnimationChannels::AnimationChannels()
    : AnimationChannels(std::span<const std::string>{})
{
}

AnimationChannels::AnimationChannels(std::span<const std::string> declared)
{
    channels_.reserve(declared.size() + 1);
    const auto add = [this](std::string_view name) {
        Channel channel;
        channel.name = std::string(name);
        channels_.push_back(std::move(channel));
    };
    add(baseChannel);
    for (const std::string& name : declared) add(name);
}

std::optional<std::size_t> AnimationChannels::find(std::string_view name) const noexcept
{
    for (std::size_t i = 0; i < channels_.size(); ++i) {
        if (channels_[i].name == name) return i;
    }
    return std::nullopt;
}

Result<std::size_t> AnimationChannels::require(std::string_view name, std::string_view what) const
{
    if (const auto index = find(name)) return *index;
    return makeError(ErrorCode::NotFound, concat(what, " has no animation channel '", name, "'"));
}

void AnimationChannels::report(std::size_t index, std::uint64_t before, const PlaybackReporter& reporter) noexcept
{
    Channel& channel = channels_[index];
    if (channel.player.playbackGeneration() == before || channel.reportedGeneration == before) return;
    channel.reportedGeneration = before;
    if (reporter.events != nullptr) {
        reporter.events->playbackEnded(reporter.handle, reporter.isActor, index, before, PlaybackOutcome::Replaced);
    }
}

bool AnimationChannels::select(std::size_t index, std::string_view animation, ChannelClip clip, Selection selection,
                               const PlaybackReporter& reporter)
{
    Channel& channel = channels_[index];
    const bool otherAnimation = animation != channel.animation;
    const bool request = otherAnimation || selection != Selection::Continue;
    // `animation` may refer to channel.animation itself: copy before assigning.
    std::string name(animation);
    channel.animation = std::move(name);
    channel.flipX = clip.flipX;
    channel.end = clip.end;
    bool started = false;
    const bool sameClip = clip.clip == channel.player.clip();
    if (!sameClip || selection != Selection::Continue) {
        const std::uint64_t before = channel.player.playbackGeneration();
        const animation::PlaybackStatus status = channel.player.status();
        if (selection == Selection::Request && otherAnimation && sameClip &&
            (status == animation::PlaybackStatus::Playing || status == animation::PlaybackStatus::Paused)) {
            // Another logical animation on the same clip: a playback of its own (play() would
            // take it for the one already playing).
            channel.player.restart();
            started = true;
        } else {
            started = channel.player.play(std::move(clip.clip));
        }
        report(index, before, reporter);
    }
    if (started && request) channel.precedence = nextPrecedence_++;
    return started;
}

void AnimationChannels::restart(std::size_t index, const PlaybackReporter& reporter) noexcept
{
    Channel& channel = channels_[index];
    if (!channel.player.hasClip()) return;
    const std::uint64_t before = channel.player.playbackGeneration();
    channel.player.restart();
    channel.precedence = nextPrecedence_++;
    report(index, before, reporter);
}

void AnimationChannels::stop(std::size_t index, const PlaybackReporter& reporter) noexcept
{
    const std::uint64_t before = channels_[index].player.playbackGeneration();
    channels_[index].player.stop();
    report(index, before, reporter);
}

void AnimationChannels::retarget(std::size_t index, ChannelClip clip, const PlaybackReporter& reporter)
{
    Channel& channel = channels_[index];
    if (!clip.clip.isValid()) {
        if (channel.player.hasClip()) clear(index, reporter);
        return;
    }
    channel.flipX = clip.flipX;
    channel.end = clip.end;
    if (clip.clip == channel.player.clip()) return;
    const animation::AnimationPlayer::State before = channel.player.state();
    const bool nextLoops = clip.clip.loop();
    const std::uint64_t end = std::uint64_t{clip.clip.length()} * animation::timelineUnitsPerFrame;
    // Speed and the carried remainder belong to the channel's player and go on (AnimationPlayer.h).
    animation::AnimationPlayer::State state = before;
    state.hasClip = true;
    const bool active = before.status == animation::PlaybackStatus::Playing || before.status == animation::PlaybackStatus::Paused;
    // Whether the playback's completion contract changes: a looping playback never completes, a
    // non-looping one does. An active playback (playing or paused) whose looping changes ends as
    // "replaced", and the playback on the new clip is a new one (a new generation) with the same
    // status, position and precedence. (Without a clip before, nothing is active.)
    const bool newPlayback = active && before.hasClip && channel.player.clip().loop() != nextLoops;
    if (newPlayback) {
        channel.reportedGeneration = before.generation;
        if (reporter.events != nullptr) {
            reporter.events->playbackEnded(reporter.handle, reporter.isActor, index, before.generation,
                                           PlaybackOutcome::Replaced);
        }
        state.generation = before.generation + 1;
    }
    bool finished = false;
    switch (before.status) {
    case animation::PlaybackStatus::Stopped: state.position = 0; break;
    case animation::PlaybackStatus::Finished:
        // Already reported. A finished playback cannot be finished on a looping clip: stopped
        // (nothing starts playing because the actor turned).
        if (nextLoops) {
            state.status = animation::PlaybackStatus::Stopped;
            state.position = 0;
            state.generation = before.generation;
        } else {
            state.position = end;
        }
        break;
    case animation::PlaybackStatus::Playing:
    case animation::PlaybackStatus::Paused:
        // The same normalised phase (preserve_phase), or else the same frame position, wrapped
        // on a looping clip, clamped on a shorter one, which finishes the playback at once.
        if (clip.preservePhase && before.hasClip) {
            // position < oldEnd, so the result is below `end`: no wrap, no finish.
            const std::uint64_t oldEnd = std::uint64_t{channel.player.clip().length()} * animation::timelineUnitsPerFrame;
            state.position = wide::mulAddDiv(before.position, end, 0, oldEnd).quotient;
        } else if (nextLoops) {
            state.position %= end;
        } else if (state.position >= end) {
            state.status = animation::PlaybackStatus::Finished;
            state.position = end;
            state.remainder = 0;
            state.startPending = false;
            finished = true;
        }
        break;
    }
    const bool restored = channel.player.restoreState(std::move(clip.clip), state);
    SCHUIMM_ASSERT(restored, "a retargeted playback fits its clip");
    if (!restored) return;
    if (newPlayback && reporter.events != nullptr) {
        reporter.events->playbackRetargeted(reporter.handle, reporter.isActor, index, before.generation, state.generation);
    }
    if (finished) {
        channel.reportedGeneration = state.generation;
        if (reporter.events != nullptr) {
            reporter.events->playbackEnded(reporter.handle, reporter.isActor, index, state.generation,
                                           PlaybackOutcome::Finished);
        }
    }
}

void AnimationChannels::clear(std::size_t index, const PlaybackReporter& reporter) noexcept
{
    const std::uint64_t before = channels_[index].player.playbackGeneration();
    channels_[index].player.play({});
    report(index, before, reporter);
}

bool AnimationChannels::advance(std::uint64_t flicks, const PlaybackReporter& reporter) noexcept
{
    bool finished = false;
    for (std::size_t i = 0; i < channels_.size(); ++i) {
        Channel& channel = channels_[i];
        const animation::AdvanceResult result = channel.player.advance(flicks);
        // Events first (in timeline order), then the end of the playback they belong to.
        if (reporter.events != nullptr && reporter.events->listener != nullptr) {
            const std::uint64_t generation = channel.player.playbackGeneration();
            const animation::EventTraversal traversal = animation::forEachCrossedEvent(
                channel.player.clip(), result, animation::maxEventsPerAdvance, [&](const animation::ClipEvent& event) {
                    reporter.events->animationEvent(reporter.handle, reporter.isActor, i, generation, event.name);
                });
            if (traversal.dropped != 0) {
                reporter.events->animationEventsDropped(reporter.handle, reporter.isActor, i, traversal.dropped);
            }
        }
        if (!result.finished) continue;
        finished = true;
        channel.reportedGeneration = channel.player.playbackGeneration();
        if (reporter.events != nullptr) {
            reporter.events->playbackEnded(reporter.handle, reporter.isActor, i, channel.player.playbackGeneration(),
                                           PlaybackOutcome::Finished);
        }
    }
    return finished;
}

bool AnimationChannels::contributes(std::size_t index) const noexcept
{
    const Channel& channel = channels_[index];
    if (!channel.player.hasClip()) return false;
    switch (channel.player.status()) {
    case animation::PlaybackStatus::Playing:
    case animation::PlaybackStatus::Paused: return true;
    case animation::PlaybackStatus::Finished: return channel.end == AnimationEnd::Hold;
    case animation::PlaybackStatus::Stopped: return false;
    }
    return false;
}

std::optional<std::size_t> AnimationChannels::front() const noexcept
{
    std::optional<std::size_t> best;
    for (std::size_t i = 0; i < channels_.size(); ++i) {
        if (!contributes(i)) continue;
        if (!best || channels_[i].precedence > channels_[*best].precedence) best = i;
    }
    return best;
}

std::optional<AnimationChannels::Shown> AnimationChannels::shown() const noexcept
{
    if (const auto index = front()) {
        const Channel& channel = channels_[*index];
        if (channel.player.clip().isKeyframes()) return std::nullopt;
        return Shown{&channel.player.currentSprite(), channel.flipX};
    }
    const Channel& channel = base();
    if (!channel.player.hasClip() || channel.player.clip().isKeyframes()) return std::nullopt;
    return Shown{&channel.player.clip().clip().frames.front().sprite, channel.flipX};
}

bool AnimationChannels::mirrored() const noexcept
{
    const auto index = front();
    return channels_[index.value_or(0)].flipX;
}

std::size_t AnimationChannels::contributions(std::span<animation::PoseContribution, maxAnimationChannels> out) const noexcept
{
    // Insertion by precedence (unique among started channels; at most 16 entries).
    std::array<std::uint64_t, maxAnimationChannels> precedences{};
    std::size_t count = 0;
    for (std::size_t i = 0; i < channels_.size() && i < maxAnimationChannels; ++i) {
        const Channel& channel = channels_[i];
        if (!contributes(i) || !channel.player.clip().isKeyframes()) continue;
        std::size_t at = count;
        while (at > 0 && precedences[at - 1] > channel.precedence) {
            precedences[at] = precedences[at - 1];
            out[at] = out[at - 1];
            --at;
        }
        precedences[at] = channel.precedence;
        out[at] = {&channel.player.clip().bound(), channel.player.position()};
        ++count;
    }
    return count;
}

AnimationChannels::State AnimationChannels::captureState() const
{
    State state;
    state.nextPrecedence = nextPrecedence_;
    state.channels.reserve(channels_.size());
    for (const Channel& channel : channels_) {
        state.channels.push_back({channel.name, channel.animation, channel.end, channel.player.state(), channel.precedence,
                                  channel.reportedGeneration});
    }
    return state;
}

Result<AnimationChannels> AnimationChannels::restored(const State& state, const Resolve& resolve) const
{
    using animation::PlaybackStatus;
    const auto fail = [](std::string_view channel, std::string_view message) {
        return makeError(ErrorCode::InvalidData, concat("channel '", channel, "': ", message));
    };
    if (state.channels.size() != channels_.size()) {
        return makeError(ErrorCode::InvalidData,
                         concat(state.channels.size(), " animation channels saved, ", channels_.size(), " declared"));
    }
    if (state.nextPrecedence == 0 || state.nextPrecedence > maxPlaybackCounter) {
        return makeError(ErrorCode::InvalidData, "animation precedence counter out of range");
    }
    std::set<std::uint64_t> precedences;
    AnimationChannels result = *this;
    result.nextPrecedence_ = state.nextPrecedence;
    for (std::size_t i = 0; i < channels_.size(); ++i) {
        const ChannelState& saved = state.channels[i];
        const animation::AnimationPlayer::State& playback = saved.playback;
        const std::string& name = channels_[i].name;
        const std::uint64_t g = playback.generation;
        const std::uint64_t r = saved.reportedGeneration;
        if (saved.name != name) return fail(name, concat("saved as '", saved.name, "'"));
        if (saved.end != AnimationEnd::Hold && saved.end != AnimationEnd::Release) return fail(name, "unknown completion");
        if (g > maxPlaybackCounter) return fail(name, "playback generation out of range");
        if (r > g) return fail(name, "a playback reported before it started");
        ChannelClip clip;
        if (saved.animation.empty()) {
            if (playback.hasClip || playback.status != PlaybackStatus::Stopped || g != 0 || r != 0 || saved.precedence != 0 ||
                saved.end != AnimationEnd::Hold) {
                return fail(name, "a playback without an animation");
            }
        } else {
            auto resolved = resolve(i, saved.animation);
            if (!resolved) return fail(name, resolved.error().message);
            clip = std::move(*resolved);
            if (clip.end != saved.end) return fail(name, "the completion behaviour does not match the animation");
            if (playback.hasClip != clip.clip.isValid()) {
                return fail(name, playback.hasClip ? "a clip the animation does not have here" : "the animation's clip is missing");
            }
        }
        switch (playback.status) {
        case PlaybackStatus::Playing:
        case PlaybackStatus::Paused:
            if (g == 0) return fail(name, "an active playback without a generation");
            if (r != g - 1) return fail(name, "an active playback already reported");
            break;
        case PlaybackStatus::Finished:
            if (g == 0) return fail(name, "a finished playback without a generation");
            if (r != g) return fail(name, "a finished playback not reported");
            break;
        case PlaybackStatus::Stopped:
            if (r != g && r + 1 != g) return fail(name, "a stopped playback with an impossible report");
            break;
        }
        Channel& channel = result.channels_[i];
        if (!channel.player.restoreState(clip.clip, playback)) {
            return fail(name, "the animation state does not fit its clip");
        }
        if (saved.precedence >= state.nextPrecedence) return fail(name, "precedence beyond the counter");
        if (saved.precedence != 0 && !precedences.insert(saved.precedence).second) {
            return fail(name, "two channels have the same precedence");
        }
        if (saved.precedence == 0 && playback.hasClip && playback.status != PlaybackStatus::Stopped) {
            return fail(name, "a playback that never started");
        }
        channel.animation = saved.animation;
        channel.flipX = clip.flipX;
        channel.end = saved.end;
        channel.precedence = saved.precedence;
        channel.reportedGeneration = r;
    }
    return result;
}

} // namespace schuimm::room

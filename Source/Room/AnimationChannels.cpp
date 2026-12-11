#include "Room/AnimationChannels.h"

#include "Core/Common/Assert.h"
#include "Core/Common/StringBuilder.h"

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
    const bool request = animation != channel.animation || selection == Selection::Play;
    // `animation` may refer to channel.animation itself: copy before assigning.
    std::string name(animation);
    channel.animation = std::move(name);
    channel.flipX = clip.flipX;
    channel.end = clip.end;
    bool started = false;
    if (!(clip.clip == channel.player.clip()) || selection == Selection::Play) {
        const std::uint64_t before = channel.player.playbackGeneration();
        started = channel.player.play(std::move(clip.clip));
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
    // The same playback (generation) goes on at the same frame position on the new clip,
    // wrapped or clamped to its length.
    const bool nextLoops = clip.clip.loop();
    const std::uint64_t end = std::uint64_t{clip.clip.length()} * animation::timelineUnitsPerFrame;
    animation::AnimationPlayer::State state{true, before.status, before.position, before.generation};
    bool finished = false;
    switch (before.status) {
    case animation::PlaybackStatus::Stopped: state.position = 0; break;
    case animation::PlaybackStatus::Finished:
        // Already reported. A finished playback cannot be finished on a looping clip: stopped.
        if (nextLoops) {
            state = {true, animation::PlaybackStatus::Stopped, 0, before.generation};
        } else {
            state.position = end;
        }
        break;
    case animation::PlaybackStatus::Playing:
    case animation::PlaybackStatus::Paused:
        if (nextLoops) {
            state.position %= end;
        } else if (state.position >= end) {
            state.status = animation::PlaybackStatus::Finished;
            state.position = end;
            finished = true;
        }
        break;
    }
    const bool restored = channel.player.restoreState(std::move(clip.clip), state);
    SCHUIMM_ASSERT(restored, "a retargeted playback fits its clip");
    if (!restored) return;
    if (finished) {
        channel.reportedGeneration = before.generation;
        if (reporter.events != nullptr) {
            reporter.events->playbackEnded(reporter.handle, reporter.isActor, index, before.generation,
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
        if (!channel.player.advance(flicks).finished) continue;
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
    const auto fail = [](std::string_view channel, std::string_view message) {
        return makeError(ErrorCode::InvalidData, concat("channel '", channel, "': ", message));
    };
    if (state.channels.size() != channels_.size()) {
        return makeError(ErrorCode::InvalidData,
                         concat(state.channels.size(), " animation channels saved, ", channels_.size(), " declared"));
    }
    std::set<std::uint64_t> precedences;
    AnimationChannels result = *this;
    result.nextPrecedence_ = state.nextPrecedence;
    for (std::size_t i = 0; i < channels_.size(); ++i) {
        const ChannelState& saved = state.channels[i];
        const std::string& name = channels_[i].name;
        if (saved.name != name) return fail(name, concat("saved as '", saved.name, "'"));
        if (saved.end != AnimationEnd::Hold && saved.end != AnimationEnd::Release) return fail(name, "unknown completion");
        ChannelClip clip;
        if (!saved.animation.empty()) {
            auto resolved = resolve(saved.animation, saved.playback.hasClip);
            if (!resolved) return fail(name, resolved.error().message);
            clip = std::move(*resolved);
            if (clip.end != saved.end) return fail(name, "the completion behaviour does not match the animation");
        } else if (saved.playback.hasClip || saved.precedence != 0 || saved.end != AnimationEnd::Hold) {
            return fail(name, "a playback without an animation");
        }
        if (!saved.playback.hasClip) clip.clip = {};
        Channel& channel = result.channels_[i];
        if (!channel.player.restoreState(clip.clip, saved.playback)) {
            return fail(name, "the animation state does not fit its clip");
        }
        if (saved.precedence >= state.nextPrecedence) return fail(name, "precedence beyond the counter");
        if (saved.precedence != 0 && !precedences.insert(saved.precedence).second) {
            return fail(name, "two channels have the same precedence");
        }
        if (saved.precedence == 0 && saved.playback.hasClip && saved.playback.status != animation::PlaybackStatus::Stopped) {
            return fail(name, "a playback that never started");
        }
        channel.animation = saved.animation;
        channel.flipX = clip.flipX;
        channel.end = saved.end;
        channel.precedence = saved.precedence;
        channel.reportedGeneration = saved.reportedGeneration;
    }
    return result;
}

} // namespace schuimm::room

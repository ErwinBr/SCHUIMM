#pragma once

// Named playback channels: the animations an entity plays at the same time. Every animated
// entity (actor, room or interface object, scenery layer) has the implicit channel "base" and
// the channels its resource declares ("channels": ["expression", "gesture"]). Each channel plays
// one logical animation with its own AnimationPlayer, independently of the others: starting,
// stopping, pausing or finishing one never touches another. Walking plays on base.
//
// Precedence. Each channel has a *precedence*, a number from the entity's own counter, renewed
// only when a playback really starts on it: a new animation, or a stopped or finished one played
// again, or a restart. A request for the animation that is already playing or paused changes
// nothing (no-op); pausing, resuming, advancing, finishing and stopping keep the precedence, and
// so does a clip change caused only by turning (the same logical animation in another facing).
// Of the channels that *contribute*, the one with the highest precedence wins each property:
// for sprite artwork the whole sprite, for a rig each node property it animates (Pose.h). base
// takes part like any other channel: there are no priorities or weights.
//
// Contribution, by playback status:
//   Playing, Paused  contributes (a paused channel holds its pose)
//   Finished         contributes if its completion behaviour is Hold, not if it is Release
//   Stopped          contributes nothing
// When no channel contributes, sprite artwork shows the first frame of base's clip: the
// appearance a stopped entity always had. A rigged actor's channels play keyframe clips: each
// contributing one animates the node properties it has tracks for, the latest started winning
// per property (contributions(), Pose.h); with none, the rig shows its rest pose.
//
// Completion: a non-looping playback finishes at its end in both cases (operations waiting for
// it complete then); `Hold` keeps its last pose, `Release` removes its contribution.
//
// Reports: a playback that finishes, or that is replaced or stopped, is reported once to the
// owner's RoomEventSink under the owner's handle with its channel index and generation
// (generations are per channel).

#include "Animation/AnimationPlayer.h"
#include "Animation/AnimationResource.h"
#include "Animation/Pose.h"
#include "Core/Common/Error.h"
#include "Room/AnimationEnd.h"
#include "Room/RoomEvents.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::room {

// A logical animation resolved to what a channel plays.
struct ChannelClip {
    animation::AnimationClipRef clip;
    bool flipX = false;
    AnimationEnd end = AnimationEnd::Hold;
};

// Who reports ends of playbacks: the owner's handle and sink (null sink: nobody, e.g. a copy).
struct PlaybackReporter {
    script::ObjectRef handle;
    const RoomEventSink* events = nullptr;
    bool isActor = false;
};

class AnimationChannels {
public:
    struct Channel {
        std::string name;
        std::string animation; // The logical animation; empty if none was ever selected.
        bool flipX = false;
        AnimationEnd end = AnimationEnd::Hold;
        animation::AnimationPlayer player;
        std::uint64_t precedence = 0; // 0: never started.
        std::uint64_t reportedGeneration = 0;
    };

    // Only base.
    AnimationChannels();
    // base and `declared` (checked with checkChannelNames by the resource loader).
    explicit AnimationChannels(std::span<const std::string> declared);

    [[nodiscard]] std::size_t size() const noexcept { return channels_.size(); }
    [[nodiscard]] const Channel& channel(std::size_t index) const noexcept { return channels_[index]; }
    [[nodiscard]] const Channel& base() const noexcept { return channels_.front(); }
    [[nodiscard]] std::optional<std::size_t> find(std::string_view name) const noexcept;
    // find(), or NotFound "<what> has no animation channel '<name>'".
    [[nodiscard]] Result<std::size_t> require(std::string_view name, std::string_view what) const;

    // How select() treats the clip that is already selected.
    enum class Selection {
        Continue, // Leave it as it is, whatever its status (turning, walking on).
        Play,     // "Play this": start it again if it is stopped or finished.
    };
    // Selects `animation` (resolved to `clip`) on channel `index`. A different clip starts from
    // its beginning; the same clip continues if it is playing or paused, and with Play starts
    // again if it is stopped or finished. A playback that starts takes the newest precedence if
    // this is a request: another logical animation, or Play (merely turning, Continue with the
    // same animation, keeps it). Returns whether a playback started.
    bool select(std::size_t index, std::string_view animation, ChannelClip clip, Selection selection,
                const PlaybackReporter& reporter);
    // Starts the channel's clip again from its beginning, with the newest precedence (no effect
    // without a clip).
    void restart(std::size_t index, const PlaybackReporter& reporter) noexcept;
    void stop(std::size_t index, const PlaybackReporter& reporter) noexcept;
    // Turning: the channel's animation resolved to another clip (or none: cleared). The same
    // playback goes on: its generation, status and frame position carry over, wrapped on a looping
    // clip and clamped on a shorter one (which finishes it, reported as Finished). A finished
    // playback turned onto a looping clip is stopped. The precedence is kept: turning is not a
    // request.
    void retarget(std::size_t index, ChannelClip clip, const PlaybackReporter& reporter);
    // Stops the channel and drops its clip, keeping its logical animation (an actor's channel
    // whose animation has no clip for the facing it turned to).
    void clear(std::size_t index, const PlaybackReporter& reporter) noexcept;
    void pause(std::size_t index) noexcept { channels_[index].player.pause(); }
    void resume(std::size_t index) noexcept { channels_[index].player.resume(); }

    // Advances every playing channel by `flicks` (AnimationTime.h). True if any finished.
    bool advance(std::uint64_t flicks, const PlaybackReporter& reporter) noexcept;

    [[nodiscard]] bool contributes(std::size_t index) const noexcept;
    // The contributing channel with the highest precedence; nullopt if none contributes.
    [[nodiscard]] std::optional<std::size_t> front() const noexcept;

    // What sprite artwork shows: the front channel's current frame, or else the first frame of
    // base's clip; nullopt if base has no clip either.
    struct Shown {
        const animation::SpriteDefinition* sprite = nullptr;
        bool flipX = false;
    };
    // Sprite clips only: nullopt when the front channel (or, with none, base) plays a keyframe
    // clip.
    [[nodiscard]] std::optional<Shown> shown() const noexcept;
    // Whether the artwork is mirrored: the front channel's mapping, or else base's.
    [[nodiscard]] bool mirrored() const noexcept;
    // The contributing keyframe clips, in ascending precedence (Pose::evaluate's order), written
    // to `out`; returns how many. Allocates nothing.
    [[nodiscard]] std::size_t contributions(std::span<animation::PoseContribution, maxAnimationChannels> out) const noexcept;

    // Session snapshots: every channel in declaration order, and the precedence counter.
    struct ChannelState {
        std::string name;
        std::string animation;
        AnimationEnd end = AnimationEnd::Hold;
        animation::AnimationPlayer::State playback;
        std::uint64_t precedence = 0;
        std::uint64_t reportedGeneration = 0;
        friend bool operator==(const ChannelState&, const ChannelState&) = default;
    };
    struct State {
        std::vector<ChannelState> channels;
        std::uint64_t nextPrecedence = 1;
        friend bool operator==(const State&, const State&) = default;
    };
    [[nodiscard]] State captureState() const;
    // Resolves a captured channel's (non-empty) animation by the owner's rules (facing, animation
    // set). `needClip` false: the playback has no clip (the animation need not resolve to one, but
    // must exist).
    using Resolve = std::function<Result<ChannelClip>(std::string_view animation, bool needClip)>;
    // The channels `state` describes, checked against these channels' names and the animations
    // `resolve` gives (positions and statuses against their clips, completion behaviours,
    // precedences unique among started channels and below the counter). InvalidData naming the
    // channel; nothing restarts and nothing is reported.
    [[nodiscard]] Result<AnimationChannels> restored(const State& state, const Resolve& resolve) const;

private:
    void report(std::size_t index, std::uint64_t before, const PlaybackReporter& reporter) noexcept;

    std::vector<Channel> channels_;
    std::uint64_t nextPrecedence_ = 1;
};

} // namespace schuimm::room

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

// The largest playback generation or precedence counter a snapshot may hold: far beyond what a
// game reaches (a new playback every frame at 1000 frames per second for 140 million years), and
// far below the 64-bit wraparound, so restored identities and precedences never wrap.
inline constexpr std::uint64_t maxPlaybackCounter = std::uint64_t{1} << 62;

// A logical animation resolved to what a channel plays.
struct ChannelClip {
    animation::AnimationClipRef clip;
    bool flipX = false;
    AnimationEnd end = AnimationEnd::Hold;
    bool preservePhase = false; // The animation's preserve_phase (actors): see retarget.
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
        Continue, // Leave it as it is, whatever its status (turning, walking on, idling).
        Play,     // Start it again if it is stopped or finished (a new walk, a default).
        // An explicit request (play_animation, speech): as Play, and another logical animation
        // is a new playback even when it resolves to the clip already playing or paused.
        Request,
    };
    // Selects `animation` (resolved to `clip`) on channel `index`. A different clip starts from
    // its beginning; the same clip continues if it is playing or paused, and with Play or Request
    // starts again if it is stopped or finished. With Request, another logical animation on the
    // same playing or paused clip starts again too (a new generation; the old playback ends as
    // replaced), so playbacks are told apart by their logical animation, not their clip. A
    // playback that starts takes the newest precedence if this is a request: another logical
    // animation, Play or Request (merely turning, Continue with the same animation, keeps it).
    // The channel's speed is kept. Returns whether a playback started.
    bool select(std::size_t index, std::string_view animation, ChannelClip clip, Selection selection,
                const PlaybackReporter& reporter);
    // Starts the channel's clip again from its beginning, with the newest precedence (no effect
    // without a clip).
    void restart(std::size_t index, const PlaybackReporter& reporter) noexcept;
    void stop(std::size_t index, const PlaybackReporter& reporter) noexcept;
    // Turning: the channel's animation resolved to another clip (or none: cleared, and its
    // playback ends as replaced). The precedence is always kept: turning is not a request.
    //   * The looping does not change: the same playback goes on. Its generation, status and frame
    //     position carry over, wrapped on a looping clip and clamped on a shorter one (which
    //     finishes it, reported as Finished).
    //   * A playing or paused playback whose clip changes between looping and not looping: its
    //     completion contract changes, so it ends (reported as Replaced) and the playback on the
    //     new clip is a new one (the next generation) with the same status and frame position,
    //     wrapped or clamped as above (a clamped one finishes at once, reported as Finished).
    //   * A finished playback stays finished at the end of a non-looping clip, and is stopped on a
    //     looping one (keeping its generation: it was reported already). A stopped one stays
    //     stopped. Nothing starts playing and nothing is reported twice.
    //   * With clip.preservePhase (the animation's preserve_phase), a playing or paused playback
    //     keeps its normalised phase instead of its frame position: floor(position * newEnd /
    //     oldEnd), exact in 128 bits. That is always below the new clip's end, so it never
    //     finishes or wraps; the looping rule above still decides whether it is a new playback.
    // Speed, the carried remainder and a start still to be reached carry over. No events are
    // reached by moving the position (AnimationPlayer.h).
    void retarget(std::size_t index, ChannelClip clip, const PlaybackReporter& reporter);
    // Stops the channel and drops its clip, keeping its logical animation (an actor's channel
    // whose animation has no clip for the facing it turned to).
    void clear(std::size_t index, const PlaybackReporter& reporter) noexcept;
    void pause(std::size_t index) noexcept { channels_[index].player.pause(); }
    // The channel's playback speed (AnimationPlayer.h, "Speed"); requires
    // animation::isPlaybackSpeed(units). Nothing else changes.
    void setSpeed(std::size_t index, std::uint32_t units) noexcept { channels_[index].player.setSpeed(units); }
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
    // Whether sprite artwork is mirrored: the front channel's mapping, or else base's (the
    // channel whose sprite is shown). A rigged actor uses base's mapping instead
    // (ActorInstance::flipX).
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
    // Resolves a captured channel's (non-empty) animation on channel `index` by the owner's rules
    // (facing, animation set). An invalid clip in the result means the animation legitimately
    // has no clip there (an actor's channel other than base, after turning to a facing the
    // animation has no clip for); an error, that the animation cannot be on that channel.
    using Resolve = std::function<Result<ChannelClip>(std::size_t index, std::string_view animation)>;
    // The channels `state` describes, checked against these channels' names and the animations
    // `resolve` gives, and against the invariants every reachable state keeps (Snapshots.md,
    // "Animation playback"). With g the playback generation and r the reported generation:
    //   * the clip is present exactly when the animation resolves to one;
    //   * a channel without an animation has never played: no clip, Stopped, g = r = 0,
    //     precedence 0;
    //   * Playing or Paused: a clip, g >= 1, r = g - 1 (not reported yet), a precedence;
    //   * Finished: a clip, g >= 1, r = g (its completion was reported);
    //   * Stopped: r = g or r = g - 1;
    //   * precedences unique among started channels and below the counter, which is at least 1;
    //   * g and the counter at most maxPlaybackCounter, so neither can wrap.
    // InvalidData naming the channel; nothing restarts and nothing is reported.
    [[nodiscard]] Result<AnimationChannels> restored(const State& state, const Resolve& resolve) const;

private:
    void report(std::size_t index, std::uint64_t before, const PlaybackReporter& reporter) noexcept;

    std::vector<Channel> channels_;
    std::uint64_t nextPrecedence_ = 1;
};

} // namespace schuimm::room

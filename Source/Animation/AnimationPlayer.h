#pragma once

// Playback of one clip at a time: which clip, how far into it, and whether it is playing. The
// clip's resource is shared (AnimationClipRef), so playback never refers to a destroyed
// resource, and every player keeps its own state: any number of players can play the same clip.
//
// Position: how far playback is into the clip, in units of 1/timelineUnitsPerFrame timeline frame
// (AnimationTime.h). Advancing by d flicks adds d * fps units, so the position is exact for every
// FPS and keeps the fraction of a timeline frame; the sprite changes only when the position
// crosses an exposure boundary. Which texture page a sprite comes from plays no part in playback.
//
// Status:
//   Stopped   at the clip's start, not advancing (also the state of a player without clip)
//   Playing   advancing with advance()
//   Paused    advancing resumes where it was
//   Finished  a non-looping clip reached its end; it stays on its last frame
//
// play(clip) never restarts a clip that is already playing or paused: movement code may request
// the same clip every frame. Requesting the current clip when it is stopped or finished starts it
// again from the beginning. restart() always starts from the beginning.
//
// Speed: a fixed-point multiplier of the clip's rate (AnimationTime.h), 1.0 by default. It belongs
// to the player, not to a playback: it stays when another clip plays, on restart and stop, and
// changing it changes nothing else (position, status, generation). Advancing by d flicks at speed
// s (in 1/2^20 units) moves the clip's timeline by floor((d * s + r) / 2^20) flicks of clip time,
// where r is the remainder of the previous advances: the fraction of a flick of clip time carried
// forward exactly, so splitting an interval into any updates gives the same position. The
// remainder starts at 0 with every new playback (play, restart), is 0 while stopped or finished,
// and stays across pause, resume, speed changes and restoring. At speed 1.0 it is always 0 and
// playback is exactly what it would be without speeds. Clip time per advance is capped at
// maxAdvanceFlicks, as engine time is.
//
// Playback identity: playbackGeneration() names the current playback, independently of the clip.
// It changes whenever a playback starts (play() returning true, restart()) or is stopped (stop()
// from any other status, play() of an invalid clip). Pausing, resuming, advancing and finishing
// keep it: a finished playback is still the same playback. So "the playback I started has
// finished" is: same generation, status Finished; "it was stopped or replaced" is: a different
// generation. (Completion tokens of animation operations use this; see Adventure.md.)

#include "Animation/AnimationResource.h"
#include "Animation/AnimationTime.h"

#include <cstddef>
#include <cstdint>

namespace schuimm::animation {

enum class PlaybackStatus {
    Stopped,
    Playing,
    Paused,
    Finished,
};

[[nodiscard]] const char* playbackStatusName(PlaybackStatus status) noexcept;

struct AdvanceResult {
    // True only for the advance() in which a non-looping clip reached its end.
    bool finished = false;
};

class AnimationPlayer {
public:
    // Selects `clip` and plays it. Returns true if playback (re)started from the beginning,
    // false if `clip` was already selected and playing or paused (nothing changes). An invalid
    // clip reference stops the player and clears its clip.
    bool play(AnimationClipRef clip);
    // Starts the current clip from the beginning (no effect without a clip).
    void restart() noexcept;
    // Back to the first frame, not advancing.
    void stop() noexcept;
    void pause() noexcept;
    void resume() noexcept;

    // Advances a playing clip by `flicks` of engine time (more than maxAdvanceFlicks counts as
    // maxAdvanceFlicks). Takes constant time however large `flicks` is: whole loops are skipped
    // arithmetically, and frames are found by binary search when asked for.
    AdvanceResult advance(std::uint64_t flicks) noexcept;

    [[nodiscard]] bool hasClip() const noexcept { return clip_.isValid(); }
    [[nodiscard]] const AnimationClipRef& clip() const noexcept { return clip_; }
    [[nodiscard]] PlaybackStatus status() const noexcept { return status_; }
    // How far into the current clip, in 1/timelineUnitsPerFrame timeline frames: below the clip's
    // length * timelineUnitsPerFrame while playing or paused, exactly that for a finished clip.
    [[nodiscard]] std::uint64_t position() const noexcept { return position_; }
    // The same in timeline frames, with the fraction (0.6 at 0.025 s into a 24 FPS clip).
    [[nodiscard]] double timelinePosition() const noexcept
    {
        return static_cast<double>(position_ / timelineUnitsPerFrame) +
               static_cast<double>(position_ % timelineUnitsPerFrame) / static_cast<double>(timelineUnitsPerFrame);
    }
    // The whole timeline frame the position is in (the clip's length once finished).
    [[nodiscard]] std::uint64_t timelineFrame() const noexcept { return position_ / timelineUnitsPerFrame; }
    // Requires hasClip().
    // Sprite clips only (!clip().isKeyframes()):
    [[nodiscard]] std::size_t frameIndex() const noexcept { return clip_.clip().frameAt(timelineFrame()); }
    [[nodiscard]] const AnimationFrame& currentFrame() const noexcept { return clip_.clip().frames[frameIndex()]; }
    [[nodiscard]] const SpriteDefinition& currentSprite() const noexcept { return currentFrame().sprite; }
    [[nodiscard]] std::uint64_t playbackGeneration() const noexcept { return generation_; }
    // Fixed-point speed units (AnimationTime.h); setSpeed requires isPlaybackSpeed(units).
    [[nodiscard]] std::uint32_t speed() const noexcept { return speed_; }
    void setSpeed(std::uint32_t units) noexcept { speed_ = units; }
    // The fraction of a flick of clip time carried to the next advance, in 1/2^20 flick.
    [[nodiscard]] std::uint32_t remainder() const noexcept { return remainder_; }

    // Session snapshots: the playback state besides the clip (which its owner identifies).
    struct State {
        bool hasClip = false;
        PlaybackStatus status = PlaybackStatus::Stopped;
        std::uint64_t position = 0;
        std::uint64_t generation = 0;
        std::uint32_t speed = playbackSpeedOne;
        std::uint32_t remainder = 0;
        friend bool operator==(const State&, const State&) = default;
    };
    [[nodiscard]] State state() const noexcept
    {
        return {clip_.isValid(), status_, position_, generation_, speed_, remainder_};
    }
    // Whether `state` is one this player can be in with `clip` (an invalid clip: no clip).
    [[nodiscard]] static bool fits(const AnimationClipRef& clip, const State& state) noexcept;
    // Puts the player into `state` with `clip` as it was captured: no new playback starts and the
    // generation is the captured one. False (nothing changes) if the state does not fit.
    bool restoreState(AnimationClipRef clip, const State& state) noexcept;

private:
    AnimationClipRef clip_;
    std::uint64_t position_ = 0;
    PlaybackStatus status_ = PlaybackStatus::Stopped;
    std::uint64_t generation_ = 0;
    std::uint32_t speed_ = playbackSpeedOne;
    std::uint32_t remainder_ = 0;
};

} // namespace schuimm::animation

#pragma once

// The animation playback of a room object or scenery layer: its resolved animations (shared,
// immutable), the current logical animation, its own AnimationPlayer and AnimationClock, and the
// generation of the last playback it reported as ended. RoomObject and SceneryLayer each own one,
// so the controls, the same-clip rule (AnimationPlayer.h) and the end-of-playback reports are the
// same for both.
//
// Without animations (a static sprite, text or no artwork) every control fails with InvalidState:
// an entity never becomes animated at run time. With animations the default animation starts
// when the playback is made.
//
// Reports: a playback that finishes, or that is replaced or stopped, is reported once to the
// owner's RoomEventSink (if it has one) under the owner's handle.

#include "Animation/AnimationClock.h"
#include "Animation/AnimationPlayer.h"
#include "Core/Common/Error.h"
#include "Room/ActorRenderState.h"
#include "Room/ObjectAnimation.h"
#include "Room/RoomDrawList.h"
#include "Room/RoomEvents.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace schuimm::room {

// The room sprite of a frame placed by makeActorRenderState.
[[nodiscard]] RoomSprite frameSprite(ActorRenderState state);

// Who reports ends of playbacks: the owner's handle and sink (null sink: nobody, e.g. a copy).
struct PlaybackReporter {
    script::ObjectRef handle;
    const RoomEventSink* events = nullptr;
};

class ArtworkAnimation {
public:
    ArtworkAnimation() = default;
    // `animations` null: static artwork.
    explicit ArtworkAnimation(std::shared_ptr<const ObjectAnimationSet> animations);

    [[nodiscard]] bool isAnimated() const noexcept { return animations_ != nullptr; }
    [[nodiscard]] const ObjectAnimationSet* animations() const noexcept { return animations_.get(); }
    [[nodiscard]] const std::string& animation() const noexcept { return animation_; }
    [[nodiscard]] const animation::AnimationPlayer& player() const noexcept { return player_; }
    [[nodiscard]] const animation::AnimationClock& clock() const noexcept { return clock_; }

    // `what` names the owner in messages ("object 'fan'"). NotFound for an unknown animation,
    // InvalidState without animations (nothing changes).
    [[nodiscard]] Status play(std::string_view name, const PlaybackReporter& reporter, std::string_view what);
    [[nodiscard]] Status restart(const PlaybackReporter& reporter, std::string_view what);
    [[nodiscard]] Status pause(std::string_view what);
    [[nodiscard]] Status resume(std::string_view what);
    [[nodiscard]] Status stop(const PlaybackReporter& reporter, std::string_view what);

    // Advances by whole ticks, or by engine time through the own clock.
    animation::AdvanceResult update(std::uint64_t ticks, const PlaybackReporter& reporter) noexcept;
    animation::AdvanceResult advance(double seconds, const PlaybackReporter& reporter) noexcept
    {
        return update(clock_.advance(seconds), reporter);
    }

    // The current frame placed with its pivot on `position` (unscaled, unmirrored); nullopt
    // without a clip.
    [[nodiscard]] std::optional<RoomSprite> frameSprite(Vec2 position) const;

    // Session snapshots.
    struct State {
        std::string animation;
        animation::AnimationPlayer::State playback;
        std::uint64_t clockRemainder = 0;
        std::uint64_t reportedGeneration = 0;
    };
    [[nodiscard]] State captureState() const;
    // The playback a captured state describes, checked against the animations; `what` names the
    // owner in messages. InvalidData if it does not fit.
    [[nodiscard]] Result<ArtworkAnimation> restored(const State& state, std::string_view what) const;

private:
    void reportChange(std::uint64_t before, const PlaybackReporter& reporter) noexcept;
    [[nodiscard]] Status requireAnimated(std::string_view operation, std::string_view what) const;

    std::shared_ptr<const ObjectAnimationSet> animations_;
    std::string animation_;
    animation::AnimationPlayer player_;
    animation::AnimationClock clock_;
    std::uint64_t reportedGeneration_ = 0;
};

} // namespace schuimm::room

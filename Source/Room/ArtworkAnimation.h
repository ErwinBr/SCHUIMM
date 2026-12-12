#pragma once

// The animation playback of a room object or scenery layer: its resolved animations (shared,
// immutable) and its playback channels (AnimationChannels.h: base and the declared ones, each
// with its logical animation and its own AnimationPlayer). RoomObject and SceneryLayer each own
// one, so the controls, the same-clip rule (AnimationPlayer.h), precedence and the
// end-of-playback reports are the same for both.
//
// Without animations (a static sprite, text or no artwork) every control fails with InvalidState:
// an entity never becomes animated at run time. With animations the default animation starts
// when the playback is made.
//
// Reports: a playback that finishes, or that is replaced or stopped, is reported once to the
// owner's RoomEventSink (if it has one) under the owner's handle and the channel's index.

#include "Animation/AnimationPlayer.h"
#include "Room/AnimationChannels.h"
#include "Animation/AnimationTime.h"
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

class ArtworkAnimation {
public:
    ArtworkAnimation() = default;
    // `animations` null: static artwork. Otherwise the default animation starts on base.
    explicit ArtworkAnimation(std::shared_ptr<const ObjectAnimationSet> animations);

    [[nodiscard]] bool isAnimated() const noexcept { return animations_ != nullptr; }
    [[nodiscard]] const ObjectAnimationSet* animations() const noexcept { return animations_.get(); }
    [[nodiscard]] const AnimationChannels& channels() const noexcept { return channels_; }
    // base's logical animation.
    [[nodiscard]] const std::string& animation() const noexcept { return channels_.base().animation; }

    // `channel` names a channel (base or declared); `what` names the owner in messages
    // ("object 'fan'"). NotFound for an unknown animation or channel, InvalidState without
    // animations (nothing changes).
    [[nodiscard]] Result<std::size_t> channel(std::string_view channel, std::string_view what) const;
    [[nodiscard]] Status play(std::string_view name, std::string_view channel, const PlaybackReporter& reporter,
                              std::string_view what);
    [[nodiscard]] Status restart(std::string_view channel, const PlaybackReporter& reporter, std::string_view what);
    [[nodiscard]] Status pause(std::string_view channel, std::string_view what);
    [[nodiscard]] Status resume(std::string_view channel, std::string_view what);
    [[nodiscard]] Status stop(std::string_view channel, const PlaybackReporter& reporter, std::string_view what);
    // The channel's playback speed in fixed-point units (AnimationTime.h); set requires
    // animation::isPlaybackSpeed(units).
    [[nodiscard]] Result<std::uint32_t> speed(std::string_view channel, std::string_view what) const;
    [[nodiscard]] Status setSpeed(std::string_view channel, std::uint32_t units, std::string_view what);

    // Advances every channel by flicks of animation time, or by engine time in seconds
    // (AnimationTime.h).
    void update(std::uint64_t flicks, const PlaybackReporter& reporter) noexcept { (void)channels_.advance(flicks, reporter); }
    void advance(double seconds, const PlaybackReporter& reporter) noexcept
    {
        update(animation::animationFlicks(seconds), reporter);
    }

    // The sprite shown (AnimationChannels::shown) placed with its pivot on `position` (unscaled,
    // unmirrored); nullopt for static artwork.
    [[nodiscard]] std::optional<RoomSprite> frameSprite(Vec2 position) const;

    // Session snapshots.
    struct State {
        AnimationChannels::State channels;
        friend bool operator==(const State&, const State&) = default;
    };
    [[nodiscard]] State captureState() const { return {channels_.captureState()}; }
    // The playback a captured state describes, checked against the animations; `what` names the
    // owner in messages. InvalidData if it does not fit.
    [[nodiscard]] Result<ArtworkAnimation> restored(const State& state, std::string_view what) const;

private:
    [[nodiscard]] Status requireAnimated(std::string_view operation, std::string_view what) const;

    std::shared_ptr<const ObjectAnimationSet> animations_;
    AnimationChannels channels_;
};

} // namespace schuimm::room

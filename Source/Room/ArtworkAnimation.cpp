#include "Room/ArtworkAnimation.h"

#include "Core/Common/Assert.h"
#include "Core/Common/StringBuilder.h"

#include <utility>

namespace schuimm::room {

RoomSprite frameSprite(ActorRenderState state)
{
    return {std::move(state.image), state.source, state.destination, state.flipX, nullptr};
}

ArtworkAnimation::ArtworkAnimation(std::shared_ptr<const ObjectAnimationSet> animations)
    : animations_(std::move(animations))
{
    if (!animations_) return;
    // Validated when loading: the default animation exists.
    animation_ = animations_->defaultAnimation;
    const animation::AnimationClipRef* clip = animations_->find(animation_);
    SCHUIMM_ASSERT(clip != nullptr, "the default animation is validated when the scene is loaded");
    if (clip != nullptr) player_.play(*clip);
}

void ArtworkAnimation::reportChange(std::uint64_t before, const PlaybackReporter& reporter) noexcept
{
    if (player_.playbackGeneration() == before || reportedGeneration_ == before) return;
    reportedGeneration_ = before;
    if (reporter.events != nullptr) reporter.events->playbackEnded(reporter.handle, false, before, PlaybackOutcome::Replaced);
}

animation::AdvanceResult ArtworkAnimation::update(std::uint64_t ticks, const PlaybackReporter& reporter) noexcept
{
    const animation::AdvanceResult result = player_.advance(ticks);
    if (result.finished) {
        reportedGeneration_ = player_.playbackGeneration();
        if (reporter.events != nullptr) {
            reporter.events->playbackEnded(reporter.handle, false, player_.playbackGeneration(), PlaybackOutcome::Finished);
        }
    }
    return result;
}

Status ArtworkAnimation::requireAnimated(std::string_view operation, std::string_view what) const
{
    if (animations_) return {};
    return makeError(ErrorCode::InvalidState, concat(what, " has no animations (", operation, " needs animations)"));
}

Status ArtworkAnimation::play(std::string_view name, const PlaybackReporter& reporter, std::string_view what)
{
    if (auto status = requireAnimated("playing an animation", what); !status) return status;
    const animation::AnimationClipRef* clip = animations_->find(name);
    if (clip == nullptr) return makeError(ErrorCode::NotFound, concat(what, " has no animation '", name, "'"));
    const std::uint64_t before = player_.playbackGeneration();
    player_.play(*clip);
    reportChange(before, reporter);
    animation_ = std::string(name);
    return {};
}

Status ArtworkAnimation::restart(const PlaybackReporter& reporter, std::string_view what)
{
    if (auto status = requireAnimated("restarting an animation", what); !status) return status;
    const std::uint64_t before = player_.playbackGeneration();
    player_.restart();
    reportChange(before, reporter);
    return {};
}

Status ArtworkAnimation::pause(std::string_view what)
{
    if (auto status = requireAnimated("pausing an animation", what); !status) return status;
    player_.pause();
    return {};
}

Status ArtworkAnimation::resume(std::string_view what)
{
    if (auto status = requireAnimated("resuming an animation", what); !status) return status;
    player_.resume();
    return {};
}

Status ArtworkAnimation::stop(const PlaybackReporter& reporter, std::string_view what)
{
    if (auto status = requireAnimated("stopping an animation", what); !status) return status;
    const std::uint64_t before = player_.playbackGeneration();
    player_.stop();
    reportChange(before, reporter);
    return {};
}

std::optional<RoomSprite> ArtworkAnimation::frameSprite(Vec2 position) const
{
    if (!player_.hasClip()) return std::nullopt;
    return room::frameSprite(makeActorRenderState(player_.currentFrame(), position, 1.0f, false));
}

ArtworkAnimation::State ArtworkAnimation::captureState() const
{
    return {animation_, player_.state(), clock_.remainder(), reportedGeneration_};
}

Result<ArtworkAnimation> ArtworkAnimation::restored(const State& state, std::string_view what) const
{
    const auto fail = [&](std::string_view message) { return makeError(ErrorCode::InvalidData, concat(what, ": ", message)); };
    animation::AnimationClipRef clip;
    if (animations_) {
        if (state.playback.hasClip || !state.animation.empty()) {
            const animation::AnimationClipRef* found = animations_->find(state.animation);
            if (found == nullptr) return fail(concat("no animation '", state.animation, "'"));
            if (state.playback.hasClip) clip = *found;
        }
    } else if (!state.animation.empty() || state.playback != animation::AnimationPlayer::State{} || state.reportedGeneration != 0) {
        // (Its clock runs with the scene all the same: the remainder is kept.)
        return fail("static artwork has no animation state");
    }
    ArtworkAnimation result;
    result.animations_ = animations_;
    if (!result.clock_.restoreRemainder(state.clockRemainder)) return fail("invalid animation clock");
    if (!result.player_.restoreState(clip, state.playback)) return fail("the animation state does not fit its clip");
    result.animation_ = state.animation;
    result.reportedGeneration_ = state.reportedGeneration;
    return result;
}

} // namespace schuimm::room

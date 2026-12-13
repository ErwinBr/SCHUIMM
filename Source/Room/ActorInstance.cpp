#include "Room/ActorInstance.h"

#include "Core/Common/StringBuilder.h"
#include "Core/Common/Assert.h"
#include "Core/Common/GeometryPredicates.h"
#include "Room/Perspective.h"
#include "Script/Runtime/EntityHandles.h"

#include <cmath>
#include <algorithm>
#include <utility>

namespace schuimm::room {

namespace {

Status checkPosition(Vec2 position)
{
    const auto valid = [](float c) { return std::isfinite(c) && std::fabs(c) <= maxActorCoordinate; };
    if (!valid(position.x) || !valid(position.y)) {
        return makeError(ErrorCode::InvalidArgument,
                         concat("actor position (", position.x, ", ", position.y, ") must be finite and within ",
                                static_cast<double>(maxActorCoordinate), " pixels of the origin"));
    }
    return {};
}

Status checkRange(float value, double minimum, double maximum, std::string_view what)
{
    if (!(static_cast<double>(value) >= minimum) || !(static_cast<double>(value) <= maximum)) {
        return makeError(ErrorCode::InvalidArgument,
                         concat("actor ", what, " ", value, " must be from ", minimum, " to ", maximum));
    }
    return {};
}

} // namespace

ActorConfiguration defaultActorConfiguration(const ActorResource& resource, Vec2 position)
{
    ActorConfiguration configuration{position,        resource.defaultFacing, resource.defaultAnimation, resource.defaultScale,
                                     true,            std::nullopt, resource.interactive};
    configuration.lightMapEnabled = resource.lightMapEnabled;
    return configuration;
}

ActorConfiguration placementConfiguration(const ActorPlacement& placement, const ActorResource& resource)
{
    ActorConfiguration configuration = defaultActorConfiguration(resource, placement.position);
    if (placement.lightMapEnabled) configuration.lightMapEnabled = *placement.lightMapEnabled;
    if (placement.facing) configuration.facing = *placement.facing;
    if (placement.animation) configuration.animation = *placement.animation;
    if (placement.scale) configuration.baseScale = *placement.scale;
    if (placement.visible) configuration.visible = *placement.visible;
    if (placement.name) configuration.name = placement.name;
    if (placement.interactive) configuration.interactive = *placement.interactive;
    if (placement.walkSpeed) configuration.walkSpeed = *placement.walkSpeed;
    return configuration;
}

Result<std::unique_ptr<ActorInstance>> ActorInstance::create(std::string id, std::shared_ptr<const ActorResource> resource,
                                                            const ActorConfiguration& configuration,
                                                            Perspective perspective)
{
    if (!resource) return makeError(ErrorCode::InvalidArgument, concat("actor '", id, "': no actor resource"));
    const auto prefix = [&id](const Error& error) {
        return makeError(error.code, concat("actor '", id, "': ", error.message));
    };
    if (auto status = checkPosition(configuration.position); !status) return prefix(status.error());
    if (auto status = checkRange(configuration.baseScale, minActorScale, maxActorScale, "scale"); !status) {
        return prefix(status.error());
    }
    if (configuration.walkSpeed) {
        if (!resource->movement) {
            return makeError(ErrorCode::InvalidState,
                             concat("actor '", id, "': a walk speed is set, but actor '", resource->id, "' cannot walk"));
        }
        if (auto status = checkRange(*configuration.walkSpeed, minWalkSpeed, maxWalkSpeed, "walk speed"); !status) {
            return prefix(status.error());
        }
    }
    auto clip = resource->resolve(configuration.animation, configuration.facing);
    if (!clip) return prefix(clip.error());
    return std::unique_ptr<ActorInstance>(new ActorInstance(std::move(id), script::allocateEntityHandle(),
                                                            std::move(resource), configuration, std::move(*clip),
                                                            std::move(perspective)));
}

ActorInstance::ActorInstance(std::string id, script::ObjectRef handle, std::shared_ptr<const ActorResource> resource,
                             const ActorConfiguration& configuration, ResolvedActorClip clip,
                             Perspective perspective)
    : id_(std::move(id))
    , name_(configuration.name.value_or(resource->displayName.value_or(id_)))
    , handle_(handle)
    , resource_(std::move(resource))
    , position_(configuration.position)
    , facing_(configuration.facing)
    , visible_(configuration.visible)
    , interactive_(configuration.interactive)
    , pauseable_(resource_ ? resource_->pauseable : true)
    , baseScale_(configuration.baseScale)
    , perspectiveScaling_(resource_->perspectiveScale)
    , lightMapEnabled_(configuration.lightMapEnabled)
    , perspective_(std::move(perspective))
    , channels_(resource_->channels)
    , walkSpeed_(configuration.walkSpeed.value_or(resource_->movement ? resource_->movement->speed : 0.0f))
{
    (void)channels_.select(0, configuration.animation, channelClip(std::move(clip)), AnimationChannels::Selection::Play, {});
}

Status ActorInstance::setPosition(Vec2 position)
{
    if (auto status = checkPosition(position); !status) return status;
    stopWalking(); // Stale waypoints must not pull the actor back.
    position_ = position;
    return {};
}

ActorInstance::State ActorInstance::captureState() const
{
    State state;
    state.name = name_;
    state.position = position_;
    state.facing = facing_;
    state.visible = visible_;
    state.interactive = interactive_;
    state.pauseable = pauseable_;
    state.baseScale = baseScale_;
    state.perspectiveScaling = perspectiveScaling_;
    state.walkSpeed = walkSpeed_;
    state.lightMapEnabled = lightMapEnabled_;
    state.channels = channels_.captureState();
    state.animationSelection = animationSelection_;
    state.movement = movement_.state();
    state.depth = depth_.state();
    state.appearance = appearance_;
    return state;
}

Status ActorInstance::restoreState(const State& state)
{
    const auto fail = [&](std::string message) {
        return makeError(ErrorCode::InvalidData, concat("actor '", id_, "': ", message));
    };
    if (auto status = checkPosition(state.position); !status) return fail(status.error().message);
    if (static_cast<std::size_t>(state.facing) >= facingCount) return fail("unknown facing");
    if (auto status = checkRange(state.baseScale, minActorScale, maxActorScale, "scale"); !status) {
        return fail(status.error().message);
    }
    if (canWalk()) {
        if (auto status = checkRange(state.walkSpeed, minWalkSpeed, maxWalkSpeed, "walk speed"); !status) {
            return fail(status.error().message);
        }
    } else if (state.walkSpeed != walkSpeed_) {
        return fail("an actor that cannot walk has no walk speed of its own");
    }
    // The animation for the saved facing: base must have its clip; another channel has none
    // exactly when the animation has no clip for that facing (it was cleared by turning).
    const auto resolve = [&](std::size_t index, std::string_view name) -> Result<ChannelClip> {
        const auto found = resource_->animations.find(name);
        if (found == resource_->animations.end()) {
            return makeError(ErrorCode::InvalidData, concat("no animation '", name, "'"));
        }
        auto clip = resource_->resolve(name, state.facing);
        if (!clip) {
            if (index == 0) return std::unexpected(clip.error());
            return ChannelClip{{}, false, found->second.end};
        }
        return channelClip(std::move(*clip));
    };
    auto channels = channels_.restored(state.channels, resolve);
    if (!channels) return fail(channels.error().message);
    if (!channels->base().player.hasClip()) return fail("base has no clip");
    if (!MovementController::valid(state.movement, maxActorCoordinate)) return fail("invalid movement");
    if (state.movement.status == MovementStatus::Moving) {
        if (!canWalk()) return fail("an actor that cannot walk is walking");
        // A walking actor stands where its walk is (a cancelled or completed walk says nothing
        // of where the actor has been put since).
        MovementController walk;
        walk.restore(state.movement);
        if (distance(walk.position(), state.position) > geometryTolerance) return fail("a walking actor is not on its path");
    }
    if (!EntityDepth::valid(state.depth, false, state.position.y)) return fail("invalid depth");
    if (auto status = checkAppearance(state.appearance, appearanceCapabilities(), concat("actor '", id_, "'")); !status) {
        return status;
    }
    name_ = state.name;
    position_ = state.position;
    facing_ = state.facing;
    visible_ = state.visible;
    interactive_ = state.interactive;
    pauseable_ = state.pauseable;
    depth_.restore(state.depth);
    appearance_ = state.appearance;
    baseScale_ = state.baseScale;
    perspectiveScaling_ = state.perspectiveScaling;
    walkSpeed_ = state.walkSpeed;
    lightMapEnabled_ = state.lightMapEnabled;
    channels_ = std::move(*channels);
    animationSelection_ = state.animationSelection;
    movement_.restore(state.movement);
    pendingIdle_ = false;
    return {};
}

Status ActorInstance::setBaseScale(float scale)
{
    if (auto status = checkRange(scale, minActorScale, maxActorScale, "scale"); !status) return status;
    baseScale_ = scale;
    return {};
}

float ActorInstance::perspectiveScale() const noexcept
{
    return perspectiveScaling_ ? perspective_.scale(position_) : 1.0f;
}

float ActorInstance::effectiveScale() const noexcept
{
    // Both factors are within [0.001, 1000] (validated), so the product is in [1e-6, 1e6].
    return static_cast<float>(static_cast<double>(baseScale_) * static_cast<double>(perspectiveScale()));
}

Status ActorInstance::setWalkSpeed(float speed)
{
    if (!canWalk()) {
        return makeError(ErrorCode::InvalidState, concat("actor '", id_, "' (resource '", resource_->id, "') cannot walk"));
    }
    if (auto status = checkRange(speed, minWalkSpeed, maxWalkSpeed, "walk speed"); !status) return status;
    walkSpeed_ = speed;
    return {};
}

void ActorInstance::endWalk(MovementOutcome outcome)
{
    if (!movement_.isMoving()) return;
    const MovementRequestId request = movement_.state().request;
    movement_.cancel();
    if (events_ != nullptr) events_->movementEnded(handle_, request, outcome);
}

bool ActorInstance::control(std::size_t channel, Control control) noexcept
{
    if (channel == 0) settleIdle();
    const std::uint64_t before = channels_.channel(channel).player.playbackGeneration();
    switch (control) {
    case Control::Restart: channels_.restart(channel, reporter()); break;
    case Control::Pause: channels_.pause(channel); break;
    case Control::Resume: channels_.resume(channel); break;
    case Control::Stop: channels_.stop(channel, reporter()); break;
    }
    // Restarting or stopping base is an explicit request (Speech.cpp watches animationSelection).
    if (channel == 0 && channels_.base().player.playbackGeneration() != before) ++animationSelection_;
    return true;
}

Status ActorInstance::control(std::string_view channel, Control control)
{
    const auto index = channels_.require(channel, concat("actor '", id_, "'"));
    if (!index) return std::unexpected(index.error());
    (void)this->control(*index, control);
    return {};
}

Result<std::uint32_t> ActorInstance::animationSpeed(std::string_view channel) const
{
    const auto index = channels_.require(channel, concat("actor '", id_, "'"));
    if (!index) return std::unexpected(index.error());
    return channels_.channel(*index).player.speed();
}

Status ActorInstance::setAnimationSpeed(std::string_view channel, std::uint32_t units)
{
    const auto index = channels_.require(channel, concat("actor '", id_, "'"));
    if (!index) return std::unexpected(index.error());
    channels_.setSpeed(*index, units);
    return {};
}

Status ActorInstance::restartAnimation(std::string_view channel)
{
    return control(channel, Control::Restart);
}

Status ActorInstance::pauseAnimation(std::string_view channel)
{
    return control(channel, Control::Pause);
}

Status ActorInstance::resumeAnimation(std::string_view channel)
{
    return control(channel, Control::Resume);
}

Status ActorInstance::stopAnimation(std::string_view channel)
{
    return control(channel, Control::Stop);
}

void ActorInstance::stopWalking()
{
    settleIdle();
    if (!movement_.isMoving()) return;
    endWalk(MovementOutcome::Stopped);
    // The idle animation was checked for every facing of the walk when it was accepted.
    const Status idle = changeAnimation(resource_->movement->idleAnimation, facing_, AnimationChannels::Selection::Continue);
    SCHUIMM_ASSERT(idle.has_value(), "the idle animation resolves for every facing of an accepted walk");
}

void ActorInstance::beginWalk(MovementRequestId request, Vec2 requested, Vec2 resolved, std::vector<Vec2> path,
                              Facing facing, MovementMode mode)
{
    const bool newRequest = movement_.state().request != request;
    if (newRequest) endWalk(MovementOutcome::Replaced);
    movement_.start(request, requested, resolved, std::move(path), mode);
    // A new request starts locomotion. Replanning an active request keeps an unchanged clip
    // as it is, just like turning at a waypoint. After an arrival whose idle is still pending
    // the walk clip is still playing: the same clip continues (continuous walking).
    pendingIdle_ = false;
    const Status walk = changeAnimation(resource_->movement->walkAnimation, facing,
                                        newRequest ? AnimationChannels::Selection::Play : AnimationChannels::Selection::Continue);
    SCHUIMM_ASSERT(walk.has_value(), "the walk animation was checked for every facing of the walk");
    if (newRequest) channels_.resume(0);
}

void ActorInstance::completeWalk(MovementRequestId request, Vec2 requested, Vec2 resolved, MovementMode mode)
{
    const bool wasWalking = movement_.isMoving();
    if (movement_.state().request != request) endWalk(MovementOutcome::Replaced);
    movement_.completeImmediately(request, requested, resolved, mode);
    if (events_ != nullptr) events_->movementEnded(handle_, request, MovementOutcome::Completed);
    // Like an arrival: the walk clip goes on until the idle settles (an idle already pending stays).
    if (wasWalking) pendingIdle_ = true;
}

void ActorInstance::settleIdle() noexcept
{
    if (!pendingIdle_) return;
    pendingIdle_ = false;
    // The idle animation was checked for every facing of the walk when it was accepted.
    const Status idle = changeAnimation(resource_->movement->idleAnimation, facing_, AnimationChannels::Selection::Continue);
    SCHUIMM_ASSERT(idle.has_value(), "the idle animation resolves for every facing of an accepted walk");
}

void ActorInstance::advanceMovement(double seconds)
{
    if (!movement_.isMoving()) return;
    const ActorMovementConfig& config = *resource_->movement;
    const Perspective* perspective = config.perspectiveSpeed && perspective_.active() ? &perspective_ : nullptr;
    const MovementController::Step step = movement_.advance(seconds, static_cast<double>(walkSpeed_), perspective);
    position_ = step.position;
    if (step.arrived) {
        if (events_ != nullptr) events_->movementEnded(handle_, movement_.state().request, MovementOutcome::Completed);
        // Face the way the last segment was walked, even if it was entered and finished within this
        // update (so the final facing does not depend on the update rate).
        // The walk clip turns there and plays on; the idle animation is selected once the frame's
        // scripts had their chance to walk on (settleIdle).
        Facing facing = facing_;
        if (step.lastDirection) facing = facingFromDirection(*step.lastDirection).value_or(facing_);
        const Status walk = changeAnimation(config.walkAnimation, facing, AnimationChannels::Selection::Continue);
        SCHUIMM_ASSERT(walk.has_value(), "the walk animation was checked for every facing of the walk");
        pendingIdle_ = true;
    } else if (step.segmentChanged) {
        if (const auto facing = facingFromDirection(movement_.segmentDirection())) {
            const Status walk = changeAnimation(config.walkAnimation, *facing, AnimationChannels::Selection::Continue);
            SCHUIMM_ASSERT(walk.has_value(), "the walk animation was checked for every facing of the walk");
        }
    }
}

Status ActorInstance::changeAnimation(std::string_view name, Facing facing, AnimationChannels::Selection selection)
{
    // Resolve the whole combination first: nothing changes unless it resolves.
    auto clip = resource_->resolve(name, facing);
    if (!clip) return std::unexpected(clip.error());
    // `name` may refer to base's animation itself (setFacing): compare before selecting.
    const bool otherAnimation = name != channels_.base().animation;
    const bool turned = facing != facing_;
    pendingIdle_ = false; // Whatever was pending, this animation is the one selected now.
    facing_ = facing;
    // preserve_phase: the same animation continuing on another clip (turning, a walk changing
    // direction, a new walk after an arrival) keeps its normalised phase when it is playing or
    // paused, as the other channels do (AnimationChannels::retarget), instead of starting the new
    // clip from its beginning. Play continues an active playback of the same animation anyway
    // (select), so this holds for both kinds of request.
    const animation::AnimationPlayer& base = channels_.base().player;
    if (!otherAnimation && clip->preservePhase && base.hasClip() &&
        clip->clip != base.clip() &&
        (base.status() == animation::PlaybackStatus::Playing || base.status() == animation::PlaybackStatus::Paused)) {
        channels_.retarget(0, channelClip(std::move(*clip)), reporter());
        if (turned) refaceChannels();
        return {};
    }
    // A different clip starts from its beginning; for the same clip, Play and Request restart it
    // only if it is stopped or finished and leave it untouched if it is playing or paused, except
    // that an explicit Request for another logical animation is a playback of its own
    // (AnimationChannels::select). A walk starting (Play) or idling (Continue) on a clip shared
    // with the animation before it goes on without a restart.
    const bool started = channels_.select(0, name, channelClip(std::move(*clip)), selection, reporter());
    // A new logical request: another animation, or the same one explicitly played again. A
    // facing change (same animation, perhaps another clip) is not one.
    if (otherAnimation || (selection != AnimationChannels::Selection::Continue && started)) ++animationSelection_;
    if (turned) refaceChannels();
    return {};
}

void ActorInstance::refaceChannels()
{
    for (std::size_t i = 1; i < channels_.size(); ++i) {
        const AnimationChannels::Channel& channel = channels_.channel(i);
        if (channel.animation.empty()) continue;
        // An animation without a clip for this facing stops on this channel (turning never fails).
        auto clip = resource_->resolve(channel.animation, facing_);
        channels_.retarget(i, clip ? channelClip(std::move(*clip)) : ChannelClip{}, reporter());
    }
}

// The public animation requests cancel a walk once they succeed: an explicit request owns the
// animation from then on (the walk would otherwise change it again at its next waypoint).
Status ActorInstance::setAnimation(std::string_view name, Facing facing)
{
    auto status = changeAnimation(name, facing, AnimationChannels::Selection::Continue);
    if (status) endWalk(MovementOutcome::Stopped);
    return status;
}

Status ActorInstance::setFacing(Facing facing)
{
    // A pending idle settles in the new facing (an approach ends idle, facing its target).
    const std::string& animation = pendingIdle_ ? resource_->movement->idleAnimation : channels_.base().animation;
    auto status = changeAnimation(animation, facing, AnimationChannels::Selection::Continue);
    if (status) endWalk(MovementOutcome::Stopped);
    return status;
}

Status ActorInstance::playAnimation(std::string_view name, std::string_view channel)
{
    const auto index = channels_.require(channel, concat("actor '", id_, "'"));
    if (!index) return std::unexpected(index.error());
    if (*index == 0) {
        auto status = changeAnimation(name, facing_, AnimationChannels::Selection::Request);
        if (status) endWalk(MovementOutcome::Stopped);
        return status;
    }
    auto clip = resource_->resolve(name, facing_);
    if (!clip) return std::unexpected(clip.error());
    (void)channels_.select(*index, name, channelClip(std::move(*clip)), AnimationChannels::Selection::Request, reporter());
    return {};
}

const animation::Pose& ActorInstance::pose() const
{
    SCHUIMM_ASSERT(isRigged(), "only a rigged actor has a pose");
    std::array<animation::PoseContribution, maxAnimationChannels> contributions{};
    const std::size_t count = channels_.contributions(contributions);
    const bool same = poseEvaluated_ && count == poseContributionCount_ &&
                      std::equal(contributions.begin(), contributions.begin() + static_cast<std::ptrdiff_t>(count),
                                 poseContributions_.begin(), [](const auto& a, const auto& b) {
                                     return a.clip == b.clip && a.position == b.position;
                                 });
    if (!same) {
        pose_.evaluate(*resource_->rig->rig, std::span(contributions.data(), count));
        poseContributions_ = contributions;
        poseContributionCount_ = count;
        poseEvaluated_ = true;
    }
    return pose_;
}

Transform2D ActorInstance::rigTransform() const noexcept
{
    const float scale = effectiveScale();
    return Transform2D::translation(position_) *
           Transform2D::scaling(flipX() ? -scale : scale, scale);
}

std::optional<RectF> ActorInstance::rigBounds() const
{
    if (!isRigged()) return std::nullopt;
    return pose().bounds(rigTransform());
}

ActorRenderState ActorInstance::renderState() const
{
    // base always has a clip (it is checked on creation, selection and restore), so something is
    // shown.
    const auto shown = channels_.shown();
    SCHUIMM_ASSERT(shown.has_value(), "an actor's base channel always has a clip");
    return makeActorRenderState(*shown->sprite, position_, effectiveScale(), shown->flipX);
}

} // namespace schuimm::room

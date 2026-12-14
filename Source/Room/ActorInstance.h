#pragma once

// A live actor: one actor resource placed in one room instance, with state of its own. Owned by
// its RoomInstance and destroyed with it; it never outlives or leaves its room (a revisit
// creates a new instance from the room's authored placement).
//
// Identity (fixed at creation, never changes): the room-local identifier from the placement, a
// runtime handle (script::ObjectRef, unique among all actors and room objects ever created, see
// Script/Runtime/EntityHandles.h) and the shared, immutable actor resource. An actor can be neither copied nor
// moved: create() hands out a unique_ptr, so an identity is never duplicated, overwritten or
// moved out of its room, and an actor's address is fixed for its whole lifetime.
//
// State (all of it here, none in the resources): ground position (room coordinates), facing,
// visibility, scale, and the playback channels with their logical animations. State changes are validated: a
// failed change leaves the actor exactly as it was.
//
//   * setAnimation(name, facing) changes both at once: the combination is resolved first and the
//     actor changes only if it resolves (so idle-south -> walk-north works even when idle has no
//     north clip and walk no south clip). The same clip (perhaps with different mirroring)
//     continues untouched, whatever its playback status; a different clip starts from its
//     beginning. Movement code should use this.
//   * setFacing(facing) is setAnimation(current animation, facing).
//   * playAnimation(name) is setAnimation(name, current facing), except that it also restarts the
//     resolved clip if that clip is stopped or finished ("play this"): a finished wave plays again.
//     A clip that is playing or paused continues untouched.
//   * animationSelection() identifies the current logical animation request, independently of
//     its directional clip: it changes when another animation is selected (by a script or by a
//     walk), when the same animation is explicitly restarted (playAnimation of a stopped or
//     finished clip, restartAnimation) or stopped (stopAnimation). A facing change keeps it
//     (the clip, and with it the player's playbackGeneration(), may change), and so does a
//     request of the animation that is already playing (a no-op). Speech uses it to tell whether
//     the talking animation it selected is still the latest request.
//   * Visibility affects drawing and hit testing. Invisible actors keep animating.
//   * update(flicks) advances playback; nothing else does (drawing is read-only).

#include "Animation/AnimationPlayer.h"
#include "Animation/AnimationTime.h"
#include "Core/Common/Transform2D.h"
#include "Room/AnimationChannels.h"
#include "Room/RoomEvents.h"
#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"
#include "Core/Common/StringBuilder.h"
#include "Room/ActorMovement.h"
#include "Room/ActorRenderState.h"
#include "Room/ActorResource.h"
#include "Room/EntityAppearance.h"
#include "Room/EntityDepth.h"
#include "Room/Facing.h"
#include "Room/Perspective.h"
#include "Room/RoomResource.h"
#include "Script/Runtime/Value.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>
#include <memory>
#include <string>
#include <string_view>

namespace schuimm::room {

// Positions are limited like room coordinates (2^20 pixels from the origin).
inline constexpr float maxActorCoordinate = 1048576.0f;

struct ActorConfiguration {
    Vec2 position;
    Facing facing = Facing::South;
    std::string animation;
    Vec2 scale{1.0f, 1.0f}; // The manual scale (Appearance::scale).
    bool visible = true;
    std::optional<float> walkSpeed; // Defaults to the resource's movement speed.
    bool interactive = true;
    std::optional<std::string> name{};
    bool lightMapEnabled = true;
};

// The configuration an actor starts with when nothing overrides it: the resource's defaults.
[[nodiscard]] ActorConfiguration defaultActorConfiguration(const ActorResource& resource, Vec2 position);
// A placement's configuration: its own values, the resource's defaults for the rest.
[[nodiscard]] ActorConfiguration placementConfiguration(const ActorPlacement& placement, const ActorResource& resource);

class ActorInstance {
public:
    // Validates `configuration` (position, scale, and that the animation resolves for the facing),
    // allocates a fresh handle and starts the animation.
    // `perspective` is the room's scale map (none outside a room or in a room without one); a
    // linear map must outlive the actor (the RoomInstance holds the room resource).
    [[nodiscard]] static Result<std::unique_ptr<ActorInstance>> create(std::string id,
                                                                       std::shared_ptr<const ActorResource> resource,
                                                                       const ActorConfiguration& configuration,
                                                                       Perspective perspective = {});

    ActorInstance(ActorInstance&&) = delete;
    ActorInstance(const ActorInstance&) = delete;
    ActorInstance& operator=(const ActorInstance&) = delete;
    ActorInstance& operator=(ActorInstance&&) = delete;

    // --- Identity ------------------------------------------------------------------------------
    [[nodiscard]] const std::string& id() const noexcept { return id_; }
    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    void setName(std::string_view name) { name_ = name; }
    [[nodiscard]] script::ObjectRef handle() const noexcept { return handle_; }
    [[nodiscard]] const ActorResource& resource() const noexcept { return *resource_; }
    [[nodiscard]] const std::shared_ptr<const ActorResource>& sharedResource() const noexcept { return resource_; }

    // --- State ---------------------------------------------------------------------------------
    [[nodiscard]] Vec2 position() const noexcept { return position_; }
    // Places the actor directly (anywhere, walkable or not). InvalidArgument for non-finite
    // coordinates or ones beyond maxActorCoordinate. Cancels a walk: the actor stops there and
    // selects its idle animation.
    [[nodiscard]] Status setPosition(Vec2 position);

    [[nodiscard]] Facing facing() const noexcept { return facing_; }
    // NotFound if the current animation has no clip for `facing` (state unchanged).
    [[nodiscard]] Status setFacing(Facing facing);
    // Animation and facing together; NotFound (state unchanged) unless the pair resolves.
    [[nodiscard]] Status setAnimation(std::string_view name, Facing facing);

    [[nodiscard]] bool visible() const noexcept { return visible_; }
    void setVisible(bool visible) noexcept { visible_ = visible; }
    [[nodiscard]] bool interactive() const noexcept { return interactive_; }
    void setInteractive(bool interactive) noexcept { interactive_ = interactive; }
    // Whether the actor freezes while the game is paused: its resource's value, replaced by
    // set_pauseable. Independent of the room's pauseability.
    [[nodiscard]] bool pauseable() const noexcept { return pauseable_; }
    void setPauseable(bool pauseable) noexcept { pauseable_ = pauseable; }
    // Depth (EntityDepth.h): the ground y, or an explicit depth (the placement's `depth`,
    // set_depth) that moving keeps. Actors have no depth lines.
    [[nodiscard]] float depth() const noexcept { return depth_.reference(false, position_.y); }
    [[nodiscard]] Status setDepth(float depth) { return depth_.set(depth, false, position_.y, concat("actor '", id_, "'")); }
    // Projection and appearance (EntityAppearance.h): parallax, zoom factor, opacity, tint, the
    // manual scale and a whole-actor rotation about the ground point (drawing only: position,
    // facing, navigation, depth and interaction points never turn); actors are never flipped by
    // hand (their animation mirrors them). The setter checks (InvalidArgument, nothing changes).
    [[nodiscard]] const Appearance& appearance() const noexcept { return appearance_; }
    [[nodiscard]] Status setAppearance(const Appearance& appearance)
    {
        if (auto status = checkAppearance(appearance, appearanceCapabilities(), concat("actor '", id_, "'")); !status) {
            return makeError(ErrorCode::InvalidArgument, status.error().message);
        }
        appearance_ = appearance;
        return {};
    }
    [[nodiscard]] static AppearanceCapabilities appearanceCapabilities() noexcept { return {.projection = true, .rotation = true}; }

    // Scale: effective = manual x perspective, per axis. The manual scale is the actor's own
    // (Appearance::scale); the perspective scale comes from the room's scale map at the actor's
    // ground point (1 without a map or when perspective scaling is off), derived on every call
    // so it never goes stale. Walking speed does not depend on either.
    [[nodiscard]] Vec2 scale() const noexcept { return appearance_.scale; }
    // InvalidArgument unless each axis is within [minManualScale, maxManualScale].
    [[nodiscard]] Status setScale(Vec2 scale);
    [[nodiscard]] float perspectiveScale() const noexcept;
    [[nodiscard]] Vec2 effectiveScale() const noexcept;
    [[nodiscard]] bool perspectiveScaling() const noexcept { return perspectiveScaling_; }
    void setPerspectiveScaling(bool enabled) noexcept { perspectiveScaling_ = enabled; }
    // Whether the room's light map lights it (Rooms.md, "Light maps"); authored, then scripts.
    [[nodiscard]] bool lightMapEnabled() const noexcept { return lightMapEnabled_; }
    void setLightMapEnabled(bool enabled) noexcept { lightMapEnabled_ = enabled; }

    // --- Movement ------------------------------------------------------------------------------
    // Walking is requested through RoomInstance::walkTo (it needs the room's navigation) or
    // RoomInstance::forceWalk (a straight line).
    //
    // Continuous walking: on arrival the walk clip keeps playing and the idle animation is only
    // pending (pendingIdle()), so that a walk requested next, in the same frame, continues the
    // clip without an idle frame or a restart. RoomInstance::settlePendingIdles selects the idle
    // animation (the adventure layer calls it once the frame's scripts have run, before drawing;
    // RoomInstance::update does it first otherwise). An explicit animation request (setAnimation,
    // playAnimation, restart/stop/pause/resume) replaces the pending idle; setFacing and
    // stopWalking settle it at once (in the new facing). Until it settles, animation() reports
    // the walk animation that is still playing: a pending idle is a decision, not a change.
    [[nodiscard]] bool canWalk() const noexcept { return resource_->movement.has_value(); }
    [[nodiscard]] const MovementState& movement() const noexcept { return movement_.state(); }
    [[nodiscard]] bool isWalking() const noexcept { return movement_.isMoving(); }
    [[nodiscard]] bool pendingIdle() const noexcept { return pendingIdle_; }
    [[nodiscard]] MovementStatus movementStatus() const noexcept { return movement_.state().status; }
    // Stops a walk where the actor is (Cancelled) and selects the idle animation; no effect when
    // not walking.
    void stopWalking();
    // Room pixels per second at perspective scale 1 (0 for an actor that cannot walk).
    [[nodiscard]] float walkSpeed() const noexcept { return walkSpeed_; }
    // InvalidArgument unless within [minWalkSpeed, maxWalkSpeed]; InvalidState if the actor cannot
    // walk. Takes effect immediately, also for a walk in progress.
    [[nodiscard]] Status setWalkSpeed(float speed);

    // --- Animation -----------------------------------------------------------------------------
    // Playback channels (AnimationChannels.h): base, which walking and the methods above use, and
    // the channels the resource declares. Every animation can play on any channel, resolved for
    // the actor's facing; turning re-resolves every channel (an animation that has no clip for
    // the new facing stops on a channel other than base, whose clip is required).
    [[nodiscard]] const AnimationChannels& channels() const noexcept { return channels_; }
    // base's logical animation and its playback.
    [[nodiscard]] const std::string& animation() const noexcept { return channels_.base().animation; }
    [[nodiscard]] const animation::AnimationPlayer& player() const noexcept { return channels_.base().player; }
    [[nodiscard]] animation::PlaybackStatus playbackStatus() const noexcept { return player().status(); }
    // Whether the actor's artwork is mirrored. Sprite artwork: the mapping of the channel whose
    // sprite is shown (AnimationChannels::mirrored), since that channel draws the whole actor. A
    // rig: base's directional mapping only. Every channel animates node properties within the
    // same rig coordinate system, so an overlay on another channel never mirrors the whole actor,
    // whatever its own mapping's flip_x (node flip_x/flip_y tracks still mirror their nodes).
    [[nodiscard]] bool flipX() const noexcept { return isRigged() ? channels_.base().flipX : channels_.mirrored(); }
    // The logical animation request's identity on base (see the class comment).
    [[nodiscard]] std::uint64_t animationSelection() const noexcept { return animationSelection_; }
    // Plays `name` on `channel`. NotFound if the actor has no such animation or channel, or the
    // animation has no clip for the current facing (nothing changes).
    // (On base, setAnimation, setFacing and playAnimation cancel a walk when they succeed: an
    // explicit animation request wins, and the walk does not override it at its next waypoint.
    // Other channels never affect walking.)
    [[nodiscard]] Status playAnimation(std::string_view name, std::string_view channel = baseChannel);
    // The controls of base, which cannot fail, and of a named channel (NotFound for an unknown
    // one). Restarting takes the newest precedence; the others keep it.
    void restartAnimation() noexcept { (void)control(0, Control::Restart); }
    void pauseAnimation() noexcept { (void)control(0, Control::Pause); }
    void resumeAnimation() noexcept { (void)control(0, Control::Resume); }
    void stopAnimation() noexcept { (void)control(0, Control::Stop); }
    [[nodiscard]] Status restartAnimation(std::string_view channel);
    [[nodiscard]] Status pauseAnimation(std::string_view channel);
    [[nodiscard]] Status resumeAnimation(std::string_view channel);
    [[nodiscard]] Status stopAnimation(std::string_view channel);
    // A channel's playback speed in fixed-point units (AnimationTime.h, AnimationPlayer.h): not a
    // request (the animation selection, walking and every playback stay); set requires
    // animation::isPlaybackSpeed(units). NotFound for an unknown channel.
    [[nodiscard]] Result<std::uint32_t> animationSpeed(std::string_view channel) const;
    [[nodiscard]] Status setAnimationSpeed(std::string_view channel, std::uint32_t units);

    // Advances every channel by flicks of animation time (AnimationTime.h). True if a playback
    // finished.
    bool update(std::uint64_t flicks) noexcept { return channels_.advance(flicks, reporter()); }
    // Advances playback by engine time (RoomInstance::update). The player keeps the exact
    // fractional position, so a frozen actor, which is not advanced, resumes where it stopped.
    bool advanceAnimation(double seconds) noexcept { return update(animation::animationFlicks(seconds)); }

    // --- Rigs ----------------------------------------------------------------------------------
    // A rigged actor (ActorResource::rig) draws its rig's nodes instead of one sprite.
    [[nodiscard]] bool isRigged() const noexcept { return resource_->isRigged(); }
    // A rigged actor's pose now: the rig's rest pose with the contributing channels' keyframe
    // clips applied in precedence order (Pose.h). Evaluated again only when a contribution (clip
    // or position) changed; evaluating allocates nothing once the buffers are sized.
    // Requires isRigged().
    [[nodiscard]] const animation::Pose& pose() const;
    // Rig space -> room space: the rig's origin on the ground point, the effective scale, and the
    // mapping's mirroring (Rigs.md, "Transforms"). Defined for every actor.
    [[nodiscard]] Transform2D rigTransform() const noexcept;
    // A rigged actor's artwork bounds in room space (every drawn node sprite); nullopt if nothing
    // is drawn.
    [[nodiscard]] std::optional<RectF> rigBounds() const;

    // The sprite shown (AnimationChannels::shown) as it is to be drawn (also when invisible:
    // callers skip those). Traditional artwork only (!isRigged()).
    [[nodiscard]] ActorRenderState renderState() const;

    // Session snapshots (Snapshots.md): the actor's own state, without its movement (restored
    // separately). Never captured with an idle pending (snapshots are taken after it settled).
    // Each channel's clip and mirroring follow from its animation and the facing.
    struct State {
        std::string name;
        Vec2 position;
        Facing facing = Facing::South;
        bool visible = true;
        bool interactive = true;
        bool pauseable = true;
        bool perspectiveScaling = true;
        float walkSpeed = 0.0f;
        bool lightMapEnabled = true;
        AnimationChannels::State channels;
        std::uint64_t animationSelection = 0;
        MovementState movement; // The walk in progress, or the last one.
        std::optional<float> depth{}; // EntityDepth::state().
        Appearance appearance{};
    };
    [[nodiscard]] State captureState() const;
    // Applies a captured state: checked first (nothing changes on failure), no events, no walk.
    [[nodiscard]] Status restoreState(const State& state);

private:
    friend class RoomInstance;

    // For RoomInstance::walkTo and forceWalk, after they validated the request.
    void beginWalk(MovementRequestId request, Vec2 requested, Vec2 resolved, std::vector<Vec2> path, Facing facing,
                   MovementMode mode = MovementMode::Navigated);
    void completeWalk(MovementRequestId request, Vec2 requested, Vec2 resolved,
                      MovementMode mode = MovementMode::Navigated);
    // Selects the pending idle animation in the current facing (no effect when none is pending).
    void settleIdle() noexcept;
    // For RoomInstance::update: moves along the path, turning and switching to idle on arrival.
    void advanceMovement(double seconds);

    // base's animation and the facing together; turning re-resolves the other channels.
    // `selection` as AnimationChannels::select: Continue for turning, walking on and idling,
    // Play for a new walk, Request for an explicit request (playAnimation).
    Status changeAnimation(std::string_view name, Facing facing, AnimationChannels::Selection selection);
    enum class Control { Restart, Pause, Resume, Stop };
    [[nodiscard]] bool control(std::size_t channel, Control control) noexcept;
    [[nodiscard]] Status control(std::string_view channel, Control control);
    // The other channels, for the facing the actor turned to.
    void refaceChannels();
    // Ends the walk in progress, if any, and reports how (RoomEvents.h).
    void endWalk(MovementOutcome outcome);
    [[nodiscard]] PlaybackReporter reporter() const noexcept { return {handle_, events_, true}; }
    [[nodiscard]] static ChannelClip channelClip(ResolvedActorClip clip) noexcept
    {
        return {std::move(clip.clip), clip.flipX, clip.end, clip.preservePhase};
    }

    ActorInstance(std::string id, script::ObjectRef handle, std::shared_ptr<const ActorResource> resource,
                  const ActorConfiguration& configuration, ResolvedActorClip clip, Perspective perspective);

    std::string id_;
    std::string name_;
    script::ObjectRef handle_;
    std::shared_ptr<const ActorResource> resource_;

    Vec2 position_;
    Facing facing_;
    bool visible_;
    bool interactive_;
    bool pauseable_;
    EntityDepth depth_;
    Appearance appearance_;
    bool perspectiveScaling_;
    bool lightMapEnabled_;
    Perspective perspective_;
    AnimationChannels channels_;
    // A rigged actor's pose and the contributions it was evaluated with.
    mutable animation::Pose pose_;
    mutable std::array<animation::PoseContribution, maxAnimationChannels> poseContributions_{};
    mutable std::size_t poseContributionCount_ = 0;
    mutable bool poseEvaluated_ = false;
    float walkSpeed_;
    MovementController movement_;
    // The room's event sink (set by RoomInstance; null outside a room).
    const RoomEventSink* events_ = nullptr;
    std::uint64_t animationSelection_ = 0;
    bool pendingIdle_ = false; // Arrived; the walk clip plays until the idle is selected.
};

} // namespace schuimm::room

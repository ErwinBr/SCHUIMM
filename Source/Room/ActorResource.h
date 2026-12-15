#pragma once

// Immutable, reusable actor definitions (*.actor.json): what an actor is and how it looks. Any
// number of actor instances, in any rooms, share one ActorResource; their state is their own
// (ActorInstance.h).
//
// The resource identifier (`id`) names the definition ("guard"). It is not an instance
// identifier: a room names each placement itself ("guard_01", "guard_02").
//
// Logical animations ("idle", "walk", ...) are names chosen by the designer; nothing in the
// engine knows any of them. Each maps facings to clips of the actor's animation resources (the
// clips are referenced, not copied):
//
//   * Directional: one mapping per facing that has artwork, plus an optional `fallback` facing
//     whose mapping is used for facings without one.
//   * Direction-independent: one mapping (`any`) for every facing.
//
// A mapping may mirror its clip horizontally (flip_x). Resolution of (animation, facing):
//   1. the explicit mapping for that facing;
//   2. the direction-independent mapping;
//   3. the mapping of the fallback facing;
//   4. otherwise an error: nothing else is ever chosen silently.

#include "Animation/AnimationResource.h"
#include "Animation/Pose.h"
#include "Animation/Rig.h"
#include "Core/Common/Error.h"
#include "Resource/AssetPath.h"
#include "Room/AnimationEnd.h"
#include "Room/Facing.h"
#include "Room/HitArea.h"
#include "Room/InteractionPoint.h"
#include "Room/SpeechStyle.h"

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::room {

inline constexpr int actorResourceVersion = 1;
// Walking speeds, room pixels per second at perspective scale 1.
inline constexpr double minWalkSpeed = 0.001;
inline constexpr double maxWalkSpeed = 100000.0;

// How an actor walks (absent for decorative actors, which then cannot walk). Animation names are
// the designer's: nothing in the engine knows "walk" or "idle".
struct ActorMovementConfig {
    float speed = 100.0f;      // Room pixels per second at perspective scale 1.
    std::string walkAnimation; // Played while walking, in the walking direction.
    std::string idleAnimation; // Selected when a walk completes or is cancelled.
    bool perspectiveSpeed = true; // Speed times the room's perspective scale at the actor's feet.

    friend bool operator==(const ActorMovementConfig&, const ActorMovementConfig&) = default;
};

struct ActorClipMapping {
    std::string resource; // Name in ActorResource::animationResources; empty for a rigged actor.
    std::string clipName; // The clip's name, or a rigged actor's clip file (*.clip.json).
    bool flipX = false;
    animation::AnimationClipRef clip; // Resolved when the resource is loaded.
};

struct ActorAnimation {
    AnimationEnd end = AnimationEnd::Hold; // on_finish.
    // preserve_phase: turning to another clip of this animation keeps the normalised phase of a
    // playing or paused playback (AnimationChannels::retarget) instead of its frame position
    // (other channels) or restarting it (base).
    bool preservePhase = false;
    std::array<std::optional<ActorClipMapping>, facingCount> directions;
    std::optional<ActorClipMapping> any;
    std::optional<Facing> fallback; // Has an explicit mapping in `directions`.
};

struct ActorAnimationResource {
    AssetPath path;
    std::shared_ptr<const animation::AnimationResource> resource;
};

// A rigged actor's rig and every keyframe clip its animations name, each bound to the rig once
// when the actor resource is loaded (a clip that does not fit the rig fails the actor then).
struct ActorRig {
    AssetPath path;
    std::shared_ptr<const animation::Rig> rig;
    std::map<AssetPath, std::shared_ptr<const animation::BoundClip>> clips; // By clip file.
};

struct ResolvedActorClip {
    animation::AnimationClipRef clip;
    bool flipX = false;
    AnimationEnd end = AnimationEnd::Hold;
    bool preservePhase = false;
};

// Animation resources, and animations, of one actor: enforced by the JSON loader and the compiled
// reader.
inline constexpr std::size_t maxActorEntries = 4096;

struct ActorResource {
    std::string id;
    // The actor's script source (.sch): its "actor:" declaration is the behaviour of every actor
    // using this resource, found in the game program by this path.
    std::optional<AssetPath> script;
    // Either sprite animation resources (traditional artwork), or a rig.
    std::map<std::string, ActorAnimationResource, std::less<>> animationResources;
    std::optional<ActorRig> rig;
    std::map<std::string, ActorAnimation, std::less<>> animations;
    std::string defaultAnimation; // Plays on base.
    // Declared playback channels besides base (AnimationChannels.h); every animation can play on
    // any channel.
    std::vector<std::string> channels;
    Facing defaultFacing = Facing::South;
    // The manual scale a placement starts with unless it sets its own (EntityAppearance.h; each
    // axis from 0.001 to 1000, so with a scale map's [0.001, 1000] the effective scale stays
    // within [1e-6, 1e6]: finite, and never zero).
    Vec2 defaultScale{1.0f, 1.0f};
    // Whether the room's scale map scales the actor (its effective scale is manual x perspective).
    bool perspectiveScale = true;
    // Whether the room's light map lights actors of this resource (a placement may override it).
    bool lightMapEnabled = true;
    std::optional<ActorMovementConfig> movement;
    bool interactive = true;
    // Whether actors of this resource freeze while the game is paused (independent of the room).
    bool pauseable = true;
    std::optional<HitArea> hitArea = std::nullopt;
    std::array<InteractionPoint, facingCount> interaction{}; // Indexed by the target's facing.
    SpeechStyle speech{};

    std::optional<std::string> displayName{};

    [[nodiscard]] bool isRigged() const noexcept { return rig.has_value(); }
    [[nodiscard]] bool hasAnimation(std::string_view name) const { return animations.find(name) != animations.end(); }

    // The clip for `animation` facing `facing` (the resolution order above). NotFound names the
    // actor, the animation and the facing.
    [[nodiscard]] Result<ResolvedActorClip> resolve(std::string_view animation, Facing facing) const;

    // Calls `visit` with every sprite an actor of this resource can show, and where it comes from
    // ("Actors/Hero/hero.anim.json: clips.idle.frames[0]", "...rig.json: nodes.head", "...clip.json:
    // sprites[1]"): every frame of every clip of its animation resources, or its rig's rest sprites
    // and every sprite of its keyframe clips. Stops at the first error `visit` returns.
    [[nodiscard]] Status forEachSprite(
        const std::function<Status(const animation::SpriteDefinition& sprite, std::string_view where)>& visit) const;
};

} // namespace schuimm::room

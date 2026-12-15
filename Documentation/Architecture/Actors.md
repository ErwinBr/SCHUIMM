# Actors

Actors are the figures of an adventure: the player character, other people, animated things.
This document covers:
- the actor resource format;
- how rooms place actors;
- how actor instances live and die with their room;
- how their animation is chosen, advanced and drawn.

The code is in `Source/Room` (library `schuimm_room`), on top of [Animation.md](Animation.md).
Drawing is in `Source/RoomGraphics`.

## Principles

- **Actor resources define what actors are**: appearance, animations, defaults and their script.
- **Room resources define where and how actors appear**: placements.
- **Actor scripts define how actors behave.** Each actor runs the handlers of its resource's
  script with private state.
- **Actor instances hold temporary, room-scoped runtime state.**
- **Room instances own their actors and control their lifetime.**
- **Global variables provide designer-controlled gameplay continuity** across rooms.
- **Session snapshots (and later saved games) restore runtime state** rather than perform ordinary room initialisation.

## Separate concepts

| | What it is | Mutable | Shared |
|---|---|---|---|
| `AnimationResource` | clips and frames ([Animation.md](Animation.md)) | no | by every actor resource that references it |
| `ActorResource` (`Room/ActorResource.h`) | what an actor is: animations, facing mappings, defaults, script reference | no | by every instance, in every room |
| `ActorPlacement` (`Room/RoomResource.h`) | where and how an actor appears in one room | no | part of the room resource |
| `ActorInstance` (`Room/ActorInstance.h`) | a live actor: identity, position, facing, visibility, scale, animation and playback | yes | no |
| `RoomInstance` | owns the room's actors, next to its room objects | yes | no |

Actors are not room objects. `ActorInstance` does not derive from `RoomObject`, and there is no
entity hierarchy or ECS.

## The actor resource format, version 1

A complete example is
[`walker.actor.json`](../../Applications/ActorDemo/Assets/Actors/Walker/walker.actor.json). All
its clips and images are in the same folder.

```json
{
    "version": 1,
    "id": "walker",
    "script": "Actors/Walker/walker.sch",
    "animation_resources": { "main": "Actors/Walker/walker.anim.json" },
    "animations": {
        "idle": {
            "south": { "resource": "main", "clip": "idle_south" },
            "north": { "resource": "main", "clip": "idle_north" },
            "west": { "resource": "main", "clip": "idle_west" },
            "east": { "resource": "main", "clip": "idle_west", "flip_x": true },
            "fallback": "south"
        },
        "wave": { "south": { "resource": "main", "clip": "wave_south" }, "fallback": "south" }
    },
    "default_animation": "idle",
    "default_facing": "south",
    "default_scale": 2.0
}
```

| Property | Type | Rules |
|---|---|---|
| `version` | integer, **required** | must be `1` (formats are provisional before release: [ResourceFormats.md](ResourceFormats.md)) |
| `id` | identifier, **required** | names the actor *definition*, not an instance |
| `speech` | object | how its actors speak: optional `font`, `color`, `outline_color`, `outline_width`, `offset` (from the ground point, scaled with the actor) `animation` (an animation of this resource, played while speaking; the actor returns to idle when the line ends unless a walk or another animation took over) and `channel` (with `animation`: `"base"`, the default, or a declared channel the talking plays on, stopped again at the line's end, whatever base does). Anything left out comes from the game ([Speech.md](Speech.md#talking-animations)) |
| `name` | string | initial display name used when a placement supplies none |
| `script` | asset path | the actor script source (`.sch`): its `actor:` declaration is the behaviour of every actor using this resource. See [Scripts](#scripts). |
| `animation_resources` | object, **required** without `rig` | at least one; a local name (identifier) maps to an `*.anim.json` asset |
| `rig` | asset path | instead of `animation_resources`: a `*.rig.json`; the actor is drawn as the rig's nodes, animated by keyframe clips ([Rigs.md](Rigs.md#rigged-actors)) |
| `animations` | object, **required** | at least one; logical animation name (identifier) to its facing mappings |
| `default_animation` | identifier, **required** | must be one of `animations`; plays on base |
| `channels` | array of identifiers | the [playback channels](Animation.md#playback-channels) besides base, e.g. `["expression", "gesture"]`; unique, not `base`, at most 15 |
| `default_facing` | facing, **required** | the default animation must resolve with it |
| `default_scale` | number or `[x, y]` | the manual scale: default 1; each axis from 0.001 to 1000 |
| `interactive` | boolean | initial interactivity, defaults to `true` |
| `hit_area` | object | optional [rectangle or polygon](Rooms.md#picking-entities) relative to the actor's ground point |
| `interaction` | object | optional [interaction definitions by facing](#actor-interaction-positions) |
| `perspective_scale` | boolean | default `true`: the room's scale map scales the actor ([Perspective](#perspective)) |
| `light_map_enabled` | boolean | default `true`: the room's [light map](Rooms.md#light-maps) lights the actor (a placement may override it) |
| `movement` | object | how the actor walks ([Movement](#movement)); leave it out for decorative actors |

**Animations:**
- A **mapping** is `{ "resource": <local name>, "clip": <clip name>, "flip_x": <boolean, default false> }`.
  The clip must exist in that animation resource.
- A **rigged actor's mapping** is `{ "clip": <*.clip.json>, "flip_x": <boolean, default false> }`:
  a keyframe clip, bound to the actor's rig when the resource loads (a clip that does not fit the
  rig fails the actor then). Its `flip_x` mirrors the whole rig only when the animation plays on
  base; on another channel it is ignored, so an overlay never turns the actor round
  ([Rigs.md](Rigs.md#placement-in-the-room)).
- An **animation** contains either `"any"`, or one or more facing names plus an optional
  `"fallback"`. Either form may add `"on_finish": "hold"` (the default) or `"release"`: what a
  finished playback of it does ([Animation.md](Animation.md#completion-hold-or-release)).
- `"any"` is one mapping used for every facing.
- `"fallback"` must name one of the animation's mapped facings; there are no chains.
- **Facing names:** `north`, `north_east`, `east`, `south_east`, `south`, `south_west`, `west`,
  `north_west`.

**Clips and names:** an actor resource references clips; it never copies frames. Logical
animation names such as `idle`, `walk` or `talk` are the designer's choice: nothing in the
engine knows any of them.

**Errors** follow the shared JSON rules: unknown properties, duplicate keys and other versions are
rejected, and messages read `"<file>: <property path>: <reason>"`. A missing referenced
animation resource, image or script keeps its own code (`NotFound`).

**Compiled actors:** with [compiled resources](Adventure.md#compiled-resources) an actor
resource compiles to `*.actorb`, a record of the validated definition that keeps its references
as written (animation resources and rig by path, mappings by resource and clip name). Loading it
resolves them as the JSON loader does and binds every clip to the rig again, so an animation
resource or rig that no longer fits the actor fails it in both modes
([ResourceFormats.md](ResourceFormats.md#compiled-actors-items-and-game-definitions)).

### Resource identity and instance identity

The resource `id` (`"walker"`) names the reusable definition. A room names each placement
itself:
- two guards may both use `guard.actor.json` as `guard_01` and `guard_02`;
- two rooms may each have a placement `hero` of the same resource: a **recurring actor**.

A placement id is an [authored identifier](../Scripting/Language.md#38-authored-identifiers):
scripts name the actor `hero` directly. Placement ids are therefore unique in the whole game,
across actors, room objects, interfaces, interface objects and items. The one exception is a
recurring actor: the same id with the same actor resource in several rooms is one identity, and
`hero` names whichever of them is in the active room. The same id with a different actor
resource fails the game build. A recurring actor is still a new instance in every visit (no
state carries over). An actor's display name starts
from its placement's `name`, its resource's `name`, or its placement ID, in that order.
`set_name` changes the display name for the current instance. Lookup by placement ID is stable.

## Actor interaction positions

An actor resource can author a separate interaction position and final approach direction for
each facing. For example:

```json
"interaction": {
  "south": { "offset": [0, 30], "direction": "north" },
  "east": { "offset": [40, 0], "direction": "west" }
}
```

The keys are the eight facing names. The engine selects the exact key for the target actor's
current facing. Omitted keys leave the approaching actor's position and direction open.
Each entry's offset and direction are optional and independent. The engine places the
destination at the target actor's ground point plus the offset multiplied by that target's
effective scale. The direction turns the approaching actor after the approach.

Actor definitions can be used by multiple placements. Each placement's position, facing
and effective scale determine its current interaction position. Animation fallbacks and
mirroring affect artwork. Approach offsets come from the active facing's authored definition.
See [Approaching an entity](Adventure.md#approaching-an-entity).

## Facing and directional animation

`Facing` (`Room/Facing.h`) has the eight compass directions and is independent of the animation:
an actor can face west while playing `idle` or `walk`. Actors need artwork only for the
directions they use.

`ActorResource::resolve(animation, facing)` picks the clip in this order:
1. the explicit mapping for that facing;
2. the direction-independent mapping (`any`);
3. the mapping of the animation's `fallback` facing;
4. otherwise `NotFound`, naming the actor, animation and facing. No other direction is ever
   chosen silently.

**Mirroring** happens only through an explicit `flip_x` on a mapping; the engine never mirrors on
its own. The walker's `east` mapping is `idle_west` mirrored. A sprite actor is mirrored by the
mapping of the channel whose sprite is shown; a rigged actor by base's mapping only.

**Changing animation and facing together** (`ActorInstance::setAnimation(name, facing)`) resolves
the whole combination first and changes the actor only if it resolves. Movement code needs this.
Take an actor that is idle and facing south, where `idle` has no north clip and `walk` has no
south clip:
- calling `setFacing(North)` then `playAnimation("walk")` fails at the first step;
- calling them the other way round also fails at the first step;
- `setAnimation("walk", North)` succeeds.

`setFacing(f)` is `setAnimation(current animation, f)`.

**Changing facing** (`ActorInstance::setFacing`, and `setAnimation` in general):
- **Same clip:** if the new facing resolves to the clip already selected (perhaps mirrored
  differently), playback continues untouched, including a paused state.
- **Different clip:** it starts from its first frame, unless the animation has
  `"preserve_phase": true` (below).
- **No clip:** if the current animation has no clip for the new facing, the call fails and the
  actor keeps its previous facing, clip and playback.

### Keeping the phase across directions

```json
"walk": { "east": { "resource": "main", "clip": "walk_e" }, "north": { "resource": "main", "clip": "walk_n" },
          "fallback": "east", "preserve_phase": true }
```

`preserve_phase` (a boolean, default `false`; any animation, sprite or rigged, also next to
`any`) keeps the walk cycle in step when the same animation moves to another directional clip
while it is **playing or paused**: turning, a walk changing direction at a waypoint, or a new
walk after an arrival (continuous walking). The playback goes on at the same **normalised phase**
instead of starting over:

    new position = floor(old position × new length / old length)

with positions in exact timeline units, computed in 128 bits: frame 15 of a 24-frame clip is
frame 10 of a 16-frame one, whatever their frame rates, and a fraction of a frame maps too. The
result is always before the new clip's end, so it never wraps or finishes. It is the same
playback (the same generation and operation) when both clips loop or both do not; when the
looping differs, the old playback ends as "replaced" and a new one goes on at the mapped phase,
as on other channels ([Animation.md](Animation.md#turning)). Speed and the carried remainder
continue; no animation events are reached for the skipped part ([Animation.md](Animation.md#animation-events)).

What it does not change:
- the same clip with only its mirroring changed keeps its position (as always);
- a stopped or finished playback, another animation, and `play_animation`/`restart_animation`
  of a playback that is not active start from the beginning;
- without it, base starts the new clip over and other channels keep the frame position
  (wrapped or clamped), as before.

## Actor instances

- **Identity:** an `ActorInstance` has a room-local `id`, a runtime `handle()` (a
  `script::ObjectRef`) and a shared `ActorResource`. All three are fixed at creation.
- **No copying or moving:** an actor can be neither copied nor moved. `ActorInstance::create`
  returns a `std::unique_ptr` and the room owns its actors that way, so an identity is never
  duplicated, overwritten or moved out of its room, and an actor's address is fixed for its
  lifetime.
- **State:** position, facing, visibility, scale, and the playback channels (base and the
  declared ones), each with its logical animation and playback. All of it lives in the instance;
  the resources never change.
- **Validation:** changes are validated, and a failed one leaves the actor exactly as it was.
  - `setPosition` requires finite coordinates within 2^20.
  - `setBaseScale` requires a value from 0.001 to 1000.
  - `setFacing` and `playAnimation` require a clip that resolves.
- **Playing an animation:** `playAnimation(name)` is "play this":
  - it uses the current facing;
  - asking for the clip that is already playing or paused does not restart it;
  - a stopped or finished clip starts again, so a finished wave can be replayed.

  `setAnimation` and `setFacing` never restart the clip that is already selected, whatever its
  status. Re-asserting the current animation every frame therefore leaves a finished clip on its
  last frame.
- **Playback controls:** `restartAnimation`, `pauseAnimation`, `resumeAnimation`,
  `stopAnimation`, for base (they cannot fail) or for a named channel (`NotFound` for an unknown
  one). `playAnimation(name, channel)` plays on a channel; only a request on base stops a walk.
- **Channels:** `channels()` gives every channel's animation, player and precedence; what is drawn
  is the sprite of the latest-started contributing channel
  ([Animation.md](Animation.md#playback-channels)). `animation()`, `player()` and `flipX()` are
  base's animation and playback, and the actor's mirroring (the shown channel's for sprite
  artwork, base's for a rig).
- **Two identities** (of base). `player().playbackGeneration()` names the *clip playback*: it changes
  whenever the clip starts, restarts or stops, including when a facing change selects another
  directional clip. `animationSelection()` names the *logical animation request*: it changes
  when another animation is selected (by a script or a walk), when the same animation is
  explicitly played again from stopped or finished, restarted or stopped. A facing change keeps
  it, and so does a request of the animation already playing (a no-op). Operations that need to
  know whether their request is still the latest one compare the selection (speech's talking
  animation, [Speech.md](Speech.md#talking-animations)); waits for a playback use the playback
  generation.
- **Advancing:** `update(flicks)` advances every channel ([Animation.md](Animation.md#animation-time)); nothing else does.

**Position and scale:**
- `position` is the actor's **ground point** in room coordinates, normally its feet. The current
  frame's pivot is placed there.
- Frame changes never move the actor, even when frames differ in size or pivot.
- The **scale** scales the artwork around the ground point, each axis on its own. It is the
  manual scale times the room's perspective scale ([Perspective](#perspective)).
- The **rotation** turns the whole actor (sprite or rig) clockwise about the ground point, after
  mirroring and scaling. It is a drawing property only: the position, facing, walking and its
  path, the depth and the interaction points stay as they are. An authored hit area turns and
  scales with it (never with the mirroring or the rig's pose); picking, composition bounds and
  automatic speech placement use the turned artwork. Speech text stays upright.

**Handles:**
- Room objects and actors take handles from one process-wide counter
  (`Room/ObjectHandles.h`), so a handle never collides with another object's or actor's, and is
  never reused.
- A handle is valid only while its actor exists. When the room is destroyed, its handles become
  stale.
- Instantiating the room again gives new handles, so an old handle never finds a new actor,
  even one with the same id and resource.

## Actors in rooms

### Placements

A room resource lists its actors in an optional `actors` array ([Rooms.md](Rooms.md)).

```json
"actors": [
    { "id": "hero", "actor": "Actors/Walker/walker.actor.json", "position": [320, 300], "facing": "south" },
    { "id": "guard_01", "actor": "Actors/Walker/walker.actor.json", "position": [180, 230],
      "facing": "east", "animation": "idle", "scale": 1.5, "visible": true }
]
```

| Property | Type | Rules |
|---|---|---|
| `id` | identifier, **required** | unique in the game (an authored identifier); only a recurring actor (same id, same actor resource) may appear in several rooms |
| `actor` | asset path, **required** | the actor resource |
| `name` | string | overrides the resource display name for this placement |
| `position` | point, **required** | the ground point. It need not be inside the room or a walkable area. |
| `facing` | facing | default: the resource's `default_facing` |
| `animation` | identifier | default: the resource's `default_animation` |
| `scale` | number or `[x, y]` | manual scale; default: the resource's `default_scale`; each axis from 0.001 to 1000 |
| `visible` | boolean | default `true` |
| `depth` | number | a fixed [depth](Rooms.md#depth) in place of the ground y; within ±1,048,576 |
| `parallax`, `zoom_factor` | `[x, y]`, number | how the actor follows the camera ([Projection and appearance](Rooms.md#projection-and-appearance)); default `[1, 1]` and 1 |
| `opacity`, `tint` | number, `"#RRGGBB"` | default 1 and `"#FFFFFF"` |
| `rotation` | number | degrees clockwise about the ground point, default 0; within ±1,048,576, stored normalized to 0 up to 360. Actors are never flipped by hand |
| `walk_speed` | number | overrides the resource's `movement.speed` for this actor (it must be able to walk) |
| `interactive` | boolean | overrides the actor resource's initial interactivity |
| `hit_area` | object | overrides the actor resource's area for this placement |
| `light_map_enabled` | boolean | overrides the actor resource's `light_map_enabled` for this placement |

`RoomLibrary::load` loads each placement's actor resource (cached in its `ActorLibrary`) and
checks that the placement's animation and facing resolve. Errors name the placement, for example
`Rooms/Hall.room.json: actors[1] ('cook'): actor 'cook' has no animation 'dance'`.

### Normal room initialisation

**Single active room:** SCHUIMM has at most one live room instance. A transition from room A to
room B destroys A before B is instantiated. Immutable resources stay cached in the library.

**Every instantiation creates fresh actors** from the authored placements, by these steps:
1. resolve each placement's actor resource;
2. validate the effective configuration;
3. create every `ActorInstance` with a fresh handle;
4. start its animation;
5. publish the room.

If any actor fails, `RoomInstance::create` returns an error and no partial room exists.

**Nothing is remembered between visits.** There is no "first visit" and no per-room actor memory:
a position, facing, animation, scale or visibility changed during a visit is gone when the room
is destroyed. Separate placements of the same actor resource in different rooms are separate
instances that share only immutable data.

### Designer-managed persistence

Story continuity is the designer's job, done with global script variables (a later milestone).
Room-entry behaviour will check those variables and configure the fresh actors, for example to:
- hide an actor who has left;
- choose an outfit animation;
- move an actor to another spot.

There is deliberately no automatic actor persistence.

### Saved games

Loading a saved game is the one exception to normal initialisation: the saved room will be
reconstructed and its actors' runtime state restored instead of the placements.

**What an actor's state is:**
- room-local id and actor resource path;
- position, facing, visibility, scale;
- logical animation;
- movement (the request, its destinations, the path and the progress along it);
- playback (clip, status, timeline position, generation).

Session snapshots ([Snapshots.md](Snapshots.md), "World state") capture all of this, the movement
included (its request is remapped to a fresh id), together with the name, interactivity,
pauseability, walk speed and the actor's behaviour variables. Restoring
applies it to the actors of a freshly created room, without `init()`/`ready()` and without
events; the flip and clip are derived again.

**What a snapshot never contains:**
- raw pointers or GPU handles;
- process-local `ObjectRef` values, which are never reused and mean nothing in another process:
  references are recorded as snapshot ids and remapped to the new handles.

Save files and script save/load come later (Milestone 4.8 Part III).

### Ownership, lookup and lifetime

**Lookup:**
- `RoomInstance::actors()` returns the actors in placement order as an `ActorView`: a span-like
  view of `ActorInstance&` (`actors()[i]`, `size()` and range-for all work).
- `actor(id)` and `actor(ObjectRef)` return nullptr if there is no such actor in this instance.
- Objects and actors are distinct kinds: `object()` never returns an actor and `actor()` never
  returns an object.

**Lifetime of what lookups return:** the collection is fixed when the instance is created, so
spans, pointers and references stay valid until the instance is destroyed, and no longer. Do not
keep them across a room change.

**Destroying a room:**
- destroys its actors, makes their handles stale, and releases their references to the
  resources;
- cancels the room's coroutines, as before;
- is refused in every build (`SCHUIMM_VERIFY`, release builds included) while the `ScriptHost`
  updates.

Cached resources and shared textures survive.

## Movement

Actors walk through the room's walkable areas ([Navigation.md](Navigation.md)). Walking needs a
`movement` block in the actor resource:

```json
"movement": { "speed": 110, "walk_animation": "walk", "idle_animation": "idle", "perspective_speed": true }
```

| Property | Type | Rules |
|---|---|---|
| `speed` | number, **required** | room pixels per second at perspective scale 1, from 0.001 to 100000 |
| `walk_animation` | identifier, **required** | a logical animation of the actor, played while walking |
| `idle_animation` | identifier, **required** | selected when a walk completes or is cancelled |
| `perspective_speed` | boolean | default `true`: the speed is multiplied by the room's perspective scale at the actor's feet |

**Animation names** are the designer's (`run`, `crawl` and `fly` work as well as `walk`); the
engine knows none of them.

**Decorative actors** leave the block out and cannot walk; asking them to is an `InvalidState`
error.

**Per instance:**
- **Walk speed:** a placement's `walk_speed` overrides the speed, and so does
  `ActorInstance::setWalkSpeed`, also during a walk.
- **Perspective scaling:** `setPerspectiveScaling` turns it on or off.

**Ownership:** the movement state belongs to the actor (`ActorInstance::movement()`, a
`MovementController` component), so no two actors share any. The room holds the navigation the
paths come from.

### Walking

`RoomInstance::walkTo(actor, destination, policy = NearestReachable)` takes a room-coordinate
destination. It is **transactional**: everything is checked before anything changes, so a
failure leaves the actor, and any walk in progress, as it was.

**Checks, in order:**
1. The actor must belong to this room (`InvalidArgument`), and the destination must be finite.
2. The actor needs a `movement` block (`InvalidState`).
3. The room needs walkable areas (`InvalidState`).
4. The actor must stand in the walkable area. Otherwise the result is `NotFound`; it is never
   teleported. Placing an actor anywhere with `setPosition` is allowed, and it then cannot walk
   until it is put back on walkable ground.
5. **Destination:** with `NearestReachable`, a click outside the walkable area, or on an area
   that cannot be reached such as the demo's balcony, becomes the nearest point the actor can
   reach. With `Strict`, it must be walkable and reachable, or the result is `NotFound`. The
   request keeps both the requested and the resolved destination.
6. **Path:** found by `findPath`, from where the actor stands now.
7. **Animations:** a facing is computed for each segment (below). The walk animation, and the
   idle animation, must resolve for every one of those facings. A failure is `NotFound`, naming
   the animation and the facing.

On success the request gets a new, process-unique `MovementRequestId`, and the actor starts
walking.
- **Replacement:** any walk in progress is replaced.
- **Already there:** if the actor is already at the resolved destination, the request completes
  immediately (`MovementRequest::completed`), and the animation changes only if the actor was
  walking.

**Movement status** (`ActorInstance::movementStatus()`):
- `Idle`: never asked to walk.
- `Moving`.
- `Completed`: the last request arrived.
- `Cancelled`: the last request was stopped.

The request id tells a waiter whether "completed" means its own request.

**Script waiting.** `MovementState` describes only the latest request, so outcomes are not
read from it. The actor reports each request's end the moment it happens: completed, stopped or
replaced ([Rooms.md](Rooms.md#operation-events)). The adventure layer records that outcome on the
request's completion token and delivers it once per frame
([Adventure.md](Adventure.md#record-deliver-execute)). A waiter therefore sees its own request's
outcome even after a newer request has started. Nothing keeps a movement history.

**Stopping and taking over** (the walk never fights an explicit request):
- `stopWalking()` stops where the actor is (`Cancelled`) and selects the idle animation.
- `setPosition()` cancels the walk and selects idle, so stale waypoints never pull the actor back.
- An explicit `setAnimation`, `setFacing` or `playAnimation` that succeeds cancels the walk. The
  explicit animation wins, and no idle is selected. One that fails changes nothing, and the walk
  goes on.

### Forced walking

`RoomInstance::forceWalk(actor, destination)` walks in one straight line and ignores the walkable
areas: through obstacles, from or to a point outside them, even outside the room (an entrance
from off-screen, an exit through the edge). There is no navigation query and no nearest-reachable
resolution: requested and resolved destination are the same point.

**Checks** (transactional, as for `walkTo`):
1. The actor must belong to this room, and the destination must be finite and within
   ±`maxActorCoordinate` on both axes (`InvalidArgument`).
2. The actor needs a `movement` block (`InvalidState`). The room needs no walkable areas.
3. The walk and idle animations must resolve for the facing of the line (`NotFound`).

Everything else is a walk like any other: speed and perspective speed, facing, the walk and idle
animations, the request id and its reported end, replacement by either kind of request, stopping,
`setPosition`, the game pause and room destruction. A destination the actor is already at
completes immediately.

**Mode.** `MovementState::mode` records how the latest request was made (`Navigated` or
`Forced`). `replanWalk` refuses a forced walk (`InvalidState`): it never follows a moving target.
Snapshots keep the mode, so a restored forced walk goes on in its straight line.

### Continuous walking

On arrival the walk clip keeps playing, in the facing of the last segment, and the idle animation
is only **pending** (`ActorInstance::pendingIdle()`). The next request decides:
- **Another walk** (`walkTo` or `forceWalk`, in either order) in the same frame continues the walk
  clip untouched when it resolves to the same clip: the same playback generation, timeline
  position (fraction included) and frame. A different direction clip changes as a turn at a waypoint does.
  This holds when the walk and idle animations share a clip, too: the engine's selections never
  restart a clip that is playing; only an explicit request for another logical animation does
  ([Animation.md](Animation.md), precedence).
- **An explicit animation** (`setAnimation`, `playAnimation`, `restart`/`stop`/`pause`/`resume`)
  replaces the pending idle: it is never selected over it.
- **`setFacing`** settles the idle in the new facing (an approach ends idle, facing its target).
  `stopWalking` and `setPosition` settle it at once.
- **A request that needs no walking** leaves the idle pending; one made during a walk makes it
  pending as an arrival does.
- **Nothing:** `RoomInstance::settlePendingIdles()` selects the idle animation, in the current
  facing. The adventure layer calls it once the scripts resumed by the arrival have run in that
  frame, before drawing ([Adventure.md](Adventure.md#continuous-walking)). `RoomInstance::update`
  also settles whatever is still pending before it moves anything, for hosts without the
  adventure layer.

A pending idle is a decision, not a change of animation: until it settles, `animation()` reports
the walk animation, which is what is playing. A request for the walk animation itself
(`playAnimation`) therefore continues it as a no-op, and cancels the pending idle. A snapshot is
never taken with an idle pending.

### Moving without walking

`move_to(actor, position, seconds)` slides an actor in a straight line over a duration, with an
easing ([Adventure.md](Adventure.md#animated-properties)). It is not a walk: no path, no
walkable area, no facing and no walk animation. It stops a walk in progress and ends an
interaction that has not started its handler (approaching, or arrived), and a walk that starts
replaces it from where the actor is. Use it for being pushed, falling or carried; use
`walk_to` or `force_walk_to` for walking.

The actor's other animated properties go on while it walks or slides: `rotate` turns the whole
actor (its hit area with it) by a number of degrees, `scale_to` changes its manual scale under
the perspective scale, and `fade_to` and `tint_to` its opacity and tint. None of them changes
where the actor is, where it goes, its facing or its animations.

### Timing

Movement is time-based (seconds, the engine's update delta) and independent of animation time.
An actor moves smoothly however few frames its walk clip has.

- **Leftover time:** time left over at a waypoint carries on to the next segment, so several
  waypoints can be passed in one update.
- **Arrival:** the actor arrives exactly at the resolved destination, without overshooting.
- **Precision:** positions are computed in double from the segment start and the distance
  travelled, so rounding does not accumulate.
- **Zero and large updates:** zero-time updates do nothing. Large ones, which `Application`
  clamps to 0.25 s, simply travel further.

### Facing and animation while walking

**Facing:** an actor faces the direction of the segment it walks, using eight 45° sectors centred
on the compass directions.
- **Coordinates:** room y points down, so (0, −1) is north.
- **Sector boundaries:** a direction exactly 22.5° from a compass direction belongs to the sector
  counter-clockwise from it on screen: from east, that is north-east.
- **Zero-length segments** do not change the facing.

**Animation**, always with the atomic `setAnimation(animation, facing)`:
- **At the start:** the walk animation, in the first segment's facing. Starting a walk makes the
  walk clip play: it restarts it if it was stopped or finished, resumes it if it was paused, and
  continues it if it was playing.
- **At each waypoint:** the walk animation, in the new facing. The same clip keeps playing,
  mirrored or not. A different clip starts over, or with `preserve_phase` continues at the same
  phase.
- **On cancellation:** the idle animation, keeping the last facing.
- **On completion:** the walk animation turns to the facing of the last segment walked, even when
  that segment was entered and finished within one update (so the final facing does not depend on
  the update rate), and the idle animation becomes pending ([Continuous walking](#continuous-walking)).
- **Non-looping walk clips** are allowed. They hold their last frame for the rest of the walk; a
  new walk, or a turn into a different clip, starts them again.
- **The same clip for walking and idling:** arriving leaves it playing, by the unchanged-clip rule.

Actors with fewer directions use the existing explicit mappings, mirroring and `fallback`. The
walking actor in ActorDemo has north, south and east, with west mirrored.

## Perspective

The room's scale map (`scale_map`, [Rooms.md](Rooms.md#perspective)) gives a **perspective
scale** for a ground position. `Perspective` (`Room/Perspective.h`) evaluates it:
- a **linear** map depends on y only: piecewise linear between the points
  (`evaluateScaleMap`), and the first or last point's scale beyond them, with no extrapolation;
  increasing or decreasing, since a room need not get larger towards the bottom;
- a **texture** map depends on x and y: `min_scale + grey × (max_scale − min_scale)`, the grey
  value sampled bilinearly from the image stretched over the room (`Room/EnvironmentMap.h`);
- 1 without a map.

Point scales are from 0.001 to 1000.

**Scales, kept separate:**
- **Manual scale:** the actor's own, per axis (`default_scale`, the placement's `scale`,
  `setScale`, `set_scale`). It is never overwritten. Mirroring stays with the facing.
- **Perspective scale:** derived from the actor's current position on every call. It is 1 when
  `perspective_scale` is false, after `setPerspectiveScaling(false)`, or in a room without a map.
  Being derived, it is never stale after a move or reposition.
- **Effective scale** = manual × perspective, per axis. Every factor lies in [0.001, 1000], so the
  product is finite and never zero. Rendering, picking (also an authored hit area, scaled per axis
  and never mirrored), interaction offsets and speech offsets use it, around the ground point; a
  rig is scaled as a whole (`rigTransform`).

**Speed:** the effective walking speed is the reference speed × perspective scale at the actor's
feet, when `perspective_speed` is on.
- It is never multiplied by the manual scale: a smaller actor does not walk more slowly.
- Visual perspective and speed perspective can be switched off independently.

**Integration:** the scale changes continuously along a path, and the motion follows it.
- **Linear map**, integrated exactly. Each segment is split where it crosses a scale-map point's
  y. Within a piece the scale is linear in the distance travelled, `s(l) = s0 + k·l`. The time to
  travel a distance L is `ln(1 + kL/s0) / (v·k)`; the distance covered in a time T is
  `s0·(exp(v·k·T) − 1) / k`. Near-constant pieces use the linear forms. Any split of time into
  updates gives the same position, up to rounding.
- **Texture map**, also integrated exactly. Each segment is split where its texel coordinate
  crosses an integer on either axis (a texel line, where the bilinear blend changes cells, or the
  edge where the map is clamped). Within a piece the bilinear scale along a straight line is
  exactly a quadratic in the distance, `s(l) = s0 + b·l + c·l²`, fitted from three samples. The
  time across a piece, `∫ dl / (v·s(l))`, has a closed form. With `D = b² − 4·s0·c` and
  `den = 2·s0 + b·t`, it is `ln((den + u·t)/(den − u·t)) / u` (`u = √D`) for D > 0,
  `2·atan2(w·t, den) / w` (`w = √−D`) for D < 0, and `2t / den` for D = 0. These are evaluated so
  that nothing cancels, so constant and linear pieces need no special case. When the time runs
  out inside a piece, the distance reached is solved on that closed form by Newton's method inside
  a bisection bracket that at least halves every two steps. The answer is exact to double
  precision, never an unchecked estimate.
  - Over the full scale range (0.001 to 1000) the times agree with the exact ones to a relative
    1e-9.
  - Any split of time into updates gives the same position, up to rounding.
  - Only the pieces walked in an update are visited, so the work per update is proportional to
    the texel lines crossed, at most the map's width + height per segment.
- Either way, time left at a waypoint carries on to the next segment, the destination is reached
  exactly, and the position is recomputed from the segment start, so errors do not accumulate.

## Update and render order

There is no new loop or service. In a game's `ApplicationListener`, each frame runs in this order:

1. **`onUpdate(dt)`:** game logic and input (walk requests included), then `room->update(dt)`.
   Room changes happen here too, outside the script update. Within `update`:
   1. An idle animation still pending from the last update is selected.
   2. Every walking actor moves along its path by `dt` seconds: position, then facing and the
      walk animation. An arrival leaves the idle pending.
   3. `dt` is converted once to flicks (`animationFlicks`), and every actor's playback advances
      by them, visible or not (an actor frozen by the game pause skips both).

   An actor that arrives during an update spends that update's animation time on its walk clip; the idle
   clip starts from its beginning when it is selected. Movement time and animation time are
   separate, and each is advanced exactly once per update.
2. **`ScriptHost::update(dt)`:** called by `Application` after `onUpdate`. A script change to an
   actor will appear in the same frame's drawing and advance from the next update. In a game
   session the pending idles settle at the end of this step.
3. **`onRender`:** `room->drawList()`, then `drawRoom(renderer, list, textures)`.

Rendering only reads: drawing several times without an update draws the same frames.

Dialogue and other adventure systems will hook into the same `onUpdate` step later.

## Rendering

**Render state:** `ActorInstance::renderState()` gives the image, the source rectangle, the
ground position, the pivot, the scale, `flipX`, and the destination rectangle in room
coordinates. No graphics API is involved. With `w` and `h` the frame size and `px` the pivot
x-coordinate, mirrored when `flipX` is set:

```
px = flipX ? w − pivot.x : pivot.x
destination = { x − px·scale, y − pivot.y·scale, w·scale, h·scale }
```

The ground point therefore stays fixed across frames, sizes, pivots, mirroring and scale.

A **rigged actor** ([Rigs.md](Rigs.md#rigged-actors)) has no single frame: its draw item holds
its node sprites (`RoomDrawItem::parts`), placed by its pose and `rigTransform()` (the rig's
origin on the ground point, the effective scale, base's mirroring).

**Draw list:** `RoomInstance::drawList()` (`Room/RoomDrawList.h`) describes the whole room,
back to front in the room's one [depth order](Rooms.md#depth) (ground y unless a depth or a
depth line says otherwise):
- every *visible* [scenery layer](Rooms.md#scenery-layers) (a background is a layer at the
  origin, depth 0), at its runtime position and current frame;
- every *visible* room object that has a sprite, at its runtime position;
- every *visible* actor, at its effective scale (a rigged actor as its node sprites).

**Ties** at equal depth go to layers, then objects, then actors, each in file order, so the order
is deterministic. There is no separate background pass.

So actors are drawn in front of some layers and behind others, not above everything. Invisible
actors are not in the list, but they keep animating. Layers and objects are placed with their pivot
on their position, using the image size from its header (`LoadedRoom::imageSizes`).

**`Source/RoomGraphics`** (library `schuimm_room_graphics`) is the only place where rooms meet
graphics:
- **`RoomTextures::prepare(textureCache, loadedRoom)`** creates, through the engine's
  `TextureCache`, one texture for each layer and object sprite, and each image any
  of the room's actor, object and layer clips uses (for a rigged actor: its rig's rest sprites
  and every sprite of its keyframe clips). Images shared by
  actors, clips or rooms get a single texture. It also checks each frame against its texture's
  real size. This happens once per room load; playback never decodes images or creates textures.
  Afterwards the decoded images may be unloaded. Destroying a room or its `RoomTextures` never
  invalidates a texture still in use elsewhere.
- **`drawRoom(renderer, list, textures, layer)`** submits one `Sprite` per
  item in list order, on one layer. `Sprite::flipX` mirrors the texture inside the destination
  rectangle.

## Scripts

Room scripts define the room and its objects. **Actor scripts** define actor behaviour independently
of the room an actor is in ([Language.md §8](../Scripting/Language.md#8-behaviours)):

```python
# Actors/Cook/Cook.sch, referred to by cook.actor.json
var cook_has_been_greeted: bool = False   # global: shared by the whole game

actor:
	var conversations: int = 0            # this actor's own
	func talk_to():
		conversations += 1
		set_direction(self, Direction.SOUTH)
```

- **One behaviour per resource:** the actor resource's `script` names a source of the game
  program; its `actor:` declaration applies to every placement of the resource, in any room.
  Two guards placed as `guard_west` and `guard_east` share the script but have their own `self`
  and their own instance variables.
- **Dispatch:** Scripts use [`has_event` and `trigger_event`](Adventure.md#dynamic-entity-events)
  for actor events. C++ uses `RoomInstance::dispatchActor(id, event, arguments)` (or
  `AdventureRuntime::dispatchActor`) runs the handler with the actor as `self`. A missing handler
  does nothing; arguments that do not match are an error. Event names are the designer's.
- **Coroutine ownership:** each actor of a room instance has its own execution owner. Its
  handlers' coroutines, and what they call or spawn, belong to it and end with its room, like
  the room's own. Holding an actor reference does not imply ownership.
- **State:** an actor's instance variables, its position, facing and animation exist as long as
  its room instance. A new instance of the room starts from the authored placements and from the
  variables' initial values; what must last goes in global variables.
- Room-script linking is unchanged: an `object` declaration must match a room *object*. An actor
  placement with the same id does not satisfy it, and room scripts cannot declare actor
  handlers.

## Not included

- **Movement extras:** collision between actors, avoidance, clearance, acceleration, root motion,
  interaction hit-testing.
- **Story and game flow:** dialogue, lip sync and room transitions.
- **Persistence:** persistent or off-screen actors, actor managers or registries, cross-room
  validation, save and load.
- **Scripting:** persistent actors across rooms, calling another actor's handlers from a script.
- **Animation:** events, blending, state machines, composite or skeletal actors.

## Demo and tests

**ActorDemo** (`Applications/ActorDemo`) shows three rooms:
- the courtyard, with click-to-walk, perspective, a debug overlay, an animated fan and a room script
  that drives the gardener and a demonstration of the adventure API ([Adventure.md](Adventure.md));
- the hall and the garden, which share the walker and lamp resources;
- the street, whose courier (key 8) enters from off-screen, crosses and leaves through the edge
  in one walk animation (forced and continuous walking), and whose actors scale on a texture
  scale map and take the light of its light maps. [ManualTesting.md](ManualTesting.md#actordemo) lists its keys. `ActorDemoSmoke` runs
its automatic sequence.

**Tests:**
- `Tests/Room/ActorTests.cpp`:
  - the actor format and the resolution order;
  - instance state and failed changes;
  - mirroring, pivots and scale;
  - handles and lookups;
  - placements and their validation;
  - destroying and re-creating rooms;
  - resource reuse and all-or-nothing creation;
  - object linking;
  - updating and draw-list order;
  - that the demo's rooms are valid.
- `Tests/Room/MovementTests.cpp`:
  - facing sectors;
  - walking: timing, waypoints, exact arrival, update-rate independence;
  - cancelling, replacing, failed requests, nearest-reachable destinations, repositioning;
  - animation ownership, the walk and idle clips along a path, mirroring, missing animations;
  - perspective (scale maps, base and perspective scale, perspective speed);
  - forced walks: through obstacles and off the walkable areas or the room, validation, the same
    motion as a navigated walk, replacement, stopping, pause and room destruction;
  - continuous walking: the pending idle, clip continuity across all four request chains, and
    what settles or replaces the idle;
  - room drawing order.
- `Tests/Graphics/RoomGraphicsTests.cpp`: textures and sprite submission on a fake renderer.

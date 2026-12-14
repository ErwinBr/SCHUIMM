# Animation: clips, frame rates, exposure and playback

Frame-based 2D animation lives in `Source/Animation` (library `schuimm_animation`). It covers:
- reusable sprites and spritesheets (`*.sprites.json`, [Sprites.md](Sprites.md));
- immutable animation resources (`*.anim.json`): clips with their own frame rate;
- playback state (`AnimationPlayer`): a precise position on a clip's timeline;
- converting engine time to animation time (`Animation/AnimationTime.h`);
- rigs of hierarchical nodes (`*.rig.json`) animated by keyframe clips (`*.clip.json`), and
  pose evaluation ([Rigs.md](Rigs.md)).

It does not depend on actors, rooms, scripts or the GPU. Actors use it ([Actors.md](Actors.md)),
and so do room and interface objects and scenery layers ([Rooms.md](Rooms.md)).

## The pieces

| | What it is | Mutable | Shared |
|---|---|---|---|
| `SpriteSheet` (`Animation/SpriteSheet.h`) | named sprites on one or more texture pages | no | by every animation that names it, through the resource cache |
| `AnimationResource` (`Animation/AnimationResource.h`) | named clips: a frame rate, a loop flag and an ordered list of frames | no | by every player, through `shared_ptr` |
| `AnimationPlayer` (`Animation/AnimationPlayer.h`) | which clip, where on its timeline, and whether it is playing | yes | no: each player is independent |

A frame resolves to a `SpriteDefinition` (image asset path, source rectangle, pivot), so loading a
resource needs no graphics context. The GPU textures are made separately, one per image (texture
page) ([Actors.md](Actors.md#rendering)). There is no per-entity clock: an entity's player holds
all of its animation time.

The players are owned by what they animate: actors (`AnimationChannels`, also rigged), room and
interface objects and scenery layers, animated inventory items (`ArtworkAnimation`, like objects;
[Adventure.md](Adventure.md#animated-items)) and the selected animated cursor (one bare
`AnimationPlayer` in `AdventureContext`).

## Terms

| Term | Meaning |
|---|---|
| **Sprite** | a rectangle on an image plus a pivot ([Sprites.md](Sprites.md)) |
| **Clip** | a named sequence of frames with a frame rate and a loop flag, for example `walk_south` |
| **FPS** | the clip's timeline rate: how many timeline frames make one second. Authored per clip, 1 to 240. |
| **Timeline frame** | one step of the clip's timeline, lasting 1/FPS seconds |
| **Hold** (exposure) | how many timeline frames one drawing stays on screen. On ones, twos, threes: holds of 1, 2, 3. |
| **Length** | the sum of a clip's holds, in timeline frames |
| **Position** | where playback is on the timeline, including the fraction of the current timeline frame |

A clip at 24 FPS whose drawings are held for 2 frames each shows 12 drawings per second ("on
twos"). Mixing holds is normal: a key drawing held for 12 frames, then a blink of 1, then 3.

## The animation resource format, version 1

```json
{
    "version": 1,
    "spritesheets": {
        "cook": "Actors/Cook/cook.sprites.json"
    },
    "clips": {
        "walk_east": {
            "fps": 12,
            "loop": true,
            "frames": [
                { "sheet": "cook", "sprite": "walk_east_1", "hold": 2 },
                { "sheet": "cook", "sprite": "walk_east_2", "hold": 2 },
                { "sheet": "cook", "sprite": "walk_east_3", "hold": 2 }
            ]
        },
        "flicker": {
            "fps": 60,
            "loop": true,
            "frames": [
                { "image": "Actors/Lamp/lamp_on.png", "pivot": [8, 48], "hold": 50 },
                { "image": "Actors/Lamp/lamp_dim.png", "pivot": [8, 48], "hold": 4 }
            ]
        }
    }
}
```

A frame either names a **sprite on a spritesheet** (`sheet` + `sprite`) or an **image** directly
(`image`, optional `source` and `pivot`). Both may appear in one clip; both resolve to the same
sprite representation, so rendering, picking, mirroring and saving treat them alike.

The ActorDemo's resources are complete examples:
[`cook.anim.json`](../../Applications/ActorDemo/Assets/Actors/Cook/cook.anim.json) (a two-page
spritesheet, 1, 2 and 6 FPS, mixed holds),
[`walker.anim.json`](../../Applications/ActorDemo/Assets/Actors/Walker/walker.anim.json) (packed
sprites reused within a clip, 15 FPS ending on a longer hold) and
[`lamp.anim.json`](../../Applications/ActorDemo/Assets/Actors/Lamp/lamp.anim.json) (whole images at
60 FPS).

| Property | Type | Rules |
|---|---|---|
| `version` | integer, **required** | must be `1`; checked first ([ResourceFormats.md](ResourceFormats.md)) |
| `spritesheets` | object | aliases (identifiers) to `*.sprites.json` asset paths. Several aliases may name the same sheet. |
| `clips` | object, **required** | at least one clip; keys are clip names (identifiers), so they are unique |
| `clips.<name>.fps` | integer, **required** | the clip's timeline rate, 1 to 240 |
| `clips.<name>.loop` | boolean, **required** | whether the clip loops |
| `clips.<name>.frames` | array, **required** | 1 to 1024 frames |
| `sheet` | identifier | a spritesheet alias of this resource; requires `sprite` |
| `sprite` | string | a sprite name on that sheet; requires `sheet` |
| `image` | asset path | the frame's image (PNG), instead of `sheet` and `sprite` |
| `source` | `[x, y, width, height]` | with `image` only. Integers, in image pixels from the top-left corner, inside the image. If omitted, the whole image. |
| `pivot` | `[x, y]` | with `image` only. Default `[0, 0]`. Finite, at most 2^20 from the origin. It may lie outside the frame. |
| `hold` | integer | timeline frames this drawing is shown, 1 to 1 048 576; default 1 |
| `clips.<name>.events` | array | optional [animation events](#animation-events): `{ "frame", "event" }` |

**Validation rules:**
- A frame has exactly one artwork source: `sheet` and `sprite`, or `image`. Both, or neither, is
  an error, and so is `source` or `pivot` next to `sheet` (the sheet defines them).
- An unknown alias or sprite name is an error when the resource loads, never during playback.
- A clip is at most 2^20 timeline frames long (`maxClipLength`); the sum is checked as it is
  accumulated, so it cannot overflow.
- Unknown properties, duplicate keys and other versions are errors, as in every engine format.
  There is no `duration`: the tick durations of earlier builds are not read.
- Errors are `InvalidData` with `"<file>: <property path>: <reason>"`, for example
  `Hero.anim.json: clips.walk.frames[1].sprite: spritesheet 'cook' (Actors/Cook/cook.sprites.json) has no sprite 'walk_9'`.
  A missing image or spritesheet keeps its own code (`NotFound`).

**Loading:** image sizes are read from image headers (no pixels are decoded), each distinct image
once; sheets load through the `ActorLibrary`'s spritesheet cache, which shares the image-header
cache, so a sheet used by several animations is parsed once. `decodeAnimationResource` takes the
size lookup and the sheet lookup as functions, so tests can supply fakes. A loaded resource lists
the sheets it uses (`spriteSheets`) and the images its frames name directly (`images`), each
sorted and once, for the compatibility fingerprint ([Snapshots.md](Snapshots.md)) and the
compiled resources' dependencies. A [compiled animation resource](Adventure.md#compiled-resources)
(`*.animb`) decodes into the same resource with its frames resolved, so it loads without its
sheets or image headers.

### Pivot convention

A pivot is in pixels relative to the frame's source rectangle and is placed on pixel *edges*:
`[0, 0]` is the top-left corner of the top-left pixel, `[width, height]` the bottom-right corner
of the bottom-right pixel. Mirroring a frame mirrors its pivot to `width − pivot.x`. For a
character standing on the floor, put the pivot at the bottom-centre between its feet. See
[Sprites.md](Sprites.md) for pivots on trimmed and packed sprites.

## Animation events

A designer marks moments of a clip's timeline by name, and the entity's script handles them:
a footstep sound on the frames where a foot lands, a door that opens when a hand reaches the
handle.

```json
"walk_east": {
    "fps": 12, "loop": true,
    "frames": [ ... ],
    "events": [ { "frame": 2, "event": "footstep" }, { "frame": 8, "event": "footstep" } ]
}
```

The same `events` array is part of keyframe clips ([Rigs.md](Rigs.md#the-keyframe-clip-format-version-1));
one decoder reads both (`Animation/ClipEventDecoder`).

| Property | Rules |
|---|---|
| `frame` | integer timeline frame: 0 to `length − 1` in a looping clip, 0 to `length` in a non-looping one (its end) |
| `event` | the handler's name: an identifier (letters, digits and `_`, not starting with a digit), at most 64 bytes |

- At most 1024 events per clip. Several may share a frame, and a name may repeat: events on the
  same frame happen in file order. Unknown properties are errors.
- A looping clip's end is the same moment as its frame 0, so marking frame `length` is an error
  ("mark frame 0 instead"). A non-looping clip may mark its end: that event happens when the clip
  finishes, before the playback's end is reported.

**When an event happens.** An event at frame *f* happens when playback reaches the position
*f* × 705 600 000: when an advance moves the position from before it to it or past it. So:
- events are never missed by large or irregular updates, or by high speeds: every event passed in
  one update happens, in timeline order, and on a looping clip every pass happens (a frame-0 event
  at every wrap);
- an update that ends exactly on a marked frame reaches it, and the next does not again;
- **frame 0 of a new playback** happens at the first update in which time passes for it after
  `play` started it or `restart` restarted it, even when the clip moves less than a frame then
  (`AnimationPlayer::startPending`). The default animation of an entity starts this way with the
  room's (or interface's) first update;
- nothing happens for a redundant `play` (the same clip still playing or paused), for a playback
  that is paused, stopped or finished, for a frozen entity during a game pause, or for the
  stretch of timeline a playback is moved over by **turning** (a retarget, [above](#turning)):
  the new clip's events happen as playback goes on from the mapped position, and its frame 0 at
  its next wrap. A turn before the playback's first update keeps its start still to come, on the
  new clip. Restoring a saved game keeps whether a start was still to come.
- Speed changes only when events happen, never which.

**Reports.** Each channel's events are reported as it advances (`RoomEventListener::animationEvent`)
with the entity, channel and playback generation: the room's actors, objects and layers in their
order, then interfaces, then the inventory items in their declaration order, each entity's
channels in declaration order (base first), each channel in timeline order. An animated cursor
([Adventure.md](Adventure.md#animated-cursors)) reports nothing: its player is advanced alone,
with no events, operations or speed. Precedence plays no part: a base channel hidden by an overlay still reports its
events. The adventure layer starts the handlers ([Adventure.md](Adventure.md#animation-events)).

**Limits.** One channel reports at most 1024 events per update (`maxEventsPerAdvance`); the
timeline still advances fully, and the rest are counted, not reported. Only extreme cases reach
this, such as a one-frame looping clip with an event at speed 1000. `forEachCrossedEvent` counts
the passes of every event arithmetically, so the work per update is bounded by the limit and the
clip's events, however many loops an update covers.

## Animation time

The engine has no fixed-rate update: `Application` passes each frame's delta as double seconds,
clamped to 0.25 s. `animationFlicks(seconds)` converts a delta once into an integer number of
**flicks** (`flicksPerSecond` = 705 600 000):
- it rounds to the nearest flick (an error of at most half a flick, 0.7 ns, per update);
- every common update rate (24, 25, 30, 48, 50, 60, 72, 90, 100, 120, 144, 240 Hz) is a whole
  number of flicks per update, so for those there is no rounding at all;
- negative, zero and non-finite deltas give 0; a delta over 10^6 s counts as 10^6 s
  (`maxAdvanceSeconds`).

The rounding can only add up across updates whose deltas are not whole flicks. The worst case is
bounded, not zero: at 1000 irregular updates a second for an hour (3.6 million updates of at most
half a flick, 0.709 ns, each) a clip may drift by at most about **2.55 ms**, a small fraction of
one frame at any FPS; in practice the errors of irregular deltas largely cancel. The quantization
itself (1.4 ns) is far below anything visible. The positions are never rounded (below), so the
exposure boundaries stay exact whatever the update rate.

Not every FPS divides the flick rate: at 13 FPS a timeline frame lasts 54 276 923 1/13 flicks.
That does not make playback inexact, because positions count timeline frames, not flicks: one
second (705 600 000 flicks) at 13 FPS is exactly 13 timeline frames, and frame `k` still starts
at exactly `k × 705 600 000` position units. Only the *moment* of a boundary falls between two
flicks; playback crosses it at the first update that reaches it.

The conversion is stateless. Each player keeps its own exact position, so an entity frozen by the
game pause simply receives no time ([Adventure.md](Adventure.md#game-pausing)): it keeps its
sprite and the fraction of its current timeline frame, and resumes with the same phase.

**The position** is an unsigned 64-bit integer in units of 1/705 600 000 of a timeline frame
(`timelineUnitsPerFrame`). Advancing by `d` flicks adds `d × fps`; the position is the same unit
for every FPS. Consequences:
- timeline frame `k` starts exactly at `k × 705 600 000`, for every FPS, so a sprite changes only
  when playback crosses an exposure boundary, never early or late by rounding;
- 0.025 s at 24 FPS is exactly 0.6 timeline frames; 0.05 s is 1.2;
- splitting an interval into several updates gives exactly the same position as one update of
  the same flicks;
- with FPS ≤ 240 and length ≤ 2^20 every value stays below 2^58: no overflow, no wide
  arithmetic;
- a looping clip wraps with `(position + delta mod end) mod end`, a non-looping clip finishes
  when the delta reaches its end: constant time however long the update. 1000 loops at 60 Hz
  return exactly to the start.

`timelinePosition()` gives the fractional timeline position as a double (for display and for
sampling within a frame), `timelineFrame()` the whole frame, and `frameIndex()` /
`currentSprite()` the frame shown (a binary search over the clip's exposure starts).

## Playback

`AnimationPlayer` holds an `AnimationClipRef`: the shared resource plus a clip index. The clip
stays alive as long as any player uses it, even if the resource cache unloads it.

**Status** is one of:
- `Stopped`: on the first frame, not advancing (a new player is stopped with no clip);
- `Playing`;
- `Paused`;
- `Finished`: a non-looping clip has reached its end and stays on its last drawing.

**Controls:**

| Call | Effect |
|---|---|
| `play(clip)` | Selects and plays `clip`. If `clip` is already selected and **playing or paused**, nothing changes (it returns false). Movement code may request the same clip every frame. If the clip is selected but **stopped or finished**, it starts again from the beginning. A different clip starts from its first frame. |
| `restart()` | The current clip from the beginning, playing. |
| `playbackGeneration()` | Names the current playback. It changes when a playback starts (`play` returning true, `restart`) or is stopped (`stop` from another status). Pause, resume, advancing, finishing and changing texture page keep it, so "same generation and Finished" means the playback that was started has finished. |
| `stop()` | Back to the start, not advancing. |
| `pause()` / `resume()` | Playing ↔ paused, keeping the fraction; no effect in other states. |
| `advance(flicks)` | Advances a playing clip. Returns `{finished}`, which is true only in the update where a non-looping clip completes, never again after that. |

Script controls (`play_animation`, `pause_animation`, …) and their waits
([Adventure.md](Adventure.md#animation-operations)) observe the same statuses and generations,
per playback channel (below).

**Saving state:** `AnimationPlayer::State` is six plain values: whether a clip is selected, the
status, the position, the generation, the speed and the speed remainder (below). The clip is saved
separately by name. `fits(clip, state)` says whether a state is one the clip can be in, and
`restoreState` refuses any other:
- `Stopped`: position 0;
- `Playing` or `Paused`: position below `length × 705 600 000`;
- `Finished`: a non-looping clip, at exactly its end;
- every status: a speed in the valid range, a remainder below 2^20, and a remainder of 0 unless
  playing or paused.

### Playback speed

A player plays its clip at a **speed**: a multiplier of the clip's authored rate. A 24 FPS clip at
speed 2 moves through its timeline at the rate of 48 FPS; the resource's `fps` never changes, and
nothing is copied. Scripts set it per channel with `set_animation_speed`
([Adventure.md](Adventure.md#animation-operations)).

| | |
|---|---|
| Range | 0.001 to 1000. Zero, negatives, NaN and infinities are refused: pausing is `pause_animation`, and there is no reverse playback |
| Representation | unsigned fixed point with 20 fraction bits (1.0 = 2^20): a script's speed is rounded once to the nearest 2^-20 (about 9.5 × 10^-7) and reads back as that value |
| Default | 1.0, for every new player (a new actor, object, layer, item or cursor) |
| Lifetime | the player's (a channel's), not a playback's: it stays when another animation plays on the channel, on restart, stop, turning and saving, until the designer changes it |

**Advancing.** An update of *d* flicks moves the clip by *c* flicks of clip time:

    c = floor((d × s + r) / 2^20),   then   r = (d × s + r) mod 2^20

where *s* is the speed in units and *r* the **remainder**: the fraction of a flick of clip time
not yet used, carried to the next update. The product is formed in 128 bits
(`Core/Common/WideMath.h`, portable to every compiler), so it never overflows; *c* is then capped
at `maxAdvanceFlicks` (10^6 s), like engine time, and the position advances by *c* × fps units as
before. So:
- at speed 1.0, *c* = *d* and *r* stays 0: playback is exactly what it was without speeds;
- any split of the same flicks into updates gives the same position and remainder, so update
  rates and irregular frames do not change the result (within the half-flick rounding of each
  update's seconds, as before);
- the remainder starts at 0 with every new playback (`play` of a new clip, `restart`), is 0 while
  stopped or finished, and stays across pause, resume, speed changes, turning and restoring;
- changing the speed changes nothing else: not the position, the status, the generation, the
  precedence or the operation; it takes effect at the next advance. A paused, finished or stopped
  playback stays as it is.

A script waiting for a playback sees it end when the speed-adjusted timeline reaches the end: no
timer estimates it.

## Playback channels

An entity can play several animations at once, each on its own **channel**. Every animated
entity has them: actors, room and interface objects, and scenery layers
(`Source/Room/AnimationChannels.h`).

- **`base`** always exists. Walking, `set_animation`, speech's talk animation and every script
  call without a channel use it, so games that never name a channel behave as before.
- **Declared channels** are listed in the resource, besides base:

  ```json
  "channels": ["expression", "gesture"]
  ```

  on the actor resource's root, or on an animated object or layer next to `animations`. Names
  are identifiers, unique, never `base`; at most 15. Naming a channel the entity does not declare
  is an error ("actor 'hero' has no animation channel 'gesture'"); nothing changes.
- **Any animation on any channel.** Channels are not tied to animations: an actor's
  directional animations resolve for its facing on every channel.

Each channel has its own logical animation, its own `AnimationPlayer` (status, position,
generation) and a **precedence**: a number from the entity's own counter.

### Precedence: the latest started wins

Of the channels that contribute, the one with the highest precedence wins what it animates: for
sprite animations the whole sprite, for a rig each node property its clip has a track for
([Rigs.md](Rigs.md)). base has no special rank. A channel takes the entity's newest precedence
only when a playback really starts from a request:
- another animation is played on it, or a stopped or finished one is played again;
- it is restarted.

An explicit request (`play_animation`, a line's talking animation) for **another logical
animation** is a new playback even when it resolves to the clip already playing or paused (a
`talk` and a `smile` drawn by one clip): it starts from the beginning with the next playback
generation and the newest precedence, the previous playback ends as replaced (its waiter is
cancelled), the new animation's completion behaviour applies, and the channel's speed stays.
Selections the engine makes are not requests: walking on, a new walk, settling the idle and
turning keep a playback of the same clip going (an idle and a walk sharing a clip never restart
each other).

These keep the precedence:
- a request for the animation the channel is already playing or paused on (a no-op: the same
  playback goes on), whatever its clip;
- pausing, resuming, advancing, finishing and stopping;
- turning: the same animation resolved for another facing.

**Contribution** follows the playback status:

| Status | Contributes |
|---|---|
| Playing, Paused | yes (a paused channel keeps its pose) |
| Finished | if its completion behaviour is `hold`; not if it is `release` |
| Stopped | no |

When no channel contributes, sprite artwork shows the first frame of base's clip, as a stopped
entity always did.

### Completion: hold or release

Each logical animation may say what happens when its playback finishes:

```json
"wave": { "on_finish": "release", "south": { "resource": "main", "clip": "wave_south" } }
```

on an actor animation (next to the facings or `any`), or in an object or layer animation mapping
(`{ "resource": "main", "clip": "burst", "on_finish": "release" }`).
- `hold` (the default) keeps the last pose, as non-looping animations always did.
- `release` removes the channel's contribution once it finishes: what is under it shows again.

Both finish the same way: an operation waiting for the playback completes at the end of the
clip. A looping animation never finishes. The script language has no optional arguments, so the
completion behaviour belongs to the animation, not to each `play_animation` call.

### Turning

When an actor turns, every channel other than base resolves its animation for the new facing.
Turning is not a request: the channel keeps its precedence, and nothing starts playing, resumes
or is reported twice. What happens to its playback depends on its **completion contract**: a
playback of a looping clip never completes (its operation cannot be awaited), one of a
non-looping clip completes at its end.
- **Compatible** (the new clip loops, or does not, like the old one): the **same playback goes
  on**. Its generation, status and frame position carry over to the new clip. On a looping clip
  the position wraps; on a shorter non-looping clip a playing position past the end finishes it
  (reported as finished: its waiters complete). Nobody waiting for it is cancelled.
- **Incompatible** (looping changes) while playing or paused: the playback **ends as
  "replaced"** (its waiters are cancelled once, as when it is replaced by a script) and a **new
  playback** (the next generation) goes on at the same frame position (wrapped, or clamped and
  finished at once), with the same status (paused stays paused) and precedence. A later
  `play_animation` of the same animation returns an operation for the new playback, awaitable
  exactly when its clip does not loop. Designers may give the directions of one animation
  different looping; turning simply never lets an operation outlive its contract.
- A **finished** playback stays finished at the end of a non-looping clip; on a looping clip it
  is stopped (it was reported already; nothing replays). A **stopped** one stays stopped.
- An animation with **no clip for the new facing** stops on that channel (its waiters are
  cancelled, "replaced"). Turning never fails because of another channel. Turning back finds the
  clip again, stopped.
- base keeps its 4.9 behaviour: a different clip starts from its beginning
  ([Actors.md](Actors.md#facing-and-directional-animation)).
- **`preserve_phase`** (an actor animation's opt-in, [Actors.md](Actors.md#keeping-the-phase-across-directions)):
  a playing or paused playback keeps its normalised phase, floor(position × new length / old
  length), instead of the frame position, on every channel, base included (which then does not
  start over). The looping rule above still decides whether it is the same playback.

### Walking and pausing

Walking selects its clips on base only. A gesture on another channel goes on while the actor
walks, turns and arrives, and a walk is never cancelled by a request on another channel. (A
request on base still stops the walk, as before.)

Game pause freezes every channel of a pauseable entity; `pause_animation` pauses one channel.

### Animation versus animated properties

Animation plays authored frames or rig clips; an animated property operation (`move_to`,
`rotate`, `scale_to`, `fade_to`, `tint_to`, [Adventure.md](Adventure.md#animated-properties))
changes one property of the entity over time by script. They are independent: an actor can walk
on base and wave on a gesture channel while it turns twice and fades, and the clips keep their
own frame time. `pause_animation` and `set_animation_speed` act on playbacks only; an operation
goes on through them, and a playback goes on while operations run. Game pause freezes both for a
pauseable entity. A rig clip's node rotation and the actor's rotation add up on screen
([Rigs.md](Rigs.md#placement-in-the-room)).

### Reports and saving

Each channel reports its own playback ends with the channel's index
(`RoomEventListener::playbackEnded`), so an operation is identified by entity, channel and
generation ([Adventure.md](Adventure.md#animation-operations)).

`AnimationChannels::State` holds, per channel in declaration order, its name, logical
animation, completion behaviour, player state, precedence and last reported generation, and the
precedence counter. Restoring checks it against the resource: the same channel names, an
existing animation for each one used (and a clip for the facing if the playback has one), the
animation's completion behaviour, a player state that fits the clip, and precedences that are
unique among started channels and below the counter ([Snapshots.md](Snapshots.md)).

## Not included

Keyframe tracks belong to rig clips ([Rigs.md](Rigs.md)), not to sprite animations. There are
no blending, cross-fading, state machines,
skeletal animation, fractional FPS (23.976), runtime atlas packing or automatic page splitting.
On base, changing direction starts the new clip over unless the animation has `preserve_phase`:
see [Actors.md](Actors.md#facing-and-directional-animation). Channels have no priorities, weights,
blending or layers within a channel; there is no per-call completion override.

## Tests

`Tests/Animation/AnimationTests.cpp` covers:
- the format and its validation with fake image-size and spritesheet functions: direct images,
  sheet sprites on several pages and sheets, aliases, mixed clips, default hold, invalid FPS and
  holds, both or neither artwork source, unknown aliases and sprites, the length limit, missing
  sheets and images keeping their codes;
- loading from assets through the shared caches;
- `animationFlicks`: exact common rates, rounding, invalid and huge deltas;
- 13 FPS, which does not divide the flick rate: one second is exactly 13 timeline frames (in one
  update or at 60 Hz), a boundary between two flicks is crossed by the position arithmetic,
  exposures change exactly at their boundaries, and irregular updates stay within half a flick
  each;
- playback: the 24 FPS fractional table, exact exposure boundaries, ones, twos and threes, mixed
  holds, FPS 1 to 240, update rates 25 to 240 Hz and irregular ones, split versus whole intervals,
  multiple loops in one update, 10^6 s and `uint64` maximum updates, no drift over 1000 loops,
  completion firing once, pause and resume keeping the fraction, stop, restart, the same-clip
  rules, switching clips, texture pages not affecting playback, independent players, a clip
  outliving its cache entry, and `fits` / `restoreState`;
- playback speed: the fixed-point conversion and its range (0.001 to 1000, NaN, infinities, zero
  and negatives refused), 0.25, 0.5, 2 and 1000 times the rate, speed 1.0 bit-identical to
  unscaled playback for every update size, a minute at speed 1/3 in one update and in thousands
  of irregular ones ending on the same position and remainder, a change while paused moving
  nothing, completion at the speed-adjusted end, speed kept across stop, restart and another
  clip, the 10^6 s cap at 1000x, and restoring speed and remainder.

Animation events: `Animation_DecodesClipEventsInTimelineOrder`, `Animation_InvalidClipEvents` and
`Clip_DecodesAndValidatesEvents` (the format in both clip kinds: order, repeats, the endpoint
rule, names, limits); `AnimationEvents_*` (exactly-once timeline order, boundaries, skipped
frames, every wrap of a loop, any split of an interval, pending starts and what does not reach
them, speed changes, the bounded count of a 10^6 s update at 1000x); `ObjectChannels_ReportTheirEventsInOrder`
(channel order, events before the finish, a hidden base reporting, pause, restart);
`RiggedActor_TurningReachesNoEventsOfItsOwn`; and in `Tests/Adventure`:
`Runtime_AnimationEventsRunTheirHandlersOnceInOrder`, `Runtime_AnimationEventHandlersAreOrdinaryCoroutines`
(waiting, replacing, leaving the room, missing handlers and handlers with parameters),
`Runtime_ChainedWalksDoNotRepeatTheWalkClipsStart` (`walk_to` and `force_walk_to` chains),
`Runtime_InterfaceObjectsReachTheirEvents` and `Animation_RestoredGamesReachTheSameEvents` (saved
with starts pending and a handler waiting).

`preserve_phase`: `ActorAnimation_PreservePhaseIsAnOptionalBoolean`,
`RiggedActor_PreservePhaseMapsTheNormalisedPosition` (base and another channel, different
lengths and frame rates, fractional positions, speed kept, turning back never moving forward),
`RiggedActor_PreservePhaseEdgesAndWhatItLeavesAlone` (the last unit before the end, paused,
stopped, looping changes, and the behaviour without it) and
`Runtime_WalksTurnAtTheSamePhaseWithPreservePhase` (a sprite actor's walk turning at an arrival).

`Tests/Core/WideMathTests.cpp` checks the portable 128-bit multiply, add and divide against known
values and, where the compiler has `__int128`, against it for 20 000 spread operands.

`Tests/Animation/SpriteSheetTests.cpp` covers the spritesheet format ([Sprites.md](Sprites.md)).

Playback channels are covered by:
- `Tests/Room/ActorTests.cpp` (`ActorChannels_*`): declarations and their errors, unknown
  channels changing nothing, latest-started precedence (no-op requests, pause and resume keep
  it; a new base request or a restart takes it), hold and release, stopping removing a
  contribution, the legacy stopped look, turning (the same playback carried over, wrapping, a
  missing facing stopping only that channel), and channel state round trips with every rejection;
- `Tests/Room/ObjectAnimationTests.cpp` (`ObjectChannels_*`): the room format (`channels`,
  `on_finish`), objects and layers, per-channel end reports, restoring, another logical
  animation of the playing clip (`ObjectChannels_AnotherAnimationOnTheSameClipIsANewPlayback`);
- `Tests/Adventure/AdventureTests.cpp` (`Adventure_ChannelsHaveTheirOwnPlaybacks`): the script
  overloads, a gesture during a walk, per-channel operations and cancellation, unknown channel
  errors;
- `Tests/Adventure/SnapshotTests.cpp` (`Animation_RestoredChannelsMatchUninterruptedPlayback`):
  a game saved during a gesture on another channel while walking continues exactly like the
  uninterrupted one, and an operation naming an unknown channel is rejected;
  `Animation_RestoredFractionalSpeedsMatchUninterruptedPlayback`: a rig with three channels at
  speeds 0.37, 1.73 and 0.61, saved with a carried remainder, continues bit for bit, and invalid
  speeds and remainders are refused without changing the game.

Playback speed in scripts: `Adventure_AnimationSpeedIsPerChannelAndKeptAcrossAnimations` (a
waiting script resumes at the speed-adjusted end; channels independent; the speed stays for the
next animation), `Adventure_InvalidAnimationSpeedsAreErrors`, and
`RiggedActor_ChannelSpeedSurvivesChangesAndTurning` (generation, precedence and position kept;
speed kept across an incompatible turn and another animation).

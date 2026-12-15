# Rigs, nodes, keyframe clips and poses

A **rig** (`*.rig.json`) is a reusable hierarchy of named **nodes**. Each node is a 2D transform
with visual properties and, optionally, a sprite. A **keyframe clip** (`*.clip.json`) animates
node properties over time with **tracks** of keyframes. Evaluating a rig with the clips that
currently play on it gives a **pose**: where every node is and how it looks at that moment.

A rigged character is built from parts (torso, head, arms, eyes, mouth) instead of whole
drawings. One rig can be shared by many actors, and one clip ("wave") can be reused by every
actor with a compatible rig. Sprite animations (`*.anim.json`, [Animation.md](Animation.md))
stay as they are: rigs are an additional way to animate, not a replacement.

The code is in `Source/Animation` (library `schuimm_animation`), like the rest of the animation
system, and depends on no graphics, actors, rooms or scripts:

| File | What it holds |
|---|---|
| `Rig.h` | `Rig`, `RigNode`, `NodeValues`, the animatable `NodeProperty` list and the limits |
| `RigLoader.h` | the rig format: `decodeRig`, `loadRig` |
| `KeyframeClip.h` | `KeyframeClip`, `Track`, `Keyframe`, `Interpolation`, `sampleTrack` |
| `KeyframeClipLoader.h` | the clip format: `decodeKeyframeClip`, `loadKeyframeClip` |
| `Pose.h` | `bindClip`, `BoundClip`, `Pose` (evaluation, composition, drawing order, bounds) |

Rigs and clips are immutable once loaded and shared through `shared_ptr`; each entity that uses
them keeps its own pose and playback. Actors use them through a `rig` in their resource
([Rigged actors](#rigged-actors)). A player's `AnimationClipRef` holds either a sprite clip or a
bound keyframe clip; `AnimationPlayer` needs only the timing both have (`fps`, `length`, `loop`),
so playback, waiting, completion and saving work the same for both.

## Terms

| Term | Meaning |
|---|---|
| **Rig** | a hierarchy of named nodes with a rest pose |
| **Node** | a transform with visual properties and an optional sprite |
| **Root** | a node without a parent (a rig may have several) |
| **Rest pose** | the value of every node property when no clip controls it |
| **Keyframe clip** | a timeline (FPS, length, loop) of tracks |
| **Track** | the keyframes of one property of one node |
| **Keyframe** | a value at a timeline frame, with the interpolation towards the next keyframe |
| **Pose** | the evaluated state of every node at one moment |
| **Draw order** | the order in which node sprites are drawn, independent of the hierarchy |

## The rig format, version 1

```json
{
  "version": 1,
  "spritesheets": { "puppet": "Actors/Puppet/puppet.sprites.json" },
  "nodes": [
    { "name": "root" },
    { "name": "torso", "parent": "root", "position": [0, -40],
      "sprite": { "sheet": "puppet", "sprite": "torso" } },
    { "name": "head", "parent": "torso", "position": [0, -38], "draw_order": 1,
      "sprite": { "sheet": "puppet", "sprite": "head" } },
    { "name": "arm_back", "parent": "torso", "position": [-6, -30], "rotation": 10,
      "draw_order": -1, "sprite": { "image": "Actors/Puppet/arm.png", "pivot": [4, 2] } }
  ]
}
```

| Property | Type | Meaning |
|---|---|---|
| `version` | integer | `1` |
| `spritesheets` | object | optional aliases of spritesheets, as in animation resources ([Animation.md](Animation.md)) |
| `nodes` | array | 1 to 1024 nodes, in **declaration order** |

A node:

| Property | Type | Default | Meaning |
|---|---|---|---|
| `name` | identifier | required | unique within the rig; clips address the node by it |
| `parent` | node name | none (a root) | another node of the rig, declared anywhere in the list |
| `sprite` | artwork | none | `{ "sheet", "sprite" }` or `{ "image", "source", "pivot" }`, as in animation frames |
| `position` | `[x, y]` | `[0, 0]` | offset from the parent's origin, in the parent's space (pixels) |
| `rotation` | number | `0` | degrees, clockwise on screen; at most 10^6 either way |
| `scale` | `[x, y]` | `[1, 1]` | horizontal and vertical factors, −1000 to 1000 (0 and negative allowed) |
| `opacity` | number | `1` | 0 to 1 |
| `tint` | `"#RRGGBB"` | `"#FFFFFF"` | an opaque colour that multiplies the artwork |
| `visible` | boolean | `true` | an invisible node hides its children as well |
| `flip_x`, `flip_y` | boolean | `false` | mirror the node, and its children, about its origin |
| `draw_order` | integer | `0` | lower values are drawn first; −10^6 to 10^6 |

A node without a sprite only carries its children (a hip, a shoulder, a "root" to move the whole
figure). **The sprite's pivot is the node's attachment point**: the pivot is placed on the
node's origin, and the node rotates and scales about it. There is no separate node pivot. Put an
arm sprite's pivot on its shoulder joint and the arm swings from the shoulder.

Checks (every error names the file and the property path, e.g.
`puppet.rig.json: nodes[3].parent: unknown node 'tors'`):
- duplicate names, unknown parents, a node that is its own parent;
- cycles: `nodes[1].parent: the parents form a cycle (a -> b -> c -> a)`;
- more than 64 levels (`maxRigDepth`, a root is level 1) or more than 1024 nodes;
- values out of range, non-opaque tints, wrong types, unknown properties, duplicate keys;
- unknown spritesheet aliases or sprites, missing or empty images, rectangles outside their image.

## The keyframe clip format, version 1

```json
{
  "version": 1,
  "fps": 24,
  "length": 48,
  "loop": true,
  "spritesheets": { "puppet": "Actors/Puppet/puppet.sprites.json" },
  "tracks": [
    { "node": "head", "property": "rotation", "keyframes": [
      { "frame": 0, "value": -5, "interpolation": "ease_in_out" },
      { "frame": 24, "value": 5, "interpolation": "ease_in_out" },
      { "frame": 48, "value": -5 } ] },
    { "node": "mouth", "property": "sprite", "keyframes": [
      { "frame": 0, "value": { "sheet": "puppet", "sprite": "mouth_closed" } },
      { "frame": 12, "value": { "sheet": "puppet", "sprite": "mouth_open" } },
      { "frame": 18, "value": null } ] }
  ]
}
```

| Property | Type | Meaning |
|---|---|---|
| `fps` | integer | timeline frames per second, 1 to 240 (as sprite clips) |
| `length` | integer | timeline frames, 1 to 2^20 |
| `loop` | boolean | whether playback wraps from the end to the start |
| `spritesheets` | object | optional aliases, for sprite keyframes |
| `tracks` | array | 1 to 4096 tracks, at most one per node and property |
| `events` | array | optional [animation events](Animation.md#animation-events), `{ "frame", "event" }`: frames 0 to `length` (not looping) or `length − 1` (looping) |

A track has a `node` (a name, resolved when the clip is bound to a rig), a `property` and
`keyframes`: at least one, with strictly increasing `frame`s from 0 to `length`, and at most
65 536 keyframes in all the clip's tracks. A keyframe's `value` is written as in the rig's rest
pose; a sprite value is artwork or `null` (no artwork).

### Properties and interpolation

| Property | Kind | Interpolations |
|---|---|---|
| `position`, `rotation`, `scale`, `opacity`, `tint` | continuous | `linear` (default), `step`, `ease_in`, `ease_out`, `ease_in_out` |
| `sprite`, `visible`, `flip_x`, `flip_y`, `draw_order` | discrete | `step` only (default) |

The easings are the engine's (`Core/Common/Easing.h`, the same curves as camera movement):
`ease_in` is t², `ease_out` 1 − (1 − t)², `ease_in_out` 2t² below one half and 1 − 2(1 − t)² from
there. A tint blends each of its red, green and blue factors.

Sampling a track at a playback position:
- **Before the first keyframe**, its value holds; **after the last**, the last value holds.
- **Between two keyframes**, the interpolation of the **earlier** keyframe (the outgoing
  segment) decides. `step` keeps its value until the next keyframe, exactly on that keyframe's
  boundary. The others blend by the elapsed fraction of the segment, computed from the exact
  fractional position ([Animation.md](Animation.md#animation-time)): 0.6 of a timeline frame into
  a 10-frame segment is 6 % of the way, not 0 %.
- A keyframe may sit on the clip's end (`frame == length`): a non-looping clip finishes there.
- **No implicit wrap:** a looping clip never blends from its last keyframe back to its first. To
  loop smoothly, end with a keyframe equal to the first one at `length`.
- **Rotation is never wrapped:** 0 to 720 is two whole turns, and 350 to 10 turns back 340
  degrees, not forward 20.
- **An absent track does not control its property**, which then keeps its rest value (or the
  value another clip gives it, see below).

## Binding clips to rigs

A clip only names nodes. `bindClip(rig, clip, rigName, clipName)` resolves every track's node to
an index of that rig once, when the clip is loaded for it, and rejects a clip that names a node
the rig does not have:

```
Actors/Puppet/wave.clip.json: tracks[0].node: rig 'puppet' has no node 'hed' (the clip does not fit the rig)
```

Property kinds and values are checked when the clip is loaded, so an incompatible rig and clip
are always rejected before playback, never discovered during it.

A [compiled clip](Adventure.md#compiled-resources) (`*.clipb`) decodes into the same
`KeyframeClip` and binds the same way, so one binary serves every rig that names the clip. Rigs
are not part of a compiled clip's reuse key: a rig edit reuses the binary, and binding checks it
against the new rig on every build and every load. A compiled rig (`*.rigb`) decodes into the
same `Rig`, its sprites resolved; the reader rebuilds node depths and the evaluation order from
the parents. A compiled actor (`*.actorb`) names its rig and clips by path and binds them when it
loads, exactly as the JSON actor does.

## Pose evaluation

`Pose::evaluate(rig, contributions)` computes every node from scratch:
1. every node starts from its **rest pose**: nothing carries over from the previous evaluation,
   so a property a clip stops animating returns to its rest value at once;
2. the contributing clips, each with its own playback position, are applied **in ascending
   precedence**: each sets the properties it has tracks for, so for every node property the
   **latest-started contribution that animates it wins**, and a property nobody animates keeps its
   rest value;
3. transforms, visibility, opacity and tint are composed down the hierarchy (below);
4. the drawn nodes are sorted into drawing order.

Which clips contribute, and in what precedence, is decided by whoever plays them (playback
channels, [Animation.md](Animation.md#playback-channels)). The pose only applies them in the order it is given.

### Transforms

A node's local transform maps its own space into its parent's:

```
local = translate(position) · rotate(rotation) · scale(scale.x · fx, scale.y · fy)
```

with `fx = −1` when `flip_x` (and `fy` likewise). A node's world transform (node space → rig
space) is `parent.world · local`; a root's is its local transform. A node's sprite quad, in
sprite pixels with the pivot on the node's origin, is placed by

```
spriteTransform = world · translate(−pivot)
```

The whole chain, outermost first, is:

1. room or camera projection (when drawn in a room);
2. actor-level transform: ground point, effective scale (per axis), directional mirroring, then
   the actor's rotation about the ground point;
3. the node's ancestors, root first;
4. the node's own local transform;
5. the sprite's pivot offset.

These are full 2×3 affine matrices (`Core/Common/Transform2D.h`), multiplied as they are and
never decomposed into position, rotation and scale. A rotated child of a non-uniformly scaled
parent therefore **shears**, as artwork attached to a stretched part should.

A transform with zero determinant (a scale of 0) is valid: its sprite degenerates to a line or a
point and draws nothing visible.

Rotations by whole quarter turns (90, 180, −270, 3690 degrees…) are exact: their sines and
cosines are exactly 0 and ±1, never a floating-point residue such as sin(π) ≈ −8.7·10⁻⁸, so
pixel art turned by a quarter stays on whole pixels and measures to whole numbers.

### Visual inheritance

- **Visibility:** a node is shown only if it and every ancestor are visible.
- **Opacity:** the node's own times its parent's effective opacity.
- **Tint:** the node's own red, green and blue factors times its parent's effective ones.

Opacity and tint are straight values; the renderer converts the final colour to premultiplied
alpha once, when it draws (as for every sprite, [Graphics.md](Graphics.md)).

### Drawing order

The hierarchy decides how nodes move, not how they overlap. The drawn nodes (shown, with a
sprite, effective opacity above 0) are sorted by `draw_order`, and nodes with equal
`draw_order` in **declaration order** (their order in the rig's `nodes` list), so the order is
stable and never depends on evaluation details. A child may be drawn behind its parent, and a
clip with a `draw_order` track can move an arm from behind the torso to in front of it.

### Bounds

`Pose::bounds(outer)` is the smallest rectangle around every drawn sprite's transformed quad
(through an optional outer transform, such as an actor's placement). It is the size of a rigged
figure for measuring and for placing speech.

### Determinism and memory

Evaluation is deterministic: the same rig, clips and positions give bit-identical results. The
pose sizes its buffers for its rig on the first evaluation and reuses them; evaluating the same
rig again allocates nothing, so a pose can be evaluated every frame. Callers keep a pose per
entity and evaluate it only when something changed.

## Rigged actors

An actor resource uses either traditional artwork (`animation_resources`, sprite clips) or a
rig, never both ([Actors.md](Actors.md#the-actor-resource-format-version-1)):

```json
{
  "version": 1,
  "id": "puppet",
  "rig": "Actors/Puppet/puppet.rig.json",
  "channels": ["gesture"],
  "animations": {
    "idle": { "any": { "clip": "Actors/Puppet/idle.clip.json" } },
    "walk": { "east": { "clip": "Actors/Puppet/walk.clip.json" },
              "west": { "clip": "Actors/Puppet/walk.clip.json", "flip_x": true } },
    "wave": { "any": { "clip": "Actors/Puppet/wave.clip.json" }, "on_finish": "release" }
  },
  "default_animation": "idle",
  "default_facing": "east"
}
```

- A rigged actor's mapping is `{ "clip": <*.clip.json>, "flip_x" }`; facings, `any`,
  `fallback`, `on_finish`, channels, movement and every other actor property work as for
  traditional actors.
- **Binding happens once, when the actor resource loads.** Every clip the actor names is bound
  to its rig (`bindClip`); a clip that does not fit the rig fails the actor resource then, with
  the mapping's path (`puppet.actor.json: animations.wave.any.clip: ...`). A clip named by several
  mappings is bound once and shared, so the east and west walks above are the same clip (only
  the mirroring differs).
- Rigs and clips are cached by the actor library (`ActorLibrary::loadRig`,
  `loadKeyframeClip`) and shared by every actor resource that names them; each actor resource
  binds the clips it uses to its own rig.

### Channels and the pose

The actor's playback channels play keyframe clips exactly as they play sprite clips: the same
`play_animation`, `stop_animation`, completion (`hold`/`release`), waiting and events
([Animation.md](Animation.md#playback-channels)). Every contributing channel adds its clip at its
own position, in ascending precedence (`AnimationChannels::contributions`), so per node property
**the latest-started channel that animates it wins**, base included. With no contributing
channel (all stopped or released) the rig shows its **rest pose**: a rigged actor never
disappears because its animation stopped.

Each actor keeps one `Pose` (`ActorInstance::pose()`), evaluated on demand and only again when a
contribution changed (another clip, another position, a channel starting or stopping);
drawing, picking and measuring share it. Contributions are gathered into a fixed array of at
most 16 (the channel limit), so a frame allocates nothing once the pose's buffers are sized.

### Placement in the room

`ActorInstance::rigTransform()` maps rig space into the room: the rig's origin on the actor's
ground point, scaled per axis by its effective scale (manual and perspective scale), and mirrored
horizontally when **base's** directional mapping has `flip_x`. The room's projection and the
actor's rotation, tint, opacity and light apply on top, as for every actor.

**The whole rig turns and scales as one.** `set_rotation`, `set_scale` and their animated forms
(`rotate`, `scale_to`, [Adventure.md](Adventure.md#animated-properties)) act on the actor, not
on nodes: every node turns about the ground point and stretches along the actor's own axes, and
the clips go on posing the nodes inside that frame. A node's own rotation track and the actor's
rotation add up on screen but never meet in the data; the actor's authored hit area turns and
scales with it, never with the pose. Mirroring comes before the rotation, so a rig facing west
turns the same way on screen as one facing east.

**Actor-wide mirroring versus node mirroring.** All channels animate node properties within one
rig coordinate system, so which way the whole actor faces is decided by base alone: an overlay
(a gesture, a face, a blink) on another channel never mirrors the actor, whatever the `flip_x`
of its own mapping, and starting, replacing, pausing, finishing (hold or release) or stopping it
never turns the actor round. An unmirrored `"any"` overlay on a mirrored walk is the normal case:
a smile authored once works facing either way. Played on base, the same animation's mapping does
decide the mirroring. This is not an exception to latest-started precedence: base gains no
priority over node properties; the actor's orientation is simply not a node property. A node's
own `flip_x`/`flip_y` (rest pose or tracks) still mirror that node and its children, inside the
actor's mirroring. Drawing, picking, bounds and measuring all use this one mirroring
(`ActorInstance::flipX()`). Traditional sprite actors are unchanged: the channel whose sprite is
shown draws the whole actor, so its mapping mirrors it.

### Drawing

A rigged actor's draw item (`RoomDrawItem::parts`) holds its drawn node sprites back to front,
each with its full quad → room transform (`rigTransform · spriteTransform`) and its node's
inherited opacity and tint. They are drawn together, at the actor's place in the room's depth
order. Each becomes a `Sprite` with a `transform`, which the shared sprite batcher applies to
the quad's corners ([Graphics.md](Graphics.md#sprite-batching)): no backend change, and shear
survives. The colour is the item's tint × light × node tint, the alpha the item's opacity × node
opacity.

Textures are prepared with the room for **every** sprite the actor can show: its rig's rest
sprites and every sprite of every clip it names, so a sprite only a clip switches to is ready
before it is first shown (`ActorResource::forEachSprite`).

### Picking, bounds and measuring

- **Picking:** without a hit area, the drawn node sprites are tested front to back: the point
  goes through each part's inverse transform into sprite pixels and is checked against that
  image's alpha mask (every image the actor can show has one). A part with a singular transform
  (a scale of 0) covers nothing and is skipped; nodes outside the numerical limits are not drawn,
  so not picked either. A custom hit area replaces the artwork, as for
  traditional actors.
- **Bounds** (screen bounds, speech placement): `Pose::bounds(rigTransform)`, the rectangle
  around every drawn node sprite.
- **Measuring** (`get_size`, `get_width`, `get_height`, `get_hotspot`): the bounds of every drawn
  node sprite in rig space, mirrored as shown but not scaled (as a traditional actor's frame size
  ignores its scale), rounded up to whole pixels; the hotspot is the rig's origin within them.

### Saving

A rigged actor's channels are saved like any others: each channel's animation, playback state,
completion and precedence ([Snapshots.md](Snapshots.md#animation-playback)). Restoring checks
positions and statuses against the bound keyframe clip (its length and loop), and the pose
follows from the restored channels, so a restored actor shows exactly the pose it was saved
with. The rig, its clips, their spritesheets and every page and image they name are part of the
content fingerprint ([Snapshots.md](Snapshots.md#the-content-manifest)).

## Limits

| Limit | Value |
|---|---|
| Nodes per rig | 1024 (`maxRigNodes`) |
| Hierarchy depth | 64 levels (`maxRigDepth`) |
| Tracks per clip | 4096 (`maxClipTracks`) |
| Keyframes per clip, all tracks | 65 536 (`maxClipKeyframes`) |
| Clip length | 2^20 timeline frames (`maxClipLength`) |
| FPS | 1 to 240 |
| Rotation | ±10^6 degrees |
| Scale | ±1000 per axis |
| Draw order | ±10^6 |
| Evaluated node origin or drawn sprite corner | ±2^20 rig pixels per axis (`maxRigExtent`) |
| Composed linear factor (a, b, c, d) | ±65 536 (`maxRigLinearFactor`) |

### Numerical limits of evaluated geometry

Each value is limited on its own, but scales multiply down the hierarchy: three nodes scaled by
1000 make a 32-pixel sprite 32 billion pixels wide, and 13 overflow a float. So every evaluation
checks what the hierarchy composes, whatever the resources were accepted with (several channels
can animate different levels, interpolation passes through intermediate values, and the actor
adds its own scale):
- World transforms are composed in double. A node is **valid** when every coefficient is finite,
  its linear part is within `maxRigLinearFactor`, its origin within `maxRigExtent` and its parent
  is valid. An invalid node and all its descendants have no geometry: they are not drawn, picked,
  included in bounds or measured. Nothing is clamped (that would distort rotation and shear),
  and nothing is disabled for good: the next evaluation that brings it back in range shows it
  again.
- A valid node's sprite is drawn only if its four corners lie within `maxRigExtent`; a node
  whose sprite is too large, or that has none, still places its children.
- A singular transform (a scale of 0) is valid and supported: its sprite is drawn with no area,
  and it is never picked (it has no inverse, and none is invented).
- `Transform2D::inverse()` is computed in double and returns nothing unless every inverse
  coefficient is a finite float (a tiny determinant whose reciprocal overflows has no inverse).
  A representable inverse can still overflow on a point: a node rotated by -45 degrees with an
  x scale of 1e-38 has inverse coefficients near 10^38, whose float products of an ordinary
  room point overflow and cancel to NaN. Picking therefore maps every point with
  `Transform2D::applyChecked()` (double arithmetic; nothing unless the result is a finite
  float), and the sprite hit test refuses a non-finite point, a non-finite or empty destination
  and an empty source before it converts anything to a pixel index. Such a node is valid and
  drawn; tiny scales are not forbidden.
- In the room, the rig's extent times the actor's scales (at most 1000 each) stays far inside the
  float range, so rendering, picking, bounds and speech placement only see finite values.
- Measurements (`get_size`, `get_width`, `get_height`, `get_hotspot`) round up through a checked
  conversion; a size that could not be represented as an int is measured as nothing drawn (0 × 0,
  hotspot 0), consistently for all four. With the limits above this cannot happen for a rig.

## Not included

No skeletal mesh deformation, inverse kinematics, constraints, blending or cross-fading between
clips, animation state machines, rig changes at run time, node scripting or seeking.

## Tests

`Tests/Animation/RigTests.cpp` covers:
- the rig format: nodes, parents declared later, every rest-pose property and its default,
  sheet and image sprites, evaluation order, recorded sheets and images; duplicate names, unknown
  and self parents, cycles (also one reached through another node), the depth and node limits,
  out-of-range values, non-opaque tints, wrong types, unknown artwork, missing assets keeping
  their error codes;
- the clip format: tracks, default interpolations, shared and `null` sprite values, every
  rejection (missing fields, unknown properties and interpolations, duplicate tracks, keyframe
  order and range, keyframes on the clip's end, non-step interpolation of discrete properties,
  the keyframe limit);
- binding: node indices and the rejection of a clip that names an unknown node;
- sampling: holding before the first and after the last keyframe, step boundaries, linear and
  the three easings at exact fractional positions, unwrapped rotation, no wrap-around in looping
  clips, tint blending;
- poses: the rest pose, transform order through three levels against the explicit matrix product,
  shear under non-uniform scale, flips of a node and its children, inherited visibility, opacity
  and tint, drawing order independent of the hierarchy (and changed by a clip), latest-started
  precedence per property with fallback to the rest pose, sprite switching and hiding,
  fractional interpolation of position and scale, bounds, determinism and buffer reuse, singular
  transforms;
- loading rigs and clips from assets through the shared caches;
- exact quarter turns;
- the numerical limits: deep hierarchies with ordinary scales, composed scales beyond the limits
  (3, 13 and 64 levels of 1000) leaving every descendant without geometry and with finite
  transforms, origins beyond `maxRigExtent`, oversized sprites on valid nodes that still place
  their children, two channels scaling different levels, interpolation leaving the limits and
  coming back, zero and negative scales.

`Tests/Core/Transform2DTests.cpp` checks that inverses are only returned when representable
(non-finite input, a determinant whose float reciprocal overflows, coefficients beyond the float
range) and unchanged otherwise, and that checked application maps the review's nearly singular
case to a finite point and refuses non-finite results; `RiggedActorTests.cpp` picks around such
a node in a room (`RiggedActor_PickingANearlySingularNodeStaysDefined`, which UBSan flags
without the fix) and feeds NaN and infinity into the sprite hit test
(`RiggedActor_SpriteHitTestsRefuseNonFiniteValues`); `CheckedMathTests.cpp` checks `checkedCeilToInt`.

`Tests/Room/RiggedActorTests.cpp` covers rigged actors: loading the rig and binding each clip
once (shared by mappings), the sprites an actor can show, invalid resources (rig and
`animation_resources` together, wrong file kinds, a missing rig, a `resource` in a rigged
mapping, a clip that does not fit the rig); channels animating the pose by latest start,
`release` and `hold`, the rest pose with every channel stopped; the pose cache; drawing parts
with full transforms, mirroring and scaling about the ground point; bounds; picking through node
transforms (alpha, turned nodes, singular transforms, custom hit areas); and channel state round
trips with the refusal of a position past a clip's end; hidden nodes (neither drawn nor
picked), rigged actors as single entities in the room's depth order (overlapping, picked front
first, through a hidden part to the one behind) and the room's perspective scaling the whole rig
about its ground point; only base mirroring the rig (overlays started, replaced, held, released,
stopped; base turned under them; restored), node flips inside the actor's mirroring;
retargeting by looping contract (compatible and incompatible, paused, finished held, stopped,
shorter clips, missing clips, precedence and unrelated channels kept); and the refusal of
impossible channel states (reported active playbacks, reports ahead, generation 0, unreported
finishes, impossible stopped histories, unselected channels with a history, dropped or invented
clips, duplicate precedences, overflowing counters), with a cleared channel accepted.
`Tests/Graphics/RoomGraphicsTests.cpp` (`RoomGraphics_PreparesAndDrawsRiggedActors`) prepares
textures for rest and clip-only sprites and draws parts with their transforms, opacity and tint;
`SpriteBatcherTests.cpp` checks a sprite transform with shear.
`Tests/Adventure/RuntimeTests.cpp` (`Runtime_RiggedActorsMeasureEveryDrawnNode`) measures a rigged
actor through the script natives, and `SnapshotTests.cpp`
(`Manifest_RigsClipsTheirSheetsAndImagesAreListed`) checks the fingerprint;
`Animation_RestoredRigChannelsMatchUninterruptedPlayback` restores a rigged actor saved with a
walk on base, a wave and a nod waited for by a coroutine and a paused blink, and compares it frame
by frame (every node's evaluated values and the drawing order, channel statuses, positions,
precedences, the held and released completions, the coroutine's output) with an uninterrupted
session at an uneven frame rate, then refuses inconsistent channel states (a position past the
end, a finished loop, equal precedences, a changed completion).
`Animation_RestoredRetargetedRigMatchesUninterruptedPlayback` saves a rig after an incompatible
turn, with a looping operation held and a channel briefly beyond the numerical limits, refuses an
operation claiming to be awaitable on a looping playback, and continues exactly like the
uninterrupted game; `Animation_PlaybackStateIsCheckedAgainstItsClip` refuses operations waiting
for ended or older playbacks and duplicate operations, and checks that a restored playback, when
stopped, still reports its end. `Adventure_TurningToADifferentlyLoopingClipEndsThePlayback`
checks the waiters: cancelled once, the looping playback not awaitable, the next one completing.
`AdventureTests.cpp` (`Adventure_TheDemoPuppetIsDrawnAndPickedAsItsPartsMove`) checks the
ActorDemo puppet: one rig on two texture pages, and its raised hand picked only while the wave
holds it up. The demo itself is described in [ManualTesting.md](ManualTesting.md#the-hall-a-rigged-puppet-milestone-410-part-ii).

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
them keeps its own pose and playback.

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
2. actor-level transform: ground point, effective scale, directional mirroring;
3. the node's ancestors, root first;
4. the node's own local transform;
5. the sprite's pivot offset.

These are full 2×3 affine matrices (`Core/Common/Transform2D.h`), multiplied as they are and
never decomposed into position, rotation and scale. A rotated child of a non-uniformly scaled
parent therefore **shears**, as artwork attached to a stretched part should.

A transform with zero determinant (a scale of 0) is valid: its sprite degenerates to a line or a
point and draws nothing visible.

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

## Not included

No skeletal mesh deformation, inverse kinematics, constraints, blending or cross-fading between
clips, animation state machines, rig changes at run time, node scripting, seeking or animation
events.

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
- loading rigs and clips from assets through the shared caches.

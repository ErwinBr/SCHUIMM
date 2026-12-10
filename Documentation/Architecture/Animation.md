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
the sheets it uses (`spriteSheets`, sorted, each once) for the compatibility fingerprint
([Snapshots.md](Snapshots.md)).

### Pivot convention

A pivot is in pixels relative to the frame's source rectangle and is placed on pixel *edges*:
`[0, 0]` is the top-left corner of the top-left pixel, `[width, height]` the bottom-right corner
of the bottom-right pixel. Mirroring a frame mirrors its pivot to `width − pivot.x`. For a
character standing on the floor, put the pivot at the bottom-centre between its feet. See
[Sprites.md](Sprites.md) for pivots on trimmed and packed sprites.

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

Script controls (`play_animation`, `pause_animation`, …) and their waits are unchanged
([Actors.md](Actors.md)); they observe the same statuses and generations.

**Saving state:** `AnimationPlayer::State` is four plain values: whether a clip is selected, the
status, the position and the generation. The clip is saved separately by name. `fits(clip, state)`
says whether a state is one the clip can be in, and `restoreState` refuses any other:
- `Stopped`: position 0;
- `Playing` or `Paused`: position below `length × 705 600 000`;
- `Finished`: a non-looping clip, at exactly its end.

## Not included

Keyframe tracks belong to rig clips ([Rigs.md](Rigs.md)), not to sprite animations. There are
no animation events, blending, cross-fading, state machines,
skeletal animation, fractional FPS (23.976), runtime atlas packing or automatic page splitting.
Changing direction does not keep the phase of the previous clip: see
[Actors.md](Actors.md#facing-and-directional-animation).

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
  outliving its cache entry, and `fits` / `restoreState`.

`Tests/Animation/SpriteSheetTests.cpp` covers the spritesheet format ([Sprites.md](Sprites.md)).

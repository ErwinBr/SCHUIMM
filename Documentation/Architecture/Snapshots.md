# Session snapshots

A **session snapshot** is a detached, typed, in-memory copy of the logical state of a running
game session. The engine can capture one, destroy the session, rebuild it from the snapshot
without running lifecycle handlers, and continue exactly where it was. Milestone 4.8 Part II
built this; Part III adds save files ([SaveFiles.md](SaveFiles.md)) and the designer-facing
`save_game()` / `load_game()` functions. Nothing in this document is visible to scripts yet: hosts use it (the ActorDemo's
F5 and F9, see [ManualTesting.md](ManualTesting.md#actordemo)).

A snapshot covers compatibility, identities, the script state, the world, the operations in
progress, audio, the lifecycle and the playtime. It does not cover the player's preferences
(bus volumes, speech settings), input state (held keys, queued events) or the global pause.

## Representation

`SessionSnapshot` (`Adventure/SessionSnapshot.h`) holds plain values only: no runtime pointers,
handles, callbacks, caches, GPU textures, audio voices or decoder state. A snapshot is never
changed by later gameplay or by being restored, so it can be restored any number of times, and
it stays valid after its session is gone. Save files encode the records field by field
([SaveFiles.md](SaveFiles.md)); there is no reflection or general persistence framework.

## Compatibility

A snapshot can only be restored into the same game content and the same engine. Every component
of `SnapshotCompatibility` must match; a difference is an `Incompatible` error that names every
differing component (`snapshot incompatible: compatibility: differs: compiled program, media
assets`). There is no migration and no relaxed policy.

| Component | What it identifies |
|---|---|
| game id | the game resource's `"id"` |
| snapshot schema version | `snapshotSchemaVersion` (14 since Milestone 4.10 Part IV: 7 added playback speed, 8 animation events, 9 the channel of a line's talking animation, 10 animated items, 11 animated cursors, 12 the manual X/Y scale in every appearance, 13 animated properties, 14 every animated property, with interface fades as opacity operations): the layout of the snapshot records |
| engine compatibility version | `engineCompatibilityVersion`: raised by hand when the engine interprets the same content or state differently (2 since Milestone 4.10 Part IV: animated progress and colours computed bit-identically on every build) |
| native API | SHA-256 of `NativeRegistry::describeApi()`: every native function's signature and category, every engine enum with its members, the external resolver types; sorted, so registration order does not matter |
| compiled program | SHA-256 of the `.schb` without its compiler version (header bytes 12–15, informational) and its CRC (bytes 28–31) |
| authored resources | SHA-256 over the game's JSON resources |
| media assets | SHA-256 over the game's images, fonts and audio recordings |

The `.schb` CRC-32 still checks the file's integrity when it is loaded; it is not the
compatibility identity. The program's debug positions and source paths are deterministic and
relative to the asset root, so they are part of the fingerprint: recompiling the same sources
gives the same fingerprint on every platform, while an edited script (even a comment that moves
lines) gives another one. Editing a script source without rebuilding the program changes
nothing.

### The content manifest

`buildGameManifest` (`Adventure/GameManifest.h`) lists every file the game references, whether
or not it is loaded at the moment, by its normalised asset path with the SHA-256 of its raw
bytes:

* **program:** the compiled program;
* **resources:** the game resource, its rooms, the actors placed in them, the animation
  resources of actors, objects and scenery layers, the interfaces and the items;
* **resources** also include every spritesheet (`*.sprites.json`) an animation resource names,
  and a rigged actor's rig (`*.rig.json`), its keyframe clips (`*.clip.json`) and the
  spritesheets they name;
* **media:** scenery layer and object sprites, animation frame images, a rig's and its clips'
  images (rest sprites and sprites only a clip shows), every page image of every
  referenced spritesheet (used by a clip or not), item sprites,
  cursor artwork, fonts and audio recordings, and every room's light maps (selected or not) and
  texture scale map image.

Script sources, unreferenced files, documentation, preferences, saves, caches, absolute paths and
file times are not part of it. Entries are deduplicated and sorted by path; each component's
fingerprint is the SHA-256 of its entries' `path NUL hex-digest LF` lines. So moving the game
to another directory or platform keeps every fingerprint, and any byte changed in a referenced
file changes exactly its own component. The manifest uses the engine's own loaders, so a
missing or broken referenced resource is an error.

`GameSession::create` builds the manifest once and keeps it, with the resulting
`snapshotCompatibility()`, across restarts; nothing is hashed again for a capture or a restore.
The game's raw bytes are hashed, not a canonical form of the JSON: reformatting a resource is a
change. Each entry also records its kind (game, room, actor, …, image, font, audio), and the
manifest keeps the rooms' ids and paths in the game definition's order; the runtime registers the
rooms from it.

With [compiled resources](Adventure.md#compiled-resources), the game build makes the manifest:
it reads each compiled resource (the game definition, item, actor, spritesheet, animation
resource, rig, clip, room, interface) to find what it references, hashes the authored file at
each resource's logical path and the program it compiled, and writes the result as the
[runtime manifest](ResourceFormats.md#runtime-manifest). A compiled session reads that file and
hashes nothing. The fingerprints are the same in both modes, so a save moves freely between them.

## Identities

Runtime handles are never stored as the handles to restore: entity, sound and pause-key handles
come from a process-wide counter that is never reused, coroutines are slot and generation. A
snapshot gives each logical object a dense id in its **domain**, in discovery order: arrays,
images, completion tokens, behaviour instances, coroutines, execution owners, actors, objects
(room and interface objects), interfaces, items, sounds, rooms, pause keys and movement requests.

A **reference** in a snapshot is one of three things (`script::snapshot::Reference`):

* **null;**
* **live:** a record of its domain in this snapshot;
* **stale:** an object that no longer existed when the snapshot was taken. Stale identities have
  an id space of their own per domain, so two references to the same destroyed actor stay
  equal after a restore and references to two different ones stay distinct.

`CaptureIdentities` assigns the ids while capturing. `RestoreIdentities` binds every live id to
the handle of the object restoration created, and gives every stale id a handle of its own on
first use, from the domain's allocator: for entities, sounds and interfaces a fresh handle that
nothing ever owns, so it can never resolve and never collide with a later handle. A stale
reference is never resolved through authored identifiers, and it never becomes null.

## Script state

`Script/Runtime/ScriptSnapshot.h` captures and restores the script runtime of a session. It is
generic: engine references, pause keys and execution owners are mapped by the host through
`CaptureMapper` and `RestoreMapper`, so nothing in it knows rooms or actors.

**Records.** `ScriptSnapshot` holds:

* **values** (`ValueRecord`): every script type. Strings and vectors by value. Enums by their
  index in the program's enum table and their ordinal; strict program compatibility keeps the
  index stable. Engine references, coroutines, operations, arrays and images are references.
* **arrays:** element type and values. An array shared by several values (`ys = xs`) is one
  record, so the restored values share one array again.
* **images:** RGBA8 width, height and pixels. One record per distinct image (by identity, not by
  content), so `img == copy` stays true and two images with equal pixels stay two.
* **completion tokens:** state, whether the outcome was delivered, awaitability, result value,
  error and cancel reason. A token reached from anywhere is one record: a coroutine's register,
  a global, an array, the operation a coroutine waits for, an invocation's completion, or an
  engine operation the host captures.
* **globals:** one value per declared global, in declaration order.
* **behaviour instances:** behaviour index, self, instance variables and the expired flag, for
  every instance reached from a coroutine or captured by the host.
* **coroutines,** in scheduler order (their start order, which is the order they run in), each
  with:
  * its call frames (function, next instruction, register base, return register) and its whole
    register stack;
  * its behaviour instance;
  * where it resumes: not started, after the native call it suspended in, or preempted by the
    instruction budget (`BudgetPolicy::Preempt` only);
  * Ready or Waiting, a timed wait's remaining nanoseconds of unfrozen time;
  * its pause context (a reserved global key or a host key, and the explicit override) and its
    execution owner;
  * the operation it waits for, the register and native that receive the awaited result, and
    whether cancelling it abandons the operation;
  * its invocation completion, and whether the budget warning was reported.
* the number of **stale coroutine handles** and the scheduler's clock.

Coroutines that have ended are released at the boundary and are not captured; a handle that
referred to one is stale. A restored stale coroutine handle has a slot index above `0x8000'0000`,
which no scheduler reaches: it never resolves, and `cancel` on it does nothing.

**Capture** (`ScriptCapture`) needs a boundary: no scheduler update and no synchronous
invocation running, no after-update callbacks or cancellations queued; otherwise it is
ineligible. Every coroutine must run with the session's globals. The host captures its own
references to script objects through the same context, then `finish()` records the coroutines,
the globals and everything reachable from them, without recursion.

**Validation** (`validateScriptSnapshot`) is pure and runs before anything changes:

* record counts against the limits;
* every value against its declared type; enum ordinals against their enum;
* every reference, script domains against the snapshot's own records and host domains against
  the host's counts;
* global and instance variable layouts against the program, and behaviour self types;
* token outcomes;
* every coroutine:
  * frames: the function exists, the next instruction is inside it;
  * frame bases follow each other, and the register stack is exactly as large as its frames'
    registers;
  * each caller is right after a `Call` of the next frame's function, with that frame's return
    register;
  * the innermost frame matches its resume kind (after a `CallNative`, at the entry, or
    preempted only under the Preempt policy);
  * each register holds a value of its declared type, or None;
  * a behaviour's function runs with an instance of its behaviour;
  * the wait state is consistent;
  * an awaited result register belongs to the awaiting native's call and type;
  * a recorded result fits the awaiting native's result type;
  * an invocation completion is pending and belongs to one coroutine;
  * the call depth and register limits hold.

**Restoration** (`ScriptRestore`):

1. The host binds the behaviour instances it creates for its entities.
2. `prepare` creates images, tokens and arrays, then their contents, sets the instance
   variables and globals, creates the unbound instances, and builds the coroutines. It takes
   the scheduler, which must be empty: the handles the coroutines will get are fixed here, so
   values referring to them resolve.
3. The host restores its operations through `value`, `token`, `image`, `behaviour` and
   `coroutine`. Each producer attaches its own abandon handler again; abandon handlers are
   never recorded.
4. `commit` inserts the coroutines in snapshot order (`ScriptScheduler::restoreCoroutines`).
   It subscribes a waiting coroutine to its token if the token has not been delivered, links
   invocation completions so that abandoning them cancels their coroutine, and sets the clock.

Nothing runs during restoration:

* a suspended call continues after the instruction it was in; it does not start again;
* a token recorded but not delivered is delivered once, later, by whoever would have delivered
  it;
* a delivered result waits in its Ready coroutine as before.

Tokens of the old session are separate objects: resolving them changes nothing in the restored
one.

## The session API

`GameSession` (Adventure.md, "Game sessions and the host") offers the internal API; it is not
visible to scripts.

| Function | Effect |
|---|---|
| `snapshotIneligibility()` | Why the game cannot be captured now; nothing when it can. |
| `captureSnapshot()` | A detached snapshot; changes nothing. Ineligible when not at a boundary. |
| `validateSnapshot(s)` | Compatibility, then the script state and the world; changes nothing. |
| `restoreSnapshot(s)` | Validates, then replaces the running game by the snapshot. |

**The boundary.** A snapshot is taken between frames: after the ScriptHost update and before
the next `GameSession::update`. The game must be at rest there:

* no script is running and no synchronous invocation is in progress; the scheduler has no
  after-update callbacks queued;
* the persistent interfaces are initialised and every loaded interface is ready (none in its
  `init()` or `exit()`); no room `init()` runs;
* no room transition, interface unload or thumbnail capture is pending, and no restart or quit
  is requested; the session has not failed;
* no actor's idle animation is pending ([continuous walking](Adventure.md#continuous-walking)):
  it settles after the scripts of the frame of an arrival, so it never reaches a boundary; nor
  is a talking animation waiting to be released ([Speech.md](Speech.md#consecutive-lines)), for
  the same reason;
* no `save_game()` or `load_game()` is waiting: a waiting request has no record of its own. The
  save itself is captured through its own controlled path ([SaveFiles.md](SaveFiles.md),
  "Save continuation").

A paused game can be captured, and so can a game in the middle of its operations: walks,
interactions, animations, speech, fades, outcomes waiting for delivery (see "Operations"),
sounds and music (see "Audio"). An interaction whose handler dispatch is queued within the frame
cannot be at the boundary.

**Restoring** is transactional up to the point where the old game goes:

1. **Validate.** Compatibility (every component), the script state (`validateScriptSnapshot`)
   and the world. The world is checked against the session's content without changing it:
   the room's and every loaded interface's records are applied to scratch instances made from
   the same resources (positions, facings, scales, walk speeds, animation names, playback
   positions and clocks, text and fonts, flags), and every reference, behaviour, item, owner,
   pause key and presentation value is checked. Any failure leaves the running game as it was.
2. **Tear down** as `restart()` does: the player's preferences are kept, every coroutine ends,
   the old game goes.
3. **Rebuild** in a fresh runtime, without `start_game()` and without any `init()`, `ready()`,
   `exit()` or `inventory_changed()`:
   1. the interfaces in load order: the persistent ones exist already, the others are created;
      a persistent interface the snapshot does not have was unloaded and stays unloaded;
   2. the active room, created as on entry but without handlers;
   3. identities: every live record is bound to its new entity, stale ones get fresh handles;
   4. the script state is prepared, with the entities' behaviour instances bound;
   5. the entities' state (movement included), the inventory, rooms, camera, cursor, room fade,
      speech settings and the lifecycle tokens are applied (no events);
   6. the operations are rebuilt directly (not by replaying gameplay commands): the sounds and
      the music player, walks, interactions, animation playbacks, speech lines and recorded
      outcomes, each with its abandon handler re-attached;
   7. the coroutines go back into the scheduler; nothing runs;
   8. derived state: authored identifiers, the native cursor, and the hovered entity (recorded
      silently: no `mouse_over_changed()` for the restore itself).

   A failure here (it can only come from running out of memory or resources after the
   validation) is **fatal**: the session has failed (`failure()`), as after a failing restart.

The restored game is not paused (the global pause is transient), has no pending quit or restart,
and continues at its next update. Input state (held keys, queued events) is not part of a
snapshot.

## World state

`WorldSnapshot` records the entities in fixed orders; a live reference's id is the record's
index in its domain:

| Domain | Records |
|---|---|
| room | the game's rooms, in declaration order (always live while the game exists) |
| actor | the active room's actor placements, in resource order |
| object | the active room's objects, then each loaded interface's objects, interface by interface |
| interface | the loaded interfaces, in load order |
| item | the game's items, in declaration order |
| pause key | the room's own key, or an entity's handle, as coroutines carry them |
| owner | the session, the room, an actor of the room, or an interface |
| movement request | the actors' last movement requests, in actor order |
| sound | the session's playbacks (music included), in the order they were started |
| layer | the active room's scenery layers, then each loaded interface's layers, interface by interface |

Entities are restored by authored id, so references to them are remapped to the new handles.
A reference to an entity that no longer existed when the snapshot was taken (an actor of a room
left earlier, an unloaded interface) is **stale**: it gets a fresh handle that nothing owns, so
it never resolves, and two stale references to the same entity stay equal. A pause key of a
destroyed entity restores as a fresh key (pauseable, like any unknown key); an owner nobody has
any more as a fresh owner.

What is recorded:

* **Room:** the active room's id, its pauseability, its selected [light map](Rooms.md#light-maps)
  by name (`""` none; a name the room does not declare is rejected) and behaviour; the current
  and previous room and the entry object. Map images are never stored: they belong to the
  resource, whose media the compatibility check covers.
* **Actors:** name, position, facing, visibility, interactivity, pauseability,
  perspective scaling, walk speed, light map participation, the depth if fixed, the appearance (its manual X/Y scale and rotation included; never a flip), the playback channels
  ([below](#animation-playback)) and base's animation selection, the movement
  (status, request, requested and resolved destinations, the path, the next waypoint, the
  distance travelled along its segment and the mode: navigated or forced), and the behaviour. Each channel's flip and clip are derived again from its animation and the facing.
* **Objects** (room and interface): name, position, visibility, interactivity, pauseability,
  flags, the [depth](Rooms.md#depth) if fixed (room objects only), the
  [appearance](Rooms.md#projection-and-appearance) (parallax and zoom factor in rooms only), light map and
  [perspective](Rooms.md#perspective) participation (always off in interfaces), the text appearance, the playback channels, the run-time image (`set_image`:
  an image record and the display size), and the behaviour.
* **Depth** (actors, objects, layers): without a depth line the stored depth is one that was
  supplied, within ±1,048,576. With a line it is the reference depth's offset from y, within
  ±2,097,152, and the reference it gives within ±3,145,728: everything `set_depth` followed by a
  move can produce. Anything else is rejected.
* **Scenery layers** (room and interface), by id: position, visibility, pauseability
  (`null` inherits), `blocks_picking`, the depth if fixed (room layers only), the appearance, light map and perspective
  participation (always off in interfaces), and the playback channels. A static layer's (or
  static object's) record has only an unused base channel; one that names an animation, or one
  that names an animation the entity does not have, is rejected.
* **Interfaces:** id, position, visibility, modality, order, pauseability, the group opacity
  (any value from 0 to 1; its fade is an animated property), the behaviour, the layers and the
  objects.
* **Items:** name, visibility, interactivity, pauseability, position, opacity, tint and manual scale, the interface they are
  placed in, the behaviour, and an animated item's playback channels (restored onto its
  animations and checked like an object's; present exactly for the animated items); the possessed items in possession order; whether an
  `inventory_changed()` is still due.
* **Camera:** the effective position, the requested position (before the bounds:
  `Camera2D::requestedPosition`) and the zoom; the actor it follows, the smoothing and the dead
  zone; and the movement and zoom operations in progress, each with its start, destination,
  duration, elapsed time, easing and token. Bounds and viewport are derived from the room and the
  host. A restored operation continues from its original start along the same easing; its token's
  waiters are restored with the script state, and cancelling them stops it as before. Validation
  refuses non-finite values, a zoom (or zoom destination) outside the limits, negative or too
  large smoothing and dead zones, an unknown easing, a duration that is not positive (or longer
  than 3600 s), an elapsed time outside `[0, duration)`, an operation without a room and camera,
  an operation whose token is not a pending token of its own, and a movement while the camera
  follows an actor. The camera must also be where its operations put it:
  * **Zoom:** with a zoom operation, the saved zoom is the one its start, destination, duration,
    elapsed time and easing give (`cameraZoomAt`, shared with the update), at any elapsed time:
    the operation begins at the camera's zoom.
  * **Requested position:** with a movement that has had an update (elapsed time above 0), the
    requested position is the one the movement gives (`cameraPositionAt`). A movement that has
    not had its first update yet (started this frame, or while paused) is not checked against
    its start. It starts from the effective position, while the camera keeps its earlier
    requested position, perhaps beyond the bounds, until that update.
  * **Effective position:** the one the requested position, the room's bounds, the viewport and
    the zoom give.

  Every comparison is per axis: a coordinate's tolerance depends only on that coordinate's own
  values, so a huge destination on one axis does not loosen the other.
  * **Operation values** (the zoom and the requested position) are computed in double from
    float endpoints and then rounded to float. They may differ by one float spacing at the
    larger of the two values, for each machine's rounding, plus `16 · DBL_EPSILON ·
    (|start| + |destination|)` for the double arithmetic, whichever way a compiler contracts
    it.
  * The second term comes from the endpoints, so it also covers cancellation: a movement from
    −1e9 to 1e9 passes 0 with an error under 1e-5 pixels. For ordinary coordinates the
    tolerance is a few millionths of a pixel. At 5e8 it is 32 pixels, which is one float step
    there.
  * **The effective position** comes from float arithmetic in `Camera2D`. It may differ by 8
    float ulps of that axis's room extent (at least 1), about 0.06 pixels in a 65536-pixel
    room.
* **Camera availability:** the snapshot has a camera exactly when the session does. A session
  without a camera (a headless host may run without one; a camera needs no graphics device)
  refuses a snapshot with a camera, and one with a camera refuses a snapshot without. A
  camera-less snapshot must have no follow target and no camera operations: nothing could
  finish them.
* **Cursor:** the cursor or the item shown as cursor, whether it is visible, and an animated
  cursor's playback (present exactly when the selected cursor is animated; checked against its
  clip; restoring never restarts it). The playback must be one a cursor can reach: playing, or
  finished on a clip that does not loop; at speed 1 with no remainder; a generation from 1 to
  the playback counter's bound. Anything else (paused, stopped, finished on a looping clip,
  another speed) is rejected, never corrected. Animated item cursors are item records.
* **Speech settings:** `set_speech_*()` overrides of entities that still exist (overrides of
  destroyed entities can never apply again and are left out) and the narration position.
* **Room fade:** amount, target, rate, colour and token.
* **Lifecycle:** whether the game has started, and the tokens of `start_game()` and the room's
  `ready()` while they are watched.

Text layouts, textures, hit testing and the authored-identifier tables are derived again.

### Animation playback

An actor, object or layer stores its [playback channels](Animation.md#playback-channels): the
precedence counter and, for every channel in declaration order (base first), its name, logical
animation, completion behaviour (`hold` or `release`), precedence, the generation of the last
playback it reported as ended, and the player's state ([Animation.md](Animation.md#playback)):
whether a clip is selected, the status, the **position**, the generation, the
[playback speed](Animation.md#playback-speed) and its carried **remainder** (a fraction of a flick
of clip time, below 2^20 and 0 unless playing or paused), and whether its **start is pending**
(a playback started or restarted that has not advanced yet, so the events of its frame 0 are
still to come: only playing or paused, at position 0 with no remainder;
[Animation.md](Animation.md#animation-events)). The position is the exact integer timeline position, in
1/705 600 000 of a timeline frame, so the fraction of the current frame survives a save and a
restored game continues bit for bit like one that was never interrupted. There is no clock
remainder: animation time is converted statelessly from each update's delta. The clip is derived
again from the animation (and an actor's facing) and the state is checked against it:
- `Stopped` at position 0;
- `Playing` or `Paused` before the clip's end (`length × 705 600 000`);
- `Finished` only for a non-looping clip, exactly at its end.

A rigged actor's channels play keyframe clips; they are checked the same way, against the bound
clip's length and loop, and the pose follows from the restored channels ([Rigs.md](Rigs.md#saving)).

The channels are checked too: the same names in the same order as the resource declares; an
existing animation for each channel that has one; the animation's own completion behaviour;
precedences unique among the channels that have one and below the counter; a playing, paused or
finished playback has a precedence. Which channels contribute, and so what is drawn, follows from
the statuses, completion behaviours and precedences.

Every saved channel must also be a state the engine can reach. With *g* the playback generation
and *r* the generation last reported as ended (a playback's end is reported once: finished,
replaced or stopped):

| Channel | Must have |
|---|---|
| no animation selected | no clip, `Stopped` at 0, *g* = *r* = 0, precedence 0, `hold` |
| `Playing`, `Paused` | a clip, *g* ≥ 1, *r* = *g* − 1 (not reported yet), a precedence |
| `Finished` | a clip, *g* ≥ 1, *r* = *g* (its completion was reported) |
| `Stopped` | *r* = *g* or *r* = *g* − 1 (stopped, replaced or cleared playbacks keep their history) |
| any | *r* ≤ *g* ≤ 2^62 |

The clip is present exactly when the animation resolves to one: an object's or layer's always,
an actor's base always, and an actor's other channel only when its animation has a clip for the
saved facing (one cleared by turning to a facing without one has none). The precedence counter is
1 to 2^62 (`maxPlaybackCounter`), so neither the counter nor a generation can wrap around in a
restored game (at a new playback every frame, 2^62 is never reached), and precedences are never
renumbered. A state that breaks any of these, such as a playing playback already marked as
reported (which would make stopping it report nothing to its waiters), is rejected.

Anything else is rejected and changes nothing. Sprites, sheets and texture pages are never
stored: they belong to the resources and media the compatibility check covers, and the current
sprite follows from the clip and the position.

## Operations

`OperationsSnapshot` records the engine operations in progress, so a restored game continues
them exactly where they were; nothing is restarted, re-pathed or replayed.

* **Walks** (`walk_to`, `force_walk_to`, `walk_to_entity` and an interaction's approach): the
  actor, its movement request, the token, the target entity, and whether the player started it.
  A forced walk is restored as the straight line it was and is never replanned.
* **Interactions:** the actor, the target and event, the arguments while the handler is not yet
  dispatched, the room target, the completion token, the approach (a walk's request and the
  arrival pose: position, facing), and the handler coroutine once it runs.
* **Animation playbacks** (`play_animation`): the actor, object, layer or item, whether the
  animation is persistent (an interface object's or an item's), the channel by name, that channel's playback generation it waits for, and the
  token.
* **Animated properties** (`move_to`, `rotate`, `scale_to`, `fade_to`, `tint_to` and an
  interface's `fade_in` and `fade_out`, [Adventure.md](Adventure.md#animated-properties)): the
  actor, object, layer, item or interface, whether the operation outlives the room (an
  interface's, its children's or an item's), the property, its endpoints (the start, as it was
  read when the operation began, and the destination; for a rotation the start angle and the
  signed turn, so a restored turn of several revolutions goes on the same way round), the
  duration, the elapsed time, the easing, the token, and whether completing hides its interface
  (a `fade_out`).
* **Speech lines:** the id, the speaker (an entity or the narrator), the text, the time left,
  whether it is timed, the style (font, colours, outline, `show_text`), the voice sound, the
  pause context, the talking animation the line owns (on base the actor's animation selection,
  on another channel that channel's index and its playback generation; a generation older than
  the channel's current one means a script took the channel over), and the token. The text is laid out
  again.
* **Recorded outcomes:** tokens that natives completed during the last script update and that
  the next update delivers, in their publish order; they are delivered exactly once after a
  restore, as without one.
* **Save errors** (`get_save_error()`, [SaveFiles.md](SaveFiles.md), "Errors"): per running
  coroutine, the text of its last failed save operation. Errors of coroutines that have ended
  are not recorded.

Each restored operation re-attaches its abandon handler: cancelling a restored walk's caller
stops the actor, cancelling a speech line's caller removes the line, an interaction's caller
cancels the interaction, and an animated property's caller stops the property where it is (a
restored `fade_out` then never hides its interface), as for the original operations. A restored
animated property is replaced by a new operation or its setter, and completes once, like the
original. Outcomes recorded but not yet delivered when the snapshot was taken (a replaced
operation's caller, say) are delivered at the first update after the restore.

**Validation** checks, besides every reference: the actor exists and its movement matches the
walk's request (an idle actor has no request, a moving one a unique live one); the path points
are finite and inside the coordinate range, the waypoint and progress are in range, and a
moving actor can walk; every token is pending and used by one operation only; the arguments
match the handler's parameters; a playback's persistence matches its entity, its
channel is one the entity has, and its generation is not newer than that channel's restored
playback and does not name a stopped one; while its token is pending it names the channel's
current playback, which is playing or paused and not yet reported (an ended playback is reported
to its operation the moment it ends, which removes the record), and its token can be awaited
exactly when that playback's clip does not loop; no playback has two operations; speech line ids
are unique and below the next id, with one narration line and one line per speaker, a known
font and colours in range; an animated property's target is a live entity whose persistence
matches, with one operation per entity and property, a property the target has (an item is not
rotated, an interface has only a position and an opacity), endpoints of the property's kind in
its range (a position within the coordinate range, a normalized start angle and a turn of at
most ±1048576 degrees, a manual scale, an opacity, an opaque tint), a duration in (0, 3600], an
elapsed time below it, a known easing, a hide flag only on the opacity operation of a shown
interface that goes to 0 (a `fade_out`), and its entity where the operation puts it at that
elapsed time (per axis, within float rounding: before the first update that is the start; a
rotation compared on the circle, a tint exactly); the actor of a position operation is not
walking (a walk replaces it the moment it starts);
recorded tokens are completed and not yet delivered; a save error
belongs to a live coroutine with no other one and is 1 to 1024 bytes of UTF-8.

**Relationships.** Each record can be valid on its own and still not fit the others: a coroutine
waiting for a token nothing will resolve, a walk driving another actor, a fade that never
arrives. A restore refuses these too.

* **Producers.** Every *pending* token has exactly one producer at the boundary: a walk, an
  interaction, a playback, an animated property (an interface fade among them), a speech line, a sound waited on, the room fade, or
  a coroutine invocation (its completion: `start_game`, `ready()`, `trigger_event`, an
  interaction's handler). An interaction and its dispatched handler, whose completion is the
  interaction's, count as one. Resolved tokens need no producer: a recorded outcome waits only to
  be delivered. A pending lifecycle token (`start_game`, the room's `ready()`) belongs to a
  coroutine invocation; a token that cannot be awaited belongs to a looping animation's playback;
  a looping sound has no token (it never ends by itself). The consumers (the coroutines waiting)
  are checked by the script layer.
* **Movement.** An actor's movement must be one the engine makes (`MovementController::valid`):
  - **idle:** the default state;
  - **walking or cancelled:** a path of at least two points ending at the resolved destination,
    a next waypoint inside it (`1 ≤ nextWaypoint < path.size()`) and a distance on that
    segment;
  - **completed:** either the destination alone or the walked path;
  - **forced, also:** the requested destination equals the resolved one, and the path is one
    straight line of two points (or the destination alone when it completed at once).

  A walking actor must stand where its walk puts it. A cancelled or completed walk says nothing
  about the position, because the actor may have been moved since.
* **Walks.** A walk's live movement request is its own actor's. A request that is no longer the
  actor's is captured as stale and accepted. An approach (`walk_to_entity`, `interact`) is never
  a forced walk. An interaction's arrival request may be a completed forced walk: an actor that
  was already in place made no new request.
* **Interactions.** A live arrival request is the actor's own. A pending approach is a walk of
  the same actor that the interaction started (`playerInteraction`). A dispatched handler is a
  live coroutine whose invocation completion is the interaction's, running for the target's
  behaviour instance, with the target's handler of the event as its outermost function (the
  innermost may be anything it calls). It has no approach. A handler that has ended leaves the
  interaction resolved, never pending.
* **Fades** (the room, music voices) **arrive.** A value at its target is settled.
  Otherwise its rate is at least the distance left divided by the longest fade (3600 seconds):
  every fade starts at distance ÷ duration and only gets closer, so a slower rate (0 included)
  cannot come from the game. Targets are 0 or 1.
  * The room fade moves without a token (a transition's), but a token means it has not arrived.
  * An interface fade is an animated property, checked as one.

## Audio

`AudioSnapshot` records every playback of the session (`GameAudio`) and the music player.

* **Sounds:** the recording's id, the owner (null for music), the bus, loop, whether it streams,
  `pause_sound()`, volume and pan, the pause context it freezes with, the token waited on, and
  whether it has ended (stopped or played out, its waiters told at the next update). Its
  **position** is the time into the recording, in seconds, within the loop for a looping one:
  * an audible playback's is what has been heard (`AudioDevice::playbackPosition`, never the
    stream's read-ahead);
  * a simulated one (no device, or no free voice) runs on the game clock, so its position is the
    game time it has run (loops included).
* **Music:** the logical track, the pause, and both voices: their track, playback, gain, target
  and rate. A crossfade is restored with both tracks at their positions and gains.

Restoring starts every playback again at its position, with a fresh handle: heard when the device
has a free voice, simulated otherwise (music too: a restore never fails for want of a voice),
paused if it was paused; the game pause is not restored, so nothing is frozen. Speech lines find
their voices through the sound ids. The bus volumes are the player's preferences and stay as
they are (not part of a snapshot).

**Validation** reads each recording's duration once (decoding a WAV or reading an Ogg Vorbis header,
cached for the session). The duration is always the recording's own (its frames at its own sample
rate), never that of the copy converted for the audio device, which can be a frame longer: a
playback saved as it ends is at that duration, so its save loads with any device or none. It checks:
a known recording; a position inside it; a known bus; finite volume and pan; the pause context,
owner and token references (a token pending, waited on by one operation only). A music voice refers
to its own live playback: looping, streamed, on the music bus, with no owner or pause context, not
ended, of the voice's track, with gains in [0, 1] and a finite rate; an unused voice has no state;
the logical track is one of the voices'; two voices never play one track.

The voices' fades must fit their roles (see "Relationships" under "Operations"): the logical
track's voice fades to 1, every other voice to 0 (with no logical track, all of them), and a
voice fading out has a gain above 0 (it is released when it reaches 0). Each one arrives at its
target, so a crossfade always finishes.

## Playtime

`SessionSnapshot::playtimeNanoseconds` is the game time played: `AdventureRuntime::update` adds
each update's time while the game is not paused (the same rule as the scheduler's clocks), from
0 for a new or restarted game. A restore sets it to the snapshot's; validation rejects a negative
one. `GameSession::playtimeNanoseconds()` reports it (for a save slot in Part III).

## Diagnostics and limits

Every rejection is a `script::snapshot::Diagnostic` carried as an `Error`: its kind, the
subsystem, the record, the field and the reason, e.g. `snapshot invalid: audio: sound 0: handle:
a reference of domain actor where sound is expected`.

| Kind | Error code | Meaning |
|---|---|---|
| ineligible | `InvalidState` | the session is not at a stable boundary now |
| invalid | `InvalidData` | malformed or inconsistent snapshot data |
| incompatible | `Incompatible` | made for other content or another engine |
| resource failure | the resource's | a resource the snapshot needs could not be prepared |
| fatal | `InvalidState` | reconstruction failed after the old session was gone |

A snapshot is treated as untrusted input. Limits: at most 1,000,000 records per domain (and
values per array) and 512 MiB of image data in all; coroutines keep the VM's own limits (call
depth, registers, string length, from the scheduler's `CoroutineLimits`). Sizes are computed with
checked arithmetic before anything is allocated.

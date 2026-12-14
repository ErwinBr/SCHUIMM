# Rooms: room resources and room instances

A room is the place an adventure scene happens: scenery layers (the background and decoration), interactive objects,
walkable floor, named areas and, optionally, a compiled script that says what the objects do.
This document describes the room resource file format and how rooms are loaded, validated, shared
and instantiated (`Source/Room`, library `schuimm_room`). Actors and their placements in rooms are
described in [Actors.md](Actors.md).

Room resources are written by hand for now. A future Development Kit will author rooms visually
and generate these files. The format belongs to the runtime, not to the editor: the
Development Kit is one producer of it, and the engine does not depend on it.

Rooms are drawn (scenery layers, objects and actors in one depth order, see
[Actors.md](Actors.md#rendering)). Actors walk through the walkable areas
([Navigation.md](Navigation.md)) and are scaled by the scale map ([Actors.md](Actors.md#perspective)).

Room objects and game-session inventory items have separate identities and state.
[Inventory and item behaviours](Adventure.md#inventory-and-item-behaviours)

Room resources keep the authored data those systems will use.

## Three things, kept apart

| | What it is | Mutable | Shared |
|---|---|---|---|
| `RoomResource` (`Room/RoomResource.h`) | the authored room as read from `*.room.json`: plain data | no | by every instance of the room |
| `script::Program` | the game's compiled program (all its scripts, `*.schb`), loaded once by the game session | no | by every room and instance |
| `RoomInstance` (`Room/RoomInstance.h`) | a live room: runtime objects with their handles and state, and the execution owner of its coroutines | yes | no: each instance is independent |

A `RoomResource` never changes after loading. Gameplay changes the `RoomInstance`. The future
save system will store instance state separately. It never rewrites the resource or the JSON.

## The room resource format

A room resource is a UTF-8 JSON file, by convention named `<Room>.room.json`. A complete
example is [`Rooms/Examples/Kitchen.room.json`](../Rooms/Examples/Kitchen.room.json) with its
script [`Kitchen.sch`](../Rooms/Examples/Kitchen.sch). Both are loaded by the tests.

```json
{
    "version": 1,
    "id": "kitchen",
    "size": { "width": 2560, "height": 1440 },
    "script": "Rooms/Kitchen/Kitchen.sch",
    "layers": [
        { "id": "kitchen_background", "sprite": "Rooms/Kitchen/Assets/background.png", "position": [0, 0] },
        { "id": "table", "sprite": "Rooms/Kitchen/Assets/table.png", "position": [800, 500], "pivot": [0, 0],
          "blocks_picking": true }
    ],
    "objects": [
        { "id": "blender", "sprite": "Rooms/Kitchen/Assets/blender.png", "position": [420, 310], "pivot": [24, 60] },
        { "id": "cupboard", "sprite": "Rooms/Kitchen/Assets/cupboard.png", "position": [720, 280] },
        { "id": "window", "position": [1800, 200] }
    ],
    "scale_map": {
        "type": "linear",
        "points": [ { "y": 200, "scale": 0.55 }, { "y": 1100, "scale": 1.0 } ]
    },
    "navigation": {
        "walkable_areas": [
            { "id": "floor", "points": [[100, 800], [2400, 800], [2400, 1350], [100, 1350]] }
        ]
    },
    "regions": [
        { "id": "kitchen_exit", "type": "rectangle", "position": [2300, 700], "size": [200, 400] },
        { "id": "sink_area", "type": "polygon", "points": [[1200, 820], [1500, 820], [1450, 950], [1250, 950]] }
    ]
}
```

### Properties

Required properties are marked **required**. Every other property is optional, and an optional
property may be left out or set to `null` (the two mean the same).

| Property | Type | Rules |
|---|---|---|
| `version` | integer, **required** | must be `1`; checked before anything else |
| `id` | identifier, **required** | the room's name in the game |
| `size` | `{ "width", "height" }`, **required** | integers from 1 to 65536: the room's size in pixels |
| `camera` | `{ "position": [x, y], "zoom": z, "smoothing": s, "dead_zone": [w, h] }` | the camera when the room is entered: the view centre in room coordinates (default (0, 0)), the zoom (0.05 to 64, default 1), how quickly it follows its target (0 at once, up to 1000000, default 4) and the dead zone's half width and height in virtual-screen pixels (each 0 to 1000000, 0 turning that axis off; default [0, 0]). The camera is kept inside the room; scripts may change all of it, for this room instance only ([Adventure.md](Adventure.md#the-camera)) |
| `script` | asset path | the room's script source (`.sch`): its identity in the game program. The build compiles it; the runtime does not read it |
| `layers` | array of scenery layers | non-interactive artwork: the background, decoration, foreground (see below) |
| `objects` | array of objects | interactive objects (see below) |
| `scale_map` | scale map | perspective scale by ground position: linear in y, or a greyscale texture (see below and [Perspective](#perspective)) |
| `light_maps` | `{ name: asset path }` | named RGB light maps stretched over the room (see [Light maps](#light-maps)); at most 64 |
| `light_map` | name | the light map selected when the room starts; default none (neutral white) |
| `navigation` | `{ "walkable_areas": [...] }` | walkable polygons (see below) |
| `regions` | array of regions | named geometry (see below) |
| `actors` | array of actor placements | where and how actors appear ([Actors.md](Actors.md#placements)) |

**Scenery layers** (`layers[]`): non-interactive artwork that scripts can still name, move,
show, hide, pause and animate (see [Scenery layers](#scenery-layers)). A room has no separate
background: the background is a layer at the room origin, usually the first one.
- `id`: identifier, required. It is an [authored identifier](../Scripting/Language.md#38-authored-identifiers)
  of type `layer`, unique in the game like object ids.
- artwork, required: either a static `sprite` (asset path) with an optional `pivot` (point,
  default `[0, 0]`), or an animation configuration (`animation_resources`, `animations`,
  `default_animation`, as for objects; no `pivot`). A layer has no `text`.
- `position`: point, required.
- `visible`: boolean, default `true`.
- `pauseable`: boolean; when left out the layer follows its room (or interface).
- `blocks_picking`: boolean, default `false`. A blocking layer stops picking behind its
  non-transparent pixels; set it on foreground artwork that should hide what is behind it.
- `depth`, `depth_line`: where the layer stands in the room's depth order (see
  [Depth](#depth)). Rooms only: an interface scene rejects them.
- `parallax` (`[x, y]`, default `[1, 1]`), `zoom_factor` (default 1): how the entity follows the
  camera (see [Projection and appearance](#projection-and-appearance)). Rooms only.
- `opacity` (0 to 1, default 1) and `tint` (`"#RRGGBB"`, default `"#FFFFFF"`).
- `rotation` (degrees clockwise, default 0), `flip_x` and `flip_y` (default `false`).
- `light_map_enabled`: boolean, default `false`: whether the room's [light map](#light-maps)
  lights the layer. Rooms only.
- `perspective_scale`: boolean, default `false`: whether the room's scale map scales the layer
  (see [Perspective](#perspective)). Rooms only.

A layer has no `name`, `interactive`, `hit_area`, `interaction` or `speech`: those keys are
rejected.

**Objects** (`objects[]`): `{ "id", "position", ... }` can include a string `name` for the
initial display name, which defaults to the object ID. `set_name` changes the name for the
current instance. Each object can have one of three visuals:
- a **static sprite**: `sprite` (asset path) and `pivot`, as for layers;
- an **animation configuration**:
  - `animation_resources`: `{ name: .anim.json path }`;
  - `animations`: `{ name: { "resource", "clip", "on_finish"? } }`, with no directions;
    `on_finish` is `"hold"` (default) or `"release"`
    ([Animation.md](Animation.md#completion-hold-or-release));
  - `default_animation`, which plays on base;
  - optionally `channels`: the [playback channels](Animation.md#playback-channels) besides base
    (`["light", "smoke"]`); only an animated object or layer has channels.

  The first three are required together, and every frame carries its own pivot, so `pivot` is not
  allowed. Clips are resolved when the room is loaded (`LoadedRoom::objectAnimations`), through
  the same animation and image caches as actors;
- **text**, laid out in one of the game's fonts:

  ```json
  { "id": "item_description", "position": [320, 340],
    "text": { "value": "", "font": "interface", "color": "#FFFFFF", "outline_color": "#000000",
              "outline_width": 1, "horizontal_alignment": "center", "vertical_alignment": "top",
              "max_width": 600, "line_spacing": 4 } }
  ```

  `font` is required (an id of the game's `fonts`); everything else is optional. `value` defaults
  to empty text, `color` to `#FFFFFF`, `outline_color` to `#000000`, `outline_width` to 0 (no
  outline, at most 32), the alignments to `left` and `top`, `max_width` to 0 (no wrapping) and
  `line_spacing` to 0 extra pixels. Colours are `"#RRGGBB"` or `"#RRGGBBAA"`. The alignments say
  which edge of the text block is at `position` ([Text.md](Text.md#text-blocks-coretexttextblockh)).
  A text object has no `pivot`, `sprite` or animation configuration;
- **no artwork**: a movable interactive area such as a feature painted into the room background.

Rules:
- `id`: identifier, required. This is the name a room script declares as `object <id>:`.
- `position`: point, required.
- `interactive`: optional boolean, defaults to `true`.
- `speech`: optional `font`, `color`, `outline_color`, `outline_width` and `offset` for the object's speech ([Speech.md](Speech.md)). Interface objects and items take the same.
- `hit_area`: optional rectangle or polygon in object-local coordinates (see [Picking entities](#picking-entities)).
- `interaction`: optional local offset and final direction (see [Object interaction positions](#object-interaction-positions)).
- `depth`, `depth_line`: where the object stands in the room's depth order (see [Depth](#depth)).
  Rooms only: an interface scene rejects them.
- `parallax` (`[x, y]`, default `[1, 1]`), `zoom_factor` (default 1): how the entity follows the
  camera (see [Projection and appearance](#projection-and-appearance)). Rooms only.
- `opacity` (0 to 1, default 1) and `tint` (`"#RRGGBB"`, default `"#FFFFFF"`).
- `rotation` (degrees clockwise, default 0), `flip_x` and `flip_y` (default `false`); a text
  object can be rotated but not flipped.
- `light_map_enabled`: boolean, default `false`: whether the room's [light map](#light-maps)
  lights the object. Rooms only.
- `perspective_scale`: boolean, default `false`: whether the room's scale map scales the object
  (see [Perspective](#perspective)). Rooms only.
- `sprite`, an animation configuration and `text` exclude each other. This constrains the resource,
  not what the object may show during play: `set_image` shows a run-time image in place of any of
  them ([Dynamic images](Adventure.md#dynamic-images)).

At run time each animated object has its own `AnimationPlayer`, so objects sharing a resource
never share playback. It starts its default animation when the room instance is created. It is
advanced by `RoomInstance::update` together with the actors, visible or not, and drawn with its
current frame. While the game is paused, `update(deltaSeconds, gamePaused)` skips the pauseable
actors (movement and animation) and objects, which keep their state exactly, including the
fraction of the current timeline frame in each one's playback position ([Adventure.md](Adventure.md#game-pausing)). `RoomObject` offers validated `setPosition` and `setVisible`, and
`playAnimation`, `pause`, `resume`, `stop` and `restart`, with the player's same-clip rules. On a
static object or a hotspot the animation controls fail with `InvalidState`.
- An object declares **no** events, handler names or capabilities. Which events an object reacts to is decided by the room script alone (see [Script association](#script-association)).

### Object interaction positions

A room object can author the following fields in its `interaction` object:

```json
"interaction": { "offset": [-50, 20], "direction": "north_east" }
```

The optional `offset` is a point in local room pixels. Its room position is the object's
current origin plus this offset. The optional `direction` uses the eight actor facing names
and sets the approaching actor's final facing. A direction alone turns the actor without a
walk. An empty definition leaves both position and facing alone. The same fields apply to
static, animated and artwork-free objects.

`walk_to_entity(character, target)` uses this definition. [Approaching an entity](Adventure.md#approaching-an-entity)
describes how movement and nearest-reachable navigation apply.

### Picking entities

`get_entity_at(room_position)` returns the foremost visible, interactive actor or object at
that room position. Screen-space input and `get_entity_at_screen` search the visible interface
scenes before consulting the room. [Unified picking](Adventure.md#unified-picking)

Room hit tests follow drawing order: both use the one [depth](#depth) order the room composes
(`RoomInstance::sceneOrder()`), so what is drawn in front is also picked first. Picking never
returns a layer. If the query encounters the nonzero alpha of a visible
layer with `blocks_picking` before it finds an eligible entity, it returns a null entity.
Transparent layer pixels, hidden layers and layers without `blocks_picking` (the default, as
for a background) let picks pass through.

Sprites use the current frame and source rectangle, translated by the sprite pivot, scaled
as drawn and flipped when the frame is mirrored. A source pixel with any nonzero alpha is
hittable. The sprite's right and bottom edges are excluded. The room holds one CPU-side bit
per source pixel. Layers, objects and animation frames share the same mask when they use the
same image. Masks use decoded image alpha and need no graphics device.

A custom area replaces the sprite test. An object without artwork is selectable only if it
has a custom area. For example, add one of the following to an object or actor:

```json
"hit_area": { "type": "rectangle", "position": [-40, -60], "size": [80, 60] }
```

```json
"hit_area": { "type": "polygon", "points": [[-30, 0], [-30, -40], [0, -25], [30, -40], [30, 0]] }
```

Coordinates are finite and within the engine's resource coordinate limits. Rectangles require
positive dimensions. Polygons must be simple and may be concave. Rectangle edges and polygon
boundaries are included. Polygons use the engine's standard local geometry tolerance. The area
moves with the origin and scales with the actor's effective scale. Facing, sprite mirroring
and animation frames leave a custom area unchanged. Moving or hiding an object without artwork
affects its pickable area. Artwork painted into a background layer stays in place.

### Room geometry

**Scale map** (`scale_map`), one of two types ([Perspective](#perspective)):
- `{ "type": "linear", "points": [{ "y", "scale" }, ...] }`: at least two points; `y` is a number
  within the room (0 to `size.height`) and strictly increasing from point to point; `scale` is a
  number from 0.001 to 1000. The scale is interpolated linearly between the points at a ground
  y, with the first or last point's scale beyond them.
- `{ "type": "texture", "image": path, "min_scale": number, "max_scale": number }`: a greyscale
  image stretched over the room, black giving `min_scale` and white `max_scale`;
  `0.001 ≤ min_scale ≤ max_scale ≤ 1000` (equal values give a constant scale). Every pixel must be
  grey (R = G = B; alpha is ignored), or the room fails to load.
- Actors are scaled at their ground point ([Actors.md](Actors.md#perspective)); with
  `perspective_speed` it also scales their walking speed. Objects and layers are scaled only when
  they opt in.

**Walkable areas** (`navigation.walkable_areas[]`): `{ "id", "points" }`.
- `id`: identifier, required.
- `points`: a polygon, required, lying inside the room (`[0, width] × [0, height]`).
- They may overlap and touch; together they form the walkable domain ([Navigation.md](Navigation.md)).
- At most 32 walkable areas and 256 points in all, and they may not produce more than 512 navigation corners where they overlap.

**Regions** (`regions[]`): named areas whose behaviour scripts and future systems decide. The format declares none.
- `{ "id", "type": "rectangle", "position", "size" }`: `position` is the top-left corner, and `size` is `[width, height]` with both greater than 0.
- `{ "id", "type": "polygon", "points" }`.

**Polygons** must be simple ([Navigation.md](Navigation.md#polygon-validation-navigationpolygonh)):
- 3 to 128 points;
- no point repeated (within 1/64 px), and the last point not repeating the first: polygons close implicitly;
- a non-zero area;
- no edges that fold back over each other, and no edges that intersect, touch or overlap.

Either winding order is accepted, as are concave polygons and collinear points that do not fold back. The checks use the coordinates as stored.

**Value types**:
- **Identifier**: a string matching `[A-Za-z_][A-Za-z0-9_]*`, the script identifier rule, so an object id can be named in `object <id>:`.
- **Point**: `[x, y]`, two finite numbers, at most 1,048,576 (2²⁰) pixels from the origin. Coordinates are stored as `float`, which has no sub-pixel precision beyond that.
- **Asset path**: see [Asset paths](#asset-paths).

**Identifier uniqueness**:
- Layers and objects share one namespace, since scripts name both. So a layer and an object cannot both be called `table`.
- Walkable areas and regions have their own namespaces. Layer, object and actor placement ids are [authored identifiers](../Scripting/Language.md#38-authored-identifiers): the game build checks that they are unique in the whole game (another room's layers, objects and actors, interfaces, interface layers and objects, and items included), except for a recurring actor. A single room file cannot check that.
- Room ids should be unique within a game. A single file cannot check that, so it is the job of the game's room list (and later the Development Kit).

**Unknown properties are errors**, at every level. An unknown property is almost always a typo (`"sprtie"`), and silently ignoring it would hide the mistake. Duplicate keys in a JSON object are errors too.

### Coordinates and pivots

Room space follows the engine's convention ([Graphics.md](Graphics.md)):
- units are pixels, with 1 room pixel being 1 world unit;
- the origin is at the top-left corner of the room;
- x points right and y points down.

The room covers `[0, width] × [0, height]`.

A **pivot** is an offset in sprite pixels from the sprite's top-left corner. `position` is where the pivot lands in the room. With the default pivot `[0, 0]`, `position` is the sprite's top-left corner.

For an object that stands on the floor, put the pivot at its base, for example `[24, 60]` for a 48 × 60 sprite. Its position is then its ground point, which is also what the scale map and walkable areas use.

### Asset paths

Every file reference (`script`, `background.image`, every `sprite`) is an asset path relative to the **asset root**, never to the JSON file. It follows the rules of [`AssetPath`](Resources.md#asset-paths-assetpath):
- `/` is the separator; `\`, drive letters and URLs are rejected;
- a leading `/` and `..` that leaves the root are rejected;
- paths are normalised (`Rooms/./Kitchen//a.png` becomes `Rooms/Kitchen/a.png`);
- paths are case-sensitive on every platform.

Paths are validated while parsing. Whether the files exist is checked in a separate step (see below).

### Versioning

`version` is the format version, and this engine reads version 1, the only one. A file with any other version is rejected with a message naming the version.

Before release, formats are provisional: schema changes change version 1 in place, and every file in the repository is updated with them. There are no compatibility branches. See [ResourceFormats.md](ResourceFormats.md).

Planned additions include:
- foreground layers;
- object interaction areas (polygons);
- walk-to points and facing directions;
- exits linking rooms;
- layer and draw-order information.

### Errors

Loading stops at the first error. The message names the file and the property path, in the engine's usual `Error` form:

```text
InvalidData: Rooms/Kitchen/Kitchen.room.json: objects[1].id: duplicate identifier 'blender' (first used by objects[0])
InvalidData: Rooms/Kitchen/Kitchen.room.json: version: unsupported room resource version 2 (this engine reads version 1)
InvalidData: Rooms/Kitchen/Kitchen.room.json: navigation.walkable_areas[0].points[3]: repeats the first point (...)
InvalidData: Rooms/Kitchen/Kitchen.room.json: invalid JSON at line 3, column 11: syntax error while parsing value - ...
NotFound: Rooms/Kitchen/Kitchen.room.json: objects[0].sprite: asset 'Rooms/Kitchen/Assets/blender.png' not found (...)
InvalidData: Rooms/Kitchen/Kitchen.room.json: script 'Rooms/Kitchen/Kitchen.sch' declares object 'blendr', which room 'kitchen' does not define
NotFound: Rooms/Kitchen/Kitchen.room.json: script 'Rooms/Kitchen/Kitchen.sch' is not part of the program 'Scripts/Game.schb'; recompile the game
```

Nothing is substituted and nothing is ignored: a missing asset or malformed data fails the load.

## Loading

The steps are separate functions, so each can be used and tested on its own:

1. **`decodeRoomResource(bytes, sourceName)`** (`Room/RoomResourceLoader.h`) parses and validates the JSON into a `RoomResource`. It does not access the disk.
2. **`verifyRoomAssets(room, locator, sourceName)`** checks that the background, every sprite and every actor resource exist as files below the asset root (`AssetLocator::info`). The script is a source path: the game ships its compiled program instead.
   - Images are not decoded and nothing is uploaded to the GPU.
   - Textures are loaded later by the renderer through the existing `TextureCache`, from the same asset paths.
3. **`loadRoomResource(locator, path)`** does steps 1 and 2 after reading the file through the `AssetLocator` (at most 16 MiB). It is the loader of `ResourceCache<RoomResource>`.
4. **`validateRoomScript(room, program)`** and **`validateActorScript(actor, program)`** (`Room/RoomScript.h`) check that the room's script and each actor resource's script are sources of the game program in the right role, and that the room script's object declarations name objects of the room.
   - A game's scripts are compiled at build time into one program (`schuimmc --game`, [Compiler.md](../Scripting/Compiler.md#project-compilation)); the game session loads it (`AdventureRuntime`). The runtime never compiles source and never links the compiler.
   - The room JSON references the script's source path and never contains script source or bytecode.
5. **`RoomLibrary::load(path)`** (`Room/RoomLibrary.h`, constructed with the asset locator and the game program) runs all of the above and caches the results:
   - the resource in a `ResourceCache<RoomResource>`;

   - the actor resources of the placements in its `ActorLibrary`, together with their animation resources and image headers (`RoomLibrary::actors()`).

   It also prepares alpha masks for sprite-based picking and releases decoded pixels after
   packing the masks. Concurrently loaded rooms share masks by image path. A room retains its
   masks even if the library clears its cache.

   It returns a `LoadedRoom`, which is validated and cheap to copy (`script` is the game program when the room or one of its actors has a script).
6. **`RoomInstance::create(loadedRoom, host, globals)`** creates a live instance that uses the session's global variables.

A game does all of this through its game session ([Adventure.md](Adventure.md#game-sessions-adventureruntime)):

```cpp
auto game = adventure::AdventureRuntime::create(scripts, natives, assets, AssetPath::parse("Kitchen.game.json").value());
(*game)->enterRoom(AssetPath::parse("Rooms/Kitchen/Kitchen.room.json").value());
(*game)->dispatchObject("blender", "look_at"); // the interaction system will call this
```

A library without a program (`RoomLibrary(assets)`) loads rooms and actors without scripts only;
one with a script fails with `InvalidState`.

## Script association

A room has at most one script, named by `script`: a room script of the game program. Its `room:`
declaration is the room's behaviour (`dispatchRoom`), and its `object` declarations are matched
against the room's objects by identifier:

| Case | Result |
|---|---|
| room object `blender` and `object blender:` in the script | matched: the handlers run with that object's handle as `self` |
| room object without a declaration (`window` in the example) | valid: the object has no script handlers, and its events do nothing |
| `object blendr:` without a room object of that id | **error** when loading: almost always a typo |
| duplicate object ids in the resource | error (resource validation) |
| duplicate `object` declarations in the script | rejected by the compiler and the bytecode validator |

The check (`validateRoomScript`, built on `undefinedScriptObjects`) belongs to the room layer:
the compiler knows nothing about room resources. The game build runs the same check for every
room, at build time, and reports each mismatch at its declaration
([Adventure.md](Adventure.md#the-game-build)). `RoomLibrary::load` and `RoomInstance::create`
repeat it, so a mismatched resource and program cannot be combined by hand.

## Room instances and object identity

`RoomInstance::create` creates one `RoomObject` per object definition, in resource order. Each
`RoomObject` has:
- an identity that is fixed at creation and read-only:
  - `definition()`, its definition in the shared resource;
  - `handle()`, its `script::ObjectRef`;
  - `id()`;
- mutable state:
  - `position`, initialised from the definition;
  - `visible`;
  - `flags`, a name → bool map.

`RoomObject` cannot be assigned, so its identity cannot be overwritten, not even through
`objects()`. Copying one out, or "moving" one out (there is no move constructor, so that copies too), gives a snapshot that does not affect the room.

The state is the instance's own: changing it never changes the resource or any other instance. The live state is deliberately small, since later milestones add what their systems need. Scripts cannot reach it yet; natives over room state come with the interaction milestone. Look objects up with `object(id)` or `object(handle)`.

**Handles.** Every runtime object gets an `ObjectRef` from a process-wide 64-bit counter. Handles are therefore:
- never null;
- unique across all instances and rooms;
- never reused during the process.

This is exactly the contract of `ObjectRef` (`Script/Runtime/Value.h`, [Runtime.md](../Scripting/Runtime.md#behaviour-handlers-and-dispatch)), and it is why no generation-checked handles are needed. A handle outlives its object only as a stale value that refers to nothing:
- `object(staleHandle)` returns `nullptr` on every instance;
- future natives will report an error for it, so a suspended script can never reach a different object through an old handle.

Two instances of the same room have different handles for "the same" object, and the handles belong to the instance that created them.

**Script state.** `RoomInstance::create(room, host, globals)` takes the `GlobalState` whose
global variables the room's script uses (a game session's); without one the instance creates its
own, which then lives as long as the instance. Every object with a declaration in the script gets
its own `BehaviourInstance` (`objectScript(id)`), created with the instance, so its instance
variables start afresh in every instance of the room and are expired when the instance is
destroyed ([Runtime.md](../Scripting/Runtime.md#script-state-global-and-instance-variables)).

**Dispatch.** C++ and [scripted dynamic events](Adventure.md#dynamic-entity-events) use
`dispatch(objectId, event, arguments)`:
- it looks up the object, then calls `ScriptHost::dispatch` with the object's behaviour instance (its `self` is the object's handle) and the event name;
- an unknown object id returns `NotFound`;
- a room without a script, or a script without that handler, returns `{handled = false}`, which is not an error.

`dispatchRoom(event, arguments)` invokes a handler of the script's `room:` declaration, running for the room's own behaviour instance (`roomScript()`; its room variables start afresh with every instance). Nothing dispatches it automatically: when `init`, `ready` or `exit` run is up to the game (later, the room-transition code).

`start(function, arguments)` runs a global function with the room's global state, owned by the room. Nothing is started or dispatched automatically: when `init` or `ready` run is up to the game (later, the room-transition code). Event names are never fixed anywhere.

`dispatchActor(actorId, event, arguments)` runs a handler of an actor's `actor:` declaration (its actor resource's script) for that actor, owned by the actor ([Actors.md](Actors.md#scripts)). Destroying the room cancels the coroutines of the room and of every one of its actors.

## Scenery layers

A scenery layer (`room::SceneryLayer`, `Room/SceneryLayer.h`) is the live instance of a
`layers[]` entry, in a room or an [interface scene](Adventure.md#interface-scenes). It is the one
kind of artwork that is not interactive: a background, a column, a sky, fog, a foreground post.
It replaces the earlier `background` and `props`, which had no run-time instance.

- **Identity.** A layer has a handle from the same process-wide counter as objects and actors,
  never reused. Its script type is `layer`, a subtype of `entity`
  ([Language.md](../Scripting/Language.md#33-entity-types)). Its id is an authored identifier;
  `get_layer(id)` finds a layer in the active room and `get_interface_layer(scene, id)` one in an
  interface scene. A handle becomes stale with its room or interface instance and never names a
  later instance's layer: entering the room again creates new layers with authored defaults.
- **State.** Position, visibility, pauseability (`null` follows the owner), `blocks_picking`, and
  for an animated layer its playback channels. Changing state never changes the resource.
- **What scripts can do.** `get_position`/`set_position`, `is_visible`/`set_visible`,
  `is_pauseable`/`set_pauseable`, `get_width`/`get_height`/`get_size`/`get_hotspot` (the
  unscaled artwork of the sprite shown), the animation natives (`play_animation`, `get_animation`,
  `stop_animation`, `pause_animation`, `resume_animation`, `get_animation_speed`,
  `set_animation_speed`, with or without a channel; a static layer has no animations),
  `blocks_picking`/`set_blocks_picking`, `is_valid` and `as_layer`.
- **What they cannot.** Everything interactive: names, `set_interactive`, speech, interaction
  positions, approach (`walk_to_entity`), handlers and events. Those natives take an `entity`
  and stop the script with "scenery layers do not support this operation: they are not
  interactive (use an object)". Picking never returns a layer.
- **Order.** Layers take part in the room's one [depth](#depth) order with objects and actors.
  A background at the origin is at depth 0, behind everything standing in the room; give it a
  negative `depth` to keep it behind anything placed above the room's top edge.
- **Pause.** A layer freezes its animation while the game is paused if its own `pauseable`, or
  when that is unset its room's or interface's, says so.
- **Snapshots.** Room and interface records carry each layer's state by id
  ([Snapshots.md](Snapshots.md)); references to layers in script values keep their identity
  across a save and load.

## Depth

Actors, objects and layers of a room are drawn and picked in one order, back to front. Each
has a **depth**; greater depth is in front.

- **Automatic depth.** Without an authored or scripted depth an entity's depth is its ground y
  (`position.y`): lower on the screen is in front, and the depth follows the entity as it moves.
- **Scalar depth.** `"depth": d` on an object or layer, a placement's `"depth"` on an actor, or
  `set_depth(entity, d)` fixes the depth at `d`. It no longer follows movement. `d` is finite and lies
  within ±1,048,576 (the coordinate limit).
- **Ties.** At equal depth layers come first, then objects, then actors, each in file order,
  so the order is deterministic.

### Depth lines

A single depth cannot express artwork that is in front of something on one side and behind it
on the other: a diagonal railing, a counter seen at an angle, a wall corner. An object or layer
in a room can have a **depth line** instead, a polyline of 2 to 256 points with strictly
increasing x:

```json
{ "id": "railing", "sprite": "Rooms/Deck/railing.png", "position": [400, 300], "pivot": [200, 80],
  "depth_line": [[-200, -60], [200, 60]] }
```

- **Points** are local: x relative to the entity's `position.x`, y relative to its **reference
  depth**, which is its `depth` if given and its ground y otherwise. The line in the example runs
  from depth 240 at x 200 to depth 360 at x 600.
- **Between points** the boundary is interpolated linearly; beyond the first and last point it
  keeps their y (clamped).
- **Moving** the entity moves the line with it. `set_depth` moves the reference depth (the line
  keeps its shape); `get_depth` returns the reference depth. A depth passed to `set_depth` is
  within ±1,048,576, but the reference then moves with the entity: after `set_depth(fence,
  1048576)` at y −1,048,576 and a move to y 1,048,576 it is 3,145,728. Such a state is saved and
  restored like any other (the stored offset from y stays within ±2,097,152); `get_depth` can
  return it, but `set_depth` with it is refused.
- **Comparing.** An entity whose artwork (or hit area) overlaps a line's artwork on the screen
  is compared at its own x (the screen x of its anchor, taken back to the line's room x through
  the line's projection, so entities with another parallax are compared where they are seen): it is in front of the line where its depth is greater than the boundary there, and
  behind it where it is smaller. Two lines whose artwork overlaps are compared at the middle of
  their shared x range. Two entities without lines whose artwork overlaps keep their depth
  order (deeper in front), so a line next to one of them cannot reorder them. Equal values are
  ties: they keep the tie order above, unless the other constraints already put the two the
  other way round (two actors at one y on either side of a railing). Entities whose artwork does
  not overlap are not constrained by each other, and a fully transparent entity (opacity 0)
  constrains nothing; an object without artwork (a hit-area region) keeps its place, because it
  is still picked.
- **Ordering.** Without depth lines the order is a sort by depth (the fast path). With them,
  `composeScene` (`Room/SceneComposition.h`, no graphics) turns the comparisons into
  constraints and orders the room by a topological sort that otherwise follows the sorted
  order, so the result is deterministic and independent of evaluation order.
- **Contradictions.** Constraints can contradict each other: two lines that each claim to be in
  front of the other at different x, or a cycle through an actor. The room then breaks every
  cycle at its member earliest in the sorted order (that member is drawn first) and logs one
  warning per distinct set, naming the entities:
  "room 'deck': the depth lines of actor 'hero', layer 'flat', layer 'slope' contradict each
  other; they are drawn in a fallback order (split the artwork into more layers to avoid it)".
  Split such artwork into pieces whose lines do not cross.
- **Cost.** Composition is computed from current state for every frame and every pick, so it is
  never stale after movement, animation, `set_depth` or a restore. While a line is visible it
  costs O(L·N) comparisons for L lines among N entities, a sweep over the other entities' bounds
  (O(N log N + K) for K overlapping pairs), a reachability search per tie and a topological sort,
  which is negligible for adventure rooms. Without a visible line it is the plain sort.
- **Interfaces** have no depth: their layers, objects and items keep y order, and `depth`,
  `depth_line` and `set_depth` are rejected there. Items have no depth either.

## Projection and appearance

Every room actor, object and layer is drawn and picked through one transformation
(`Room/EntityProjection.h`, `Room/EntityAppearance.h`), shared by drawing, picking, depth
composition and speech. Changing any of it never changes the entity's logical position, its
interaction position, its depth or depth line, navigation or the camera.

**Projection.** With the camera centred on `c` at zoom `z` on a viewport `v`, an entity with
parallax `p` (per axis) and zoom factor `f` is shown at

```text
effective zoom    ez = z^f                     (kept within 0.0001 to 10000)
effective centre  ce = p·c + (1 − p)·v/2
screen            = (room − ce)·ez + v/2       (the translation rounded with pixel snapping)
```

- `p = 1, f = 1` (the default) is exactly the camera: `room_to_screen` and `screen_to_room`
  keep describing this normal projection.
- `p = 0` does not move with the camera along that axis, `0.5` moves half as far, `1.5` further
  (foreground). The room origin is the reference: with the camera showing the room origin at
  the top-left at zoom 1, every parallax agrees. Parallax is from −4 to 4 per axis.
- The zoom factor sets how strongly the entity follows the camera zoom, exponentially: at camera
  zoom 2, factor 0.5 shows it at 1.41, factor 2 at 4; factor 0 ignores the zoom. It scales the
  artwork and its distance from the screen centre alike. From 0 to 4.
- `"parallax": [0, 0], "zoom_factor": 0` is fixed on the screen (a frame or vignette) while it
  still takes part in the room's depth order.
- Gameplay-critical entities normally keep the defaults: an actor or object with another
  parallax is drawn away from where it walks and is approached, which is the designer's choice.
  The camera follows an actor's logical position.

**Artwork transform.** Objects and layers can be turned and mirrored. Actors can be turned as a
whole (sprite or rig) but not mirrored by hand: they mirror by their directional animation.
Items are neither turned nor mirrored (the compiler rejects `set_rotation(key, 45.0)` for an
`item` and `set_flip_x(hero, True)` for an `actor`):

- `flip_x`/`flip_y` mirror the artwork around its anchor (the position: the sprite pivot or
  frame pivot), so it does not jump; an animation frame's own mirroring is combined with it
  (either one mirrors, both cancel out). Text objects are never flipped.
- `rotation` turns it clockwise around the same anchor, in degrees; it is stored, and returned by
  `get_rotation`, normalized to 0 up to 360.
- `scale` is the manual scale of every entity (actors, objects, layers, interface objects and
  layers, items): a number for both axes or `[x, y]`, each axis from 0.001 to 1000 (default 1;
  mirror with `flip_x`/`flip_y`, never with a negative scale). It scales the artwork about the
  same anchor, each axis on its own. A room entity's **effective scale** is the manual scale times
  its perspective scale (below), per axis; an interface entity's or item's is its manual scale.
  The camera zoom and zoom factor are not part of it.
- Order: mirror, then the (effective) scale, then rotation, then the projection. Drawing and
  picking use the same order.
- What the scale leaves alone: the position, interaction positions, depths and depth lines,
  navigation, walking speed, and `get_size`, `get_width`, `get_height` and `get_hotspot` (the
  unscaled artwork). A text object keeps its font size and wrap width: its laid-out text is
  scaled as it is drawn.

**Colour.** `opacity` (0 to 1) and `tint` (an opaque `"#RRGGBB"`, multiplied with the artwork)
apply to every entity, also interface objects, interface layers and items. Opacity does not
change visibility, animation or scripts. A premultiplied texel becomes `rgb·tint·opacity`,
`alpha·opacity` (the tint and opacity are the sprite's vertex colour; the batch premultiplies it
once). A text object's fill and outline colours are multiplied by the tint, their alpha by the
opacity. Interface group opacity (fades) applies on top, to the composed scene.

**Picking.** A pick inverts the entity's whole transformation and tests the alpha mask (or the
run-time image) in artwork pixels, so turned, mirrored, parallax and zoom-factored artwork is
picked where it is drawn, animation frames included.
- **Custom hit areas** of objects are local to the position and scale (per axis), turn and
  mirror with the artwork; they never change with animation frames. Actors' hit areas are scaled
  (per axis) with the actor and never mirrored, as before; both are projected.
- **Fully transparent** entities (opacity 0) are not picked and a transparent blocking layer
  blocks nothing. An object without any artwork (a hit-area region) stays pickable at any
  opacity: there is nothing to make transparent.
- `get_entity_at(room_position)` picks at the point the normal projection shows there;
  `get_entity_at_screen` and the mouse pick on the screen.

**Speech** stands above the speaker as it is drawn: an offset is projected through the
speaker's own projection (scaled per axis with the speaker's effective scale, never turned or
mirrored), the automatic position is the top centre of its projected artwork. The text itself is
not scaled. Turned artwork is boxed after turning: a rig every part's turned corners, a hit
area its turned corners or points; the composition of depth lines uses the same bounds.

**Interface scenes** have no camera: their layers and objects can be scaled, turned, mirrored
and coloured, their items scaled and coloured (about the hotspot, also as the cursor item);
`parallax` and `zoom_factor` are rejected there.

**A worked example.** ActorDemo's street (`Applications/ActorDemo/Assets/Rooms/Street.room.json`
and `Street/Street.sch`) is a 1280 x 440 room built from layers, in this spirit:

```json
"layers": [
  { "id": "street_sky", "sprite": "Rooms/Street/sky.png", "position": [-130, -70], "depth": -3000,
    "parallax": [0.1, 0.1], "zoom_factor": 0.2 },
  { "id": "street_houses", "sprite": "Rooms/Street/street.png", "position": [0, 0], "depth": -1000 },
  { "id": "market_stall", "sprite": "Rooms/Street/stall.png", "position": [380, 330], "pivot": [90, 139],
    "depth_line": [[-75, 0], [70, 0], [130, -60]] },
  { "id": "street_fog", "sprite": "Rooms/Street/fog.png", "position": [0, 320], "depth": 3000,
    "opacity": 0.45, "tint": "#C8D8FF" },
  { "id": "lamp_post", "sprite": "Rooms/Street/post.png", "position": [880, 600], "pivot": [24, 560],
    "depth": 5000, "parallax": [1.3, 1], "zoom_factor": 1.4, "blocks_picking": true },
  { "id": "street_frame", "sprite": "Rooms/Street/frame.png", "position": [0, 0], "depth": 100000,
    "parallax": [0, 0], "zoom_factor": 0 }
]
```

- Distant artwork gets a small parallax and zoom factor, and is made larger than the screen by
  how far it moves: at parallax `p` it shifts by `p` times the camera's travel.
- Fixed depths put the sky, the houses and the fog behind or in front of everything; the stall
  sorts against walkers by its depth line, so they pass behind its counter and its side.
- The lamp post blocks clicks where it is drawn, which is not where its position is: the coins
  behind it are covered only while the camera is near the middle of the street.
- A script changes the same properties at run time, and a save keeps them:

```text
set_parallax(street_mountains, vec2(1, 1))
set_zoom_factor(street_mountains, 1)
set_tint(street_fog, "#FFFFFF")
set_opacity(street_fog, 0.8)
set_rotation(inn_sign, get_rotation(inn_sign) + 15)
set_flip_x(street_banner, True)
set_depth(street_tree, 2000)
```

Opacity, tint, rotation and manual scale can also change over time (`fade_to`, `tint_to`,
`rotate`, `scale_to`, [Adventure.md](Adventure.md#animated-properties)); parallax, zoom factor,
depth and flips change only at once.

## Light maps

A light map is an RGB image that says how a room is lit at each place: warm light near a
fireplace, blue moonlight by a window, dark corners. An entity that takes part is coloured by the
light at its logical position, so it changes as it moves and not as the camera does. It is an
environmental colour, not a lighting engine: no light sources, shadows or per-pixel lighting.

```json
{
	"id": "study",
	"size": { "width": 1920, "height": 1080 },
	"light_maps": {
		"day": "Rooms/Study/light_day.png",
		"night": "Rooms/Study/light_night.png",
		"emergency": "Rooms/Study/light_emergency.png"
	},
	"light_map": "day",
	"objects": [
		{ "id": "lamp", "sprite": "Rooms/Study/lamp.png", "position": [700, 500], "light_map_enabled": true }
	]
}
```

- **Names** are identifiers; `light_map` must name one of `light_maps`. Without `light_map` no
  map is selected and the light is neutral white. Every map, selected or not, is decoded when the
  room is loaded and is part of the game's media fingerprint ([Snapshots.md](Snapshots.md#compatibility)).
- **Any resolution.** A map is stretched over the whole room whatever its size or aspect ratio:
  a 1920 x 1080 room may use 1920 x 1080, 480 x 270, 128 x 128, 1 x 256 (light by height only) or
  1 x 1 (one colour). Smaller maps cost proportionally less memory: a map keeps three bytes per
  texel at its own size, on the CPU (`Room/EnvironmentMap.h`); it is never scaled up or uploaded
  to the GPU. Alpha is ignored.
- **Sampling.** A room position `p` in a room of size `R` falls on the texel coordinate
  `t = p / R · N − 0.5` of a map axis with `N` texels: texel `i` covers `[i, i + 1) / N` of the
  room, and its centre gives exactly its colour. `t` is clamped to `[0, N − 1]` (positions
  outside the room take the nearest edge), then the four nearest texels are blended
  bilinearly. An axis of one texel is constant.
- **Where an entity is sampled:** an actor at its ground point, an object or layer at its
  position (its anchor). Camera position and zoom, parallax, zoom factor, rotation, flipping,
  opacity and scale change nothing. The colour applies to the whole entity (not per pixel).
- **Who takes part.** Actors by default (`"light_map_enabled": false` in the actor resource, or a
  placement's own value, opts out); room objects and layers only when they opt in. A background
  with lighting painted in normally stays unlit, while the actors walking over it are lit.
  Interface objects and layers, items, speech and the cursor are never lit.
- **Colour.** The light multiplies the manual tint: `effective RGB = tint × light`, as numbers (no
  colour management). The tint itself is unchanged (`get_tint` returns it), and so is the
  opacity: a premultiplied texel becomes `rgb·tint·light·opacity`, `alpha·opacity`. A white map
  gives exactly the colour of no map. Text objects' fill and outline are multiplied the same way.
- **At run time** `set_light_map("night")` selects another of the room's maps, `set_light_map("")`
  none; an unknown name is an error and changes nothing. `set_light_map_enabled(entity, flag)`
  turns participation on or off for a room actor, object or layer ([Adventure.md](Adventure.md#functions)).
  Entering a room starts from its authored selection and flags; a restored save restores the
  selection by name and the flags ([Snapshots.md](Snapshots.md)). There are no transitions
  between maps and no maps made at run time.

```text
func switch_lights_off():
	set_light_map("night")
	set_light_map_enabled(hero, True)
	set_light_map_enabled(lamp, False)
```

## Perspective

The room's scale map gives a scale for each ground position: smaller far away, larger close by.
Actors use it by default ([Actors.md](Actors.md#perspective)); objects and layers that set
`"perspective_scale": true` use it too, so a barrel or a lamp post shrinks as it is moved into the
distance.

ActorDemo's street uses both: three light maps (day, dusk, night; the actors, the inn sign, the
stall and the plank are lit, the painted scenery is not) and a texture scale map for its sloping
street, with the plank scaled by it ([ManualTesting.md](ManualTesting.md#the-street-light-perspective-and-walking-milestone-49-part-ii)).

```json
{
	"id": "street",
	"size": { "width": 1920, "height": 1080 },
	"scale_map": { "type": "texture", "image": "Rooms/Street/depth.png", "min_scale": 0.35, "max_scale": 1.2 },
	"objects": [
		{ "id": "barrel", "sprite": "Rooms/Street/barrel.png", "position": [900, 700], "pivot": [30, 80],
		  "perspective_scale": true }
	]
}
```

- **Linear maps** depend on y only: right for a floor that recedes straight away from the viewer.
- **Texture maps** depend on x and y: a sloping street, a hill, a room seen at an angle. The image
  is sampled like a [light map](#light-maps) (any resolution and aspect ratio, `t = p / R · N −
  0.5`, clamped, bilinear) with one grey byte per texel kept on the CPU; the image is part of the
  game's media fingerprint. A 64 x 64 map is usually plenty: the bilinear blend is smooth.
- **Where it is sampled:** an actor at its ground point, an object or layer at its position.
  Camera, parallax, zoom factor, rotation and flipping change nothing.
- **What scales.** An object's or layer's artwork (static sprite, animation frame or `set_image`
  image), its custom hit area and a text object's laid-out text scale about its position by the
  effective scale (manual × perspective, per axis), before its flips and rotation; drawing, picking, blocking layers, composition bounds and speech
  placement all use the scaled artwork. An object's speech offset is scaled like an actor's.
  Authored interaction positions, depths and depth lines are not scaled.
- **At run time** `set_perspective_scaling(entity, flag)` turns it on or off for a room actor,
  object or layer, and `get_effective_scale(entity) -> vec2` gives the factor in use: the manual
  scale times the perspective scale, which is 1 for an entity that does not take part
  ([Adventure.md](Adventure.md#functions)).
  The flags are part of saves ([Snapshots.md](Snapshots.md)). Interface objects and layers have no
  perspective.
- **Walking** over a texture map follows the scale at every point of the path: each segment is
  cut where it crosses a texel line, and within a piece the scale is exactly quadratic, so the
  time across it has a closed form and the distance reached is solved on it. A walk takes the
  same course at any frame rate and over the whole scale range (0.001 to 1000), up to rounding
  ([Actors.md](Actors.md#perspective)). Only the pieces walked in an update are visited.

## Operation events

A room reports the end of each operation to one optional listener
(`RoomInstance::setEventListener`, `Room/RoomEvents.h`). The adventure layer uses it to record
outcomes on completion tokens ([Adventure.md](Adventure.md#record-deliver-execute)). Events are
emitted at the moment the state changes, so every walk request and playback is reported, also
when another one starts right after.

| Event | Emitted by |
|---|---|
| `movementEnded(actor, request, Completed)` | arrival in `update`; a request that needs no walking |
| `movementEnded(..., Stopped)` | `stopWalking`, `setPosition`, a successful `setAnimation` / `setFacing` / `playAnimation` during a walk |
| `movementEnded(..., Replaced)` | a new `walkTo` or `forceWalk` while walking, for the old request |
| `playbackEnded(entity, isActor, generation, Finished)` | `update`, when a non-looping clip reaches its end |
| `playbackEnded(..., Replaced)` | a playback ending unfinished: another clip, `restart`, `stop`, a walk's automatic clip change |
| `roomDestroyed()` | the room's destructor, first, while everything still exists |

- **Never reported:** pausing and resuming, and failed requests (they change nothing).
- **Exactly once:** each request and playback ends exactly once.
- **Snapshots:** copies of a `RoomObject` never report.
- **Listener rules:** a listener records and returns; it must not change the room from inside a
  notification.

## Ownership and lifetime

- **`RoomLibrary`**
  - Owns its caches.
  - `unloadAll()` drops the library's references, but instances keep the resource and program they use through `shared_ptr`.
  - The `AssetLocator` and `ScriptHost` must outlive it.
- **`RoomInstance`**
  - Holds `shared_ptr`s to its resource and program, so neither disappears while it exists. Running coroutines also keep their program alive.
  - Its objects point into its resource, which it keeps alive.
  - The `ScriptHost` must outlive every instance.
- **Coroutines on destruction**
  - Each instance has its own execution owner (`ScriptHost::createOwner`). The coroutines it starts through `dispatch` and `start` belong to it, and so do the coroutines those spawn.
  - Its destructor cancels them all (`cancelOwner`), so no coroutine of a destroyed room resumes later. Other instances' coroutines are unaffected.
- **Destroy rooms between frames**
  - A running coroutine is only stopped when its current native call returns, and that native may still use the room. So an instance must not be destroyed while the `ScriptHost` updates (from inside a native or a script event callback).
  - This is checked in every build (`SCHUIMM_VERIFY`, not only in debug builds): violating it stops the program. The future room-transition code will request an unload and perform it after the update.
- **Not covered yet**
  - Coroutines started by other code that hold one of the room's handles are not cancelled; their handles are simply stale.
  - Cross-room handle lookup (mapping any `ObjectRef` to its live instance, which natives over object state will need) comes with those natives.
- **Large data** (polygons, object lists) lives once in the shared resource, and instances copy only their small mutable state.

## Tests

`Tests/Room/RoomTests.cpp` (`RoomTests`, label `unit`) covers:
- **Parsing:** a minimal room, a full room and `null` optional properties.
- **Rejection, each with its property path:**
  - every required property; unsupported versions; invalid dimensions;
  - invalid and duplicate identifiers, including the shared layer/object namespace;
  - layer artwork rules, and the removed `background` and `props` keys;
  - every scale-map and polygon rule; region shapes;
  - invalid asset paths; malformed JSON with line and column; duplicate keys; unknown properties.
- **Assets:** missing-asset checks without image decoding.
- **Scripts:**
  - rooms with and without a script;
  - matched and unmatched object declarations; a script object without a room object;
  - missing, invalid, corrupt and unlinkable bytecode;
  - sharing of resources and programs.
- **Instances:**
  - independent handles and state;
  - `self` in dispatched handlers;
  - cancellation of a destroyed instance's coroutines, including those its handlers spawned.
- **Examples:** the example files in `Documentation/Rooms/Examples`.

The test scripts are compiled in-process into a scratch asset root, the only place the compiler is involved.

# Resource formats and compatibility

SCHUIMM's authored resource formats are JSON:
- games ([below](#the-game-resource));
- rooms ([Rooms.md](Rooms.md));
- actors ([Actors.md](Actors.md));
- spritesheets ([Sprites.md](Sprites.md));
- animations ([Animation.md](Animation.md));
- rigs and keyframe clips ([Rigs.md](Rigs.md)).

All of them are read with the shared decoder in `Resource/Json` ([Resources.md](Resources.md#json-resource-formats-resourcejson)).
Script sources (`.sch`) are text; the compiled game program is a generated binary format
([Bytecode.md](../Scripting/Bytecode.md)).

## Authored filenames

Each JSON resource needs a nonempty filename stem and the exact lowercase suffix for its family.
These names apply to game declarations, references, runtime loading, compilation and the DevKit.

| Family | Required suffix |
| --- | --- |
| Game | `.game.json` |
| Room | `.room.json` |
| Actor | `.actor.json` |
| Inventory item | `.item.json` |
| Interface | `.interface.json` |
| Spritesheet | `.sprites.json` |
| Sprite animation | `.anim.json` |
| Rig | `.rig.json` |
| Keyframe clip | `.clip.json` |

## The game resource

`*.game.json` (`Adventure/GameResource.h`) declares a game's scripts, rooms, inventory item resources, interface scenes and optional software cursors.

```json
{
  "version": 1,
  "id": "kitchen_demo",
  "pixel_perfect": true,
  "program": "Scripts/Game.schb",
  "global_scripts": ["Scripts/Global.sch", "Scripts/Interface.sch"],
  "rooms": ["Rooms/Kitchen/Kitchen.room.json", "Rooms/Garden/Garden.room.json"],
  "items": ["Items/Key/Key.item.json"],
  "interfaces": ["Interface/Inventory.interface.json"],
  "cursors": [
    {"id": "default", "image": "Interface/Cursors/default.png", "hotspot": [0, 0]},
    {"id": "look", "image": "Interface/Cursors/look.png", "hotspot": [8, 8]}
  ],
  "default_cursor": "default",
  "fonts": [
    {"id": "speech", "file": "Fonts/Speech.ttf", "size": 20},
    {"id": "interface", "file": "Fonts/Interface.ttf", "size": 16}
  ]
}
```

| Property | Type | Rules |
|---|---|---|
| `version` | integer, **required** | must be `1` |
| `id` | identifier, **required** | the game's name |
| `program` | asset path, **required** | the compiled program (`.schb`): the build writes it, the runtime loads it |
| `global_scripts` | array of asset paths | script sources (`.sch`) with game-wide declarations only; no duplicates |
| `rooms` | array of asset paths, **required** | the game's room resources (`.room.json`), at least one, no duplicates; the runtime enters only these |
| `items` | array of asset paths | item resources (`.item.json`) in declaration order, with unique paths and IDs |
| `interfaces` | array of asset paths | persistent scene resources (`.interface.json`) in declaration order, with unique paths and scene IDs |
| `cursors` | array of objects | each cursor has a unique `id`; a static cursor an `image` asset path and a `hotspot` inside it, an [animated cursor](Adventure.md#animated-cursors) an `animation` (a `.anim.json`) and the name of one of its sprite `clip`s instead (no `hotspot`: each frame's pivot), checked when the game is loaded |
| `default_cursor` | identifier | starts the session with this declared cursor; omission starts with the native cursor |
| `fonts` | array of objects | named fonts: a unique `id`, a font `file` (TrueType or OpenType: `.ttf`, `.otf`, `.ttc`) and a pixel `size` from 1 to 256. Text objects name them by id |
| `transition` | object | how rooms change and fade by default: `effect` (`"immediate"`, the default, or `"fade"`), `duration` (seconds per fade phase, 0 to 3600, default 0.5) and `color` (an opaque colour code, `"#RRGGBB"` or alpha `FF`, default black). See [Adventure.md](Adventure.md#room-fades) |
| `speech` | object | game-wide speech settings: `font` (a font id; default the first font), `color`, `outline_color` (colour codes; default white with a black outline), `outline_width` (0 to 32, default 2), `max_width` (virtual pixels, default 600), `margin` (kept free at every screen edge, default 20), `speed` (characters per second, 1 to 1000, default 20) and `auto_advance` (default `true`). See [Speech.md](Speech.md) |
| `audio` | array of objects | named recordings: a unique `id` and a `file` (`.wav` or `.ogg`). Scripts play them by id ([Audio.md](Audio.md#adventure-audio)) |
| `thumbnail` | object | the size `capture_thumbnail()` fits its picture in: `width` and `height` (pixels, 1 to 4096 each; default 320 × 180). The picture keeps the game's aspect ratio. See [Adventure.md](Adventure.md#thumbnails) |
| `pixel_perfect` | boolean | aligns the room camera translation, software cursor anchor and interface artwork to whole virtual pixels. Interface picking follows the aligned placements. The host then scales the screen to the window with nearest-pixel filtering (smooth otherwise). Defaults to `false` |
| `resolution` | object | the game's virtual screen, the size its rooms and interfaces are authored for: `width` and `height` (both required, 16 to 8192 pixels each; default 640 × 360). The host scales it to the window |
| `export` | object | how the game is exported as a branded release ([Releasing.md](Releasing.md)); without it the game cannot be exported. All four fields are required: `name`, the application's display name (1 to 64 bytes, no control characters, no space at either end); `identifier`, a reverse-DNS application id (`"org.example.mygame"`: at least two dot-separated labels of ASCII letters, digits and `-`, each starting with a letter; at most 128 characters); `icon`, an asset path to a square PNG of at least 256 × 256 pixels (1024 × 1024 recommended); `file`, the base name of the executable, app bundle and game file (1 to 64 ASCII letters, digits, `-` and `_`, starting with a letter or digit). Nothing at runtime reads the icon, so it is not part of the game file or of the media fingerprint; every game build checks it |

The game loader opens every font file once to check that it is a supported font, and the build
checks that every text object names a declared font.

The game definition's raw bytes count towards the save fingerprint (`authored resources`,
[Snapshots.md](Snapshots.md#compatibility)), so changing `export` or `resolution`, like any edit of
the file, makes the saves of the earlier build incompatible.

A cursor hotspot is a pair of integer pixels measured right and down from the image's
top-left corner. Both coordinates must lie inside the image. The game loader decodes each
referenced image and checks its hotspot against the decoded dimensions.

The build discovers room, actor, item and interface scripts through their resources, with one role per
source. The shipped runtime loads the compiled program and item definitions. [The game build](Adventure.md#the-game-build)

## Inventory item resources

`*.item.json` defines one logical item. The game session creates its instance at startup.

```json
{
  "version": 1,
  "id": "key",
  "name": "Brass key",
  "sprite": "Items/Key/key.png",
  "hotspot": [32, 24],
  "script": "Items/Key/Key.sch"
}
```

| Property | Type | Rules |
|---|---|---|
| `version` | integer, **required** | must be `1` |
| `id` | identifier, **required** | unique among the game's items |
| `name` | string | initial display name, defaults to `id` |
| `sprite` | asset path | static image artwork; required unless the item is animated |
| `hotspot` | point | artwork-local coordinates inside the image, defaults to its centre; static items only |
| `animation_resources`, `animations`, `default_animation`, `channels` | | an animated item instead of `sprite`: exactly as on a [room object](Rooms.md#properties) (all but `channels` required together); not with `sprite` or `hotspot` |
| `script` | asset path | an optional `.sch` source containing one `item:` declaration |
| `pauseable` | boolean | whether the item's handlers freeze while the game is paused, defaults to `true` |
| `scale` | number or `[x, y]` | the manual scale, about the hotspot (also as the cursor item); each axis from 0.001 to 1000, default 1 |

An animated item:

```json
{
  "version": 1,
  "id": "orb",
  "animation_resources": { "main": "Items/Orb/orb.anim.json" },
  "animations": { "glow": { "resource": "main", "clip": "glow" },
                  "activate": { "resource": "main", "clip": "activate" } },
  "default_animation": "glow",
  "channels": ["sparkle"]
}
```

Each frame's pivot is the item's hotspot and its source rectangle its size, so frames of
different sizes stay anchored; clips may come from spritesheets with several pages. The clips
are resolved when the game is built (an unknown clip, resource or default animation is a build
error, naming the item resource).

The build and session loader validate image headers and dimensions through the image metadata
cache. The hotspot is the common anchor for interface placement and item cursors.
The session prepares CPU alpha masks through the scene artwork cache. The first visible
draw or graphical cursor selection prepares the GPU texture.

## Interface scene resources

`*.interface.json` describes an interface scene in virtual-screen coordinates.

```json
{
  "version": 1,
  "id": "inventory",
  "script": "Interface/Inventory.sch",
  "position": [0, 0],
  "visible": false,
  "persistent": true,
  "modal": true,
  "order": 20,
  "layers": [
    {"id": "inventory_panel", "sprite": "Interface/inventory_panel.png", "position": [200, 100],
     "blocks_picking": true}
  ],
  "objects": [
    {"id": "close_button", "sprite": "Interface/close.png", "position": [780, 120]}
  ]
}
```

Only `version` and `id` are required. Position defaults to `[0, 0]`, visibility,
persistence and modality to `false`, `order` (the stacking order among visible scenes, greater in front) to `0` and `pauseable` to `true`. A persistent scene is created when the
game starts and kept across room changes; a temporary one is created by `load_interface` and
destroyed at the next room change ([Adventure.md](Adventure.md#interface-lifecycle)). The optional script is an interface source. The
`layers` ([scenery layers](Rooms.md#scenery-layers)) and `objects` share an ID namespace, and
their ids are authored identifiers unique in the game. Their artwork, names, hit
areas and animations follow the room definitions. Scene origins use the game's virtual screen. Layers and objects are positioned relative to that origin. [Room property definitions](Rooms.md#properties)

### Scenery layers replace backgrounds and props (Milestone 4.9)

Rooms no longer have `background` or `props`, and interfaces no longer have `props` or
`layer`; all are rejected as unknown properties. Move them to `layers`:

```json
"background": { "image": "Rooms/Hall/background.png" },
"props": [ { "id": "column", "sprite": "Rooms/Hall/column.png", "position": [640, 262], "pivot": [14, 128] } ]
```

becomes

```json
"layers": [
  { "id": "hall_background", "sprite": "Rooms/Hall/background.png", "position": [0, 0] },
  { "id": "column", "sprite": "Rooms/Hall/column.png", "position": [640, 262], "pivot": [14, 128],
    "blocks_picking": true }
]
```

Props blocked picking by default; layers do not, so a prop that relied on that default needs
`"blocks_picking": true`. Layer ids are authored identifiers, unique in the whole game. An
interface's `"layer": n` becomes `"order": n`.

Room objects and layers may add `depth` and `depth_line`, and actor placements `depth`, to
place them in the room's [depth order](Rooms.md#depth); interface scenes reject these keys.
Objects and layers also take `parallax`, `zoom_factor` (rooms only), `opacity`, `tint`,
`scale`, `rotation`, `flip_x` and `flip_y`, actor placements `parallax`, `zoom_factor`, `opacity`,
`tint`, `scale` and `rotation` ([Projection and appearance](Rooms.md#projection-and-appearance)). A `scale`
is a number for both axes or `[x, y]`, each axis from 0.001 to 1000; an actor placement's
overrides the actor resource's `default_scale`.

## Pre-release resource format and compatibility policy

SCHUIMM is currently in active pre-release development. Its resource formats, scripting
language, public APIs and runtime architecture are not considered stable.

During this development phase:

- Architectural correctness, simplicity and maintainability take precedence over backwards
  compatibility.
- Authored resource schemas may change incompatibly whenever doing so improves the architecture.
- Resource format version 1 is provisional and does not represent a stable compatibility contract.
- Do not increment authored resource schema versions for internal development changes.
- Resource loaders should support only the current schema.
- Do not introduce legacy parsing branches, deprecated property aliases, compatibility adapters or
  resource migration systems.
- When a resource schema changes, update all affected repository assets, demonstrations, tests and
  documentation.
- Remove obsolete implementation paths rather than maintaining parallel old and new
  implementations.
- Existing prototype resources must not constrain architectural improvements.
- Preserve strict resource validation and useful error diagnostics.

Room objects, actor resources and actor placements can declare optional
`interactive` and [`hit_area`](Rooms.md#picking-entities) fields. With neither field supplied,
sprite-based entities are interactive and use the current frame's alpha for picking. Defaults
and placement overrides are resolved when the room instance is created.

**Pauseability.** Rooms, actor resources, interfaces and items take an optional boolean
`"pauseable"` (default `true`): whether they freeze while the game is paused
([Adventure.md](Adventure.md#game-pausing)). Room objects and interface objects take the same
property, but omitting it means *inherit the containing room or interface* (dynamically, also
after `set_pauseable` changes the parent), not `true`. An actor's value is its own, independent
of the room. Scenery layers take the same optional, inheriting `pauseable`. A value that is not a boolean is rejected with the property's path.

```json
{
  "version": 1,
  "id": "pause_menu",
  "persistent": true,
  "pauseable": false,
  "visible": false,
  "modal": true,
  "objects": [ { "id": "spinner", "position": [300, 200], "pauseable": true } ]
}
```

Entity events are authored in the associated room or actor script's behaviour block.
Room-object `interaction` definitions author an optional local offset and final direction.
Actor resources use the same definition keyed by target facing. See [room objects](Rooms.md#object-interaction-positions)
and [actors](Actors.md#actor-interaction-positions).

### Generated binary formats

Compiled bytecode and other generated binary formats must retain explicit format-version
validation.

Increment their format versions when incompatible binary or execution-contract changes occur.

Reject incompatible generated artifacts and regenerate them from their source files. Do not
implement support for historical binary formats during pre-release development.

The game build's compiled resources ([Adventure.md](Adventure.md#compiled-resources)) share one
container (`Resource/CompiledResource.h`): a 32-byte header, then the format's body. A binary is
written field by field and never dumps a structure. Integers are little-endian, floats are
IEEE 754 bit patterns, and a string is a `u32` byte length followed by UTF-8. Writers are
deterministic.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic: `"SCKC"` (keyframe clip), `"SCSS"` (spritesheet), `"SCRG"` (rig), `"SCAN"` (animation resource), `"SCRM"` (room), `"SCIF"` (interface), `"SCAC"` (actor), `"SCIT"` (item), `"SCGM"` (game), `"SCMF"` (runtime manifest) |
| 4 | 2 | format major (1) |
| 6 | 2 | format minor (0) |
| 8 | 4 | flags (0) |
| 12 | 4 | file size (equals the actual size; at most 16 MiB) |
| 16 | 4 | CRC-32 (IEEE, as zlib) of bytes 32 … end |
| 20 | 12 | reserved (0) |

A reader accepts its format's major version with a minor up to its own; anything else is
`Unsupported` with a rebuild hint. It checks the magic, flags, reserved bytes, size and checksum
before the body.

**Collection limits.** Each list or map in a compiled record has one bound, a public constant
shared by the JSON loader (which reports it at the field: `objects[8].animations: at most 4096
animations are supported, found 4097`), the record writer (which never writes past it) and the
reader:

| Collection | Limit | Constant |
|---|---|---|
| layers of a room or interface | 4096 | `room::maxSceneryLayers` |
| objects of a room or interface | 65536 | `room::maxSceneObjects` |
| regions, placed actors, scale-map points of a room | 65536 each | `room::maxRegions`, `maxPlacements`, `maxScaleMapPoints` |
| light maps of a room | 64 | `room::maxLightMaps` |
| animation resources, animations of an animated layer, object or item | 4096 each | `room::maxAnimationEntries` |
| animation resources, animations of an actor | 4096 each | `room::maxActorEntries` |
| clips of an animation resource; the spritesheets and images its clips use | 65536 each | `animation::maxAnimationClips`, `maxReferencedPaths` |
| frames of a sprite clip; nodes of a rig; events of a clip | 1024 each | `animation::maxFramesPerClip`, `maxRigNodes`, `maxClipEvents` |
| pages, sprites of a spritesheet | 64; 16384 | `animation::maxSpriteSheetPages`, `maxSpritesPerSheet` |
| each list of a game definition (global scripts, rooms, cursors, items, interfaces, fonts, audio) | 65536 | `adventure::maxGameEntries` |

### Compiled keyframe clips

`*.clip.json` compiles to `*.clipb` (`Animation/KeyframeClipBinary.h`), format 1.0. The body
follows the header, in this order:
1. `fps u32`, `length u32`, `loop u8`.
2. Sprites: a count, then for each one the image path, the source rectangle (x, y, width,
   height as `i32`) and the pivot (x, y as `f32`).
3. Tracks: a count, then for each track the node name, the property (`u8`, in `NodeProperty`
   order), a keyframe count and the keyframes. Each keyframe is `frame u32` and
   `interpolation u8` (`Interpolation` order), followed by only the value fields its property
   uses:
   - sprite, visible, flip_x, flip_y, draw_order: `i32`;
   - position, scale: 2 × `f32`;
   - rotation, opacity: `f32`;
   - tint: 3 × `f32`.
4. Spritesheet paths, then image paths. Each list is a count and sorted strings.
5. Events: a count, then `frame u32` and the name for each.

The reader checks the content against the limits the JSON loader enforces:
- fps, length, and the track, keyframe, event and sprite counts;
- strictly increasing keyframe frames within the length;
- enum ranges, and discrete properties only stepping;
- value ranges, sprite indices, and unique node/property pairs;
- identifiers, asset paths, and event order and frames;
- no trailing bytes.

An error reads `<logical clip path>: compiled clip: <reason>`. A sprite is stored resolved, so a
compiled clip needs no spritesheet or image header to load.

### Compiled spritesheets, rigs and animation resources

`*.sprites.json` compiles to `*.spritesb`, `*.rig.json` to `*.rigb` and `*.anim.json` to `*.animb`
(`Animation/AnimationRecords.h`), format 1.0 each. Each is a typed record (the field types of
[the next section](#compiled-rooms-and-interfaces)) of the `SpriteSheet`, `Rig` or
`AnimationResource` the JSON loader returns, with every sprite resolved. A resolved sprite is its
image path, its source rectangle (x, y, width, height as `i32`, inside 0 to 16384, width and
height at least 1) and its pivot (a point).

- A **spritesheet** is its `pages` (name, image, size: the image header's width and height,
  sorted by name) and its `sprites` (name, page index, resolved sprite, sorted by name). Grids
  are already expanded into named sprites with their resolved pivots.
- A **rig** is its `nodes` in declaration order (name; optional parent as a node index; optional
  resolved rest sprite; the rest pose: position, rotation, scale, opacity, tint as three factors,
  visible, flip_x, flip_y, draw_order), then the sorted paths of the spritesheets and images it
  was made from. Node depths and the evaluation order are not stored: the reader rebuilds them
  from the parents.
- An **animation resource** is its `clips` (name, fps, loop, frames as resolved sprite and hold,
  events as frame and name; sorted by name), then the sorted paths of the spritesheets and images
  it was made from. A clip's length and frame starts are not stored: the reader rebuilds them
  from the holds.

The sheet and image paths are kept for the game build's dependencies and for the content
manifest; loading the record reads neither. After reading, the reader checks sorted unique names,
page indices, that each sheet sprite uses its page's image and lies inside the page, unique node
names, parents without cycles within the depth limit (64), clip lengths (at most 2^20 timeline
frames), and event frames and order. An error reads
`<logical path>: compiled rig: nodes[2].rest.opacity: <reason>`.

### Compiled rooms and interfaces

`*.room.json` compiles to `*.roomb` and `*.interface.json` to `*.interfaceb`
(`Room/SceneRecords.h`), format 1.0 each. The body is a typed record of the `RoomResource` or
`InterfaceResource` the JSON loader returns: the validated, normalized definition, with defaults
applied, so the runtime reads the result of the loader's work instead of repeating it. Each
record type describes its fields once, in a function template run by both the writer and the
reader (`Resource/RecordIO.h`); field names exist only in the reader's messages and follow the
authored properties.

| Field type | Encoding |
|---|---|
| boolean | `u8`, 0 or 1 |
| integer | its own width: `i32` (sizes, outline widths), `u32` (colours `0xRRGGBBAA`), `i64` (interface order) |
| number | `f32`, finite, within the property's range |
| point | 2 × `f32`, each finite and within ±2^20 |
| string, identifier, asset path | `u32` length + UTF-8; identifiers and asset paths are validated |
| enumerator | `u8` (facing, alignment, `on_finish`, scale map and region types, hit area kind) |
| optional | `u8` presence (0 or 1), then the value |
| list | `u32` count, then the elements in authored order |
| map | `u32` count, then (identifier key, value) in strictly increasing key order |

A room is: `id`; `size` (width, height); `camera` (position, zoom, smoothing, dead zone);
optional `script`; `pauseable`; `layers`; `objects`; optional `scale_map` (type, points, optional
image, min and max scale); `light_maps`; optional `light_map`; walkable areas (id, points);
`regions` (id, type, then the rectangle or the points); `actors` (each placement with its
optional overrides). An interface is: `id`; optional `script`; `position`; `visible`; `modal`;
`persistent`; `order`; `pauseable`; `layers`; `objects`. Rooms and interfaces share the codecs of
scenery layers, objects, appearance, text, speech styles, hit areas, interaction points and
animation configurations.

Optional values stay optional: an object or layer without `pauseable` is stored without it and
still follows its room or interface at run time, and an actor placement's unset overrides still
come from its actor resource.

After reading, the reader checks the rules across fields that the runtime relies on: unique ids
(layers and objects share one namespace; walkable areas, regions and placements have their own),
one kind of artwork per layer or object, animation references and channel names, depth lines,
appearance capabilities (no flipped text, no parallax in interfaces), polygon shapes, scale maps,
the selected light map, and the room-only properties of interface items. An error reads
`<logical path>: compiled room: <field>: <reason>`, for example
`Rooms/Hall.room.json: compiled room: objects[1].id: duplicate id 'door'`. Authoring diagnostics
(unknown properties, wrong JSON types, colour codes) stay with the JSON loader.

### Compiled actors, items and game definitions

`*.actor.json` compiles to `*.actorb` (`Room/ActorRecords.h`), `*.item.json` to `*.itemb` and
`*.game.json` to `*.gameb` (`Adventure/GameRecords.h`), format 1.0 each, except the game
definition at 2.0 (Milestone 5, Phase 4 added the resolution and export settings). Each is a typed record
with the field types of [compiled rooms](#compiled-rooms-and-interfaces), sharing their codecs
for hit areas, interaction points, speech styles and object animation sets. References are
stored as written and resolved after decoding, by the same code as for the JSON.

- An **actor** is: `id`; optional `name` and `script`; `animation_resources` (name → path);
  optional `rig`; `animations` (name → `on_finish`, `preserve_phase`, an optional mapping per
  facing from north to north_west, optional `any`, optional `fallback` facing; a mapping is
  resource name, clip, `flip_x`, where a rigged actor's clip is its `*.clip.json` path and its
  resource name is empty); `default_animation`; `channels`; `default_facing`; `default_scale`
  (a point); `perspective_scale`; `light_map_enabled`; optional `movement` (speed, walk and idle
  animation, `perspective_speed`); `interactive`; `pauseable`; optional `hit_area`; one
  interaction point per facing; `speech`.
- An **item** is: `id`; `name` (the id if not authored); optional `sprite`; optional `hotspot`
  (unset: the centre of the sprite's image, measured when the item loads); optional animation set
  (resources, animations, default animation, channels); optional `script`; `speech`;
  `pauseable`; `scale`.
- A **game** is: `id`; `program`; `global_scripts`; `rooms`; `cursors` (id, optional image,
  hotspot, optional animation, clip); optional `default_cursor` (a cursor index, `u32`);
  `pixel_perfect`; `items`; `interfaces`; `fonts` (id, file, size); `speech` (optional font,
  colour, outline colour and width, max width, margin, speed, `auto_advance`); `transition`
  (effect, duration, colour); `audio` (id, file); `thumbnail` (width, height); `resolution`
  (width, height); optional `export` (name, identifier, icon, file).

After reading, the reader checks the rules the runtime relies on. For an actor: sprite
animations or a rig, not both; each mapping's resource declared (or a `*.clip.json` clip for a
rigged actor); `any` alone or at least one facing; a fallback with a mapping; the default,
movement and speech animations present; the speech channel declared; channel names; the default
scale. For an item: a sprite or an animation set, not both; no hotspot with animations; the
animation set's references; no actor-only speech properties; the scale. For a game: the
extensions of the program and of the listed scripts, rooms, items and interfaces, each listed
once; at least one room; unique cursor, font and recording ids; each cursor either an image with
a whole-pixel hotspot or an animation with a clip name; the default cursor in range; the speech
font declared; an opaque transition colour; WAV or Ogg recordings; the resolution's range;
the export settings' fields, by the same rules as the JSON. An error reads
`<logical path>: compiled actor: <field>: <reason>`.

An actor's references are then resolved through the actor library, so a reference that no
longer fits fails when the actor loads, with the resolver's code and the field:
`Actors/Walker/walker.actor.json: animations.wave.south.clip: animation resource
'Actors/Walker/walker.anim.json' has no clip 'wave_south'`.

### Runtime manifest

The game build writes the game's content manifest (`Adventure/GameManifest.h`,
[Snapshots.md](Snapshots.md#the-content-manifest)) next to the compiled game definition as
`<game>.manifestb` (`Adventure/RuntimeManifest.h`), format 1.0, a typed record:

| Field | Type |
|---|---|
| `game_id` | identifier |
| `program` | digest: the program fingerprint |
| `resources`, `media` | digest each: the component fingerprints |
| `entries` | list of: path, kind (`u8`), digest (the SHA-256 of the authored file) |
| `rooms` | list of: id (identifier), path; in the game definition's order |

A digest is 32 raw bytes. The kinds are: 0 game, 1 program, 2 room, 3 interface, 4 actor,
5 item, 6 animation resource, 7 spritesheet, 8 rig, 9 keyframe clip, 10 image, 11 font,
12 audio. The program is the program role, images, fonts and audio are media, and every other
kind is a resource. Entries are sorted by path, each path once.

After reading, the reader checks: exactly one game entry and one program entry; each room is an
entry of kind room, every room entry is listed as a room, and room ids and paths are unique; the
`resources` and `media` digests are those of the entries. An error reads
`ActorDemo.game.json: runtime manifest: rooms[1].id: 'hall' is used twice`. The session then
checks that the game entry is the game it starts, that the program's fingerprint matches, and
that the rooms are the game definition's (Adventure.md, "The runtime manifest").

### Game archive

A compiled game as one file, provisionally `<Game>.schuimm` (`Resource/GameArchive.h`): the files
of the published output directory (the compiled resources, the runtime manifest, the program and
the media; `planGameOutput`), uncompressed, keyed by `AssetPath`. `schuimmc --archive FILE`
writes it, and `AssetLocator::openArchive` mounts it. It does not use the compiled-resource
container: a game can be far larger than 16 MiB, and entries are read one at a time.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic `"SCGA"` |
| 4 | 2 | format major (1) |
| 6 | 2 | format minor (0) |
| 8 | 4 | flags (0) |
| 12 | 4 | reserved (0) |
| 16 | 8 | file size |
| 24 | 8 | index offset |
| 32 | 8 | index size (the index ends the file) |
| 40 | 4 | CRC-32 of the index |
| 44 | 4 | CRC-32 of bytes 0 … 43 |
| 48 | 16 | reserved (0) |
| 64 | … | entry data, back to back, in index order |
| index offset | … | `u32` count, then per entry: path (`u32` length + UTF-8), `u64` offset, `u64` size, `u32` CRC-32 |

Paths are sorted by byte order, each once. There are no timestamps or padding, so the same game
gives byte-identical archives on every platform and in clean and incremental builds.

Opening checks, before anything else is read:
- the magic;
- the version: another major, or a newer minor, is `Unsupported` with a rebuild hint, for
  example `game archive version 2.0 is not supported (this engine reads 1.0); build the game again`;
- the header CRC, flags and reserved bytes;
- the stated size against the file's: a shorter file is
  `is truncated: the header says N bytes, the file has M`;
- the index: its range and CRC, its count (at most 2^20 entries), and every path (valid,
  strictly increasing);
- the entries' ranges: the first starts at 64, each next where the previous ends, and the last at
  the index. So every entry lies inside the file and none overlap.

Each entry is checked against its CRC-32 when it is read.

### Stable release

A formal backwards compatibility and resource migration policy will be established when SCHUIMM's
architecture and resource formats are sufficiently mature for public game development.

Until then, backwards compatibility with previous development commits is explicitly not
guaranteed.

## What this means for the loaders

Every authored format is at `"version": 1`, and a file with any other version is rejected with a
message naming the version. Schema changes before release change version 1 in place, together
with every file in the repository that uses it.

## Development projects

The [project descriptor](../DevKit/Projects.md) locates the asset root and game definition.
It is editor metadata and is excluded from the runtime format contract.
The [DevKit resource guide](../DevKit/Resources.md) explains how the editor indexes
these authored formats, validates open buffers and repairs known resource paths.

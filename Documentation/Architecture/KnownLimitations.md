# Known limitations

Scope limits and platform caveats as of Milestone 4.10 Part I. Where a limit belongs to a low-level
engine class rather than to what a game sees, the class is named.

## Scope

* One window per application is assumed by the `Application` (backends can create more).
* No text input (characters, IME, dead keys): only physical key state. Keypad keys and some rare
  keys (Pause, PrintScreen, media keys) map to `Key::Unknown`.
* No gamepads, touch or cursor-capture (relative mouse) APIs. Animated cursors play one sprite
  clip each (no channels, speed or events), and the operating-system cursor is not animated.
  This is by design, not a gap to fill: effects go into the clip itself (more frames, other
  holds), and a different pace is another cursor ("busy", "busy_fast"). Speed or channels are
  added only when a game needs what a clip cannot do.
* Fixed framebuffer format: RGBA8 with 24-bit depth and 8-bit stencil, no MSAA, no sRGB.
* Single-threaded except for the audio mixer thread; the Logger is the only thread-safe
  component. `ResourceCache`, `TextureCache`, `Font` and `AudioDevice` must be used from the main
  thread. Resource loading is synchronous (no asynchronous loading). The one exception is audio:
  Ogg Vorbis music and long recordings stream, decoded a little at a time on the main thread
  ([Audio.md](Audio.md#streaming)).

## DevKit room and interface preview

* [Visual authoring](../DevKit/VisualAuthoring.md) edits room geometry in the ordinary canvas. Camera view is for inspection. Use the preview fields there for numeric camera movement. Placement-specific hit areas are editable. Actor speech, approach directions and perspective participation come from the reusable actor resource.
* Navigation tests calculate a path without simulating walking or dispatching scripts. Use playtesting for gameplay picking and speech. Map overlays use a 48 by 48 sample grid. Appearance evaluation uses the original map. Missing or invalid maps use a neutral preview until repaired. Images are selected from assets and painted externally.
* Definition previews use existing clips and rigs. They show movement animations in place and local speech anchors. Use playtesting for path traversal, gameplay picking, speech placement against screen edges and scripts. Repair malformed definitions in Properties or JSON. Spritesheets and sprite animations have visual editors with their own limitations ([spritesheets](../DevKit/Spritesheets.md#limitations), [animations](../DevKit/Animations.md#limitations)). Editors for rigs and keyframe clips follow in later parts of [Milestone 8](../DevKit/Milestone8.md).
* Audio inspection reads up to 32 MiB for WAV and 128 MiB of compressed Vorbis data. Playback needs a usable output device. Texture and font limits apply separately to each tab. Closing unused tabs reduces memory pressure.
* Interface previews use an explicit inclusion order for equal stacking values and a room's initial camera. Scripts, transitions and inventory logic require playtesting. Each tab can show one sample per item resource. Object samples use the object ID and can disappear on rename or reappear on ID reuse. Clear samples before repurposing IDs. The artwork budget applies per tab. Inventory resource, reusable actor and media authoring remain later stages. Timelines for keyframe clips belong to Milestone 8.

## Rendering

* One blend mode (premultiplied "over"). No additive, multiply or masking modes, no custom
  shaders or post-processing effects beyond drawing render targets as textures.
* Blending and premultiplication happen on sRGB-encoded values, not in linear light.
* Textures: RGBA8 only, no mipmaps, no compressed formats. Only dynamic textures can be updated
  after creation.
* Render targets have no depth or stencil buffer and no MSAA.
* `readPixels` (thumbnails) waits for the GPU, so a capture costs a frame some time. Reading back
  un-premultiplies the colour: at low alpha a channel has few distinct values, so translucent
  pixels of a capture lose some precision. Game captures are opaque except where the game draws
  nothing over the black clear, so this rarely shows.
* A thumbnail is scaled down by averaging the covered pixels; there is no sharpening or gamma-
  correct filtering.
* The OpenGL read-back runs in the integration tests, which CI runs only on Linux.
* Images shown with `set_image` are drawn with the room's texture filtering and have no mipmaps,
  so an image shown much smaller than its pixels can shimmer. Each image is one texture: an image
  larger than the device's maximum texture size cannot be shown (the draw fails).
* Sprite layer ordering applies between two flushes. Changing the view, switching render targets
  or clearing flushes, so draws before and after such a call are never interleaved by layer.
* Up to 16 textures per batch (fewer if the driver reports fewer units). The fragment shader
  selects the texture with a branch chain; very old drivers may run that slower than a
  single-texture shader. The batch size is fixed at 4096 quads per draw call.
* A texture or render target must stay alive until the draws that use it are flushed (at the
  latest the end of the frame). This is documented, not checked.
* The camera has no rotation, no shake, no paths and no camera modes, and there is one camera;
  following is exponential smoothing with an optional dead zone, and `move_camera_to` and
  `zoom_camera_to` interpolate one value each with four easing curves (no general tweening).
  Following samples a moving target once per update, so its motion depends slightly on the
  frame rate (a stationary target's does not). A movement ends on time even where the bounds
  keep the camera from its destination; it stops at the bound. There is no script function that
  reports the camera's target or whether an operation is running.

## Text

See [Text.md](Text.md).
* **Fonts:** TrueType and OpenType outline fonts (TrueType or CFF outlines). No bitmap or colour
  fonts; variable font axes are not exposed.
* **Layout:** text wraps at spaces when it has a maximum width (`max_width`, speech's
  `max_width`), and `\n` breaks a line. There is no Unicode line breaking and no hyphenation; a
  word wider than the line is broken between code points. There is no shaping, ligatures,
  bidirectional or vertical text: one code point is one glyph, and combining characters are not
  composed.
* **Kerning:** legacy `kern` tables and simple GPOS pair adjustment only (FreeType's basic
  support, locally patched to tolerate contextual lookups, see `ThirdParty/README.md`).
  Class-based, context-dependent kerning is not applied.
* **Sizes and scaling:** a font has one pixel size. Text scaled by the camera zoom (room text),
  by a manual or perspective scale, or by the window scale is resampled, not rasterised again.
* **Glyph atlas:** each game font has up to 8 atlas pages of 512×512 (the low-level `Font`
  class defaults to 4). Filled glyphs and their outline masks (one per outline width) share it.
  A glyph that does not fit any more is drawn as nothing; the first time, a warning naming the
  font is logged. Glyphs are never evicted and the atlas does not grow beyond its pages, which
  matters once games are localised into large scripts.
* **Speech** is not paginated, never shrinks its font, and simultaneous lines may overlap; a
  line taller than the screen overflows at the bottom. One line per speaker and one without a
  speaker.

## Audio

* WAV (PCM 8/16/24/32-bit integer, 32-bit float; mono/stereo) and Ogg Vorbis (mono/stereo) only.
  No FLAC or MP3. Only Ogg Vorbis files stream; WAV files are always decoded whole. A streamed
  file's compressed bytes are kept in memory while it plays.
* Three fixed buses (effects, speech, music) under the master volume; no designer-defined buses,
  routing, effects or equalisers.
* One music channel: no playlists, layers, stingers, adaptive or beat-synchronised transitions.
  Fades are linear in volume (no equal-power curve) and last at most 3600 seconds. Music always
  loops, and a new track always starts from its beginning.
* Resampling to the device rate is linear interpolation (adequate for effects, not mastering
  quality). There is no per-voice pitch, effects or 3D positioning; panning is a stereo balance.
* 32 simultaneous voices, with no voice stealing or priorities. At the device level
  (`AudioDevice::play`) a playback is refused when all are busy. For a game
  ([Audio.md](Audio.md#adventure-audio)): an effect then runs silently on the game clock (with a
  warning), a voiced line shows its text, and a music request fails without changing the music.
* A whole-file Ogg Vorbis decode is limited to 128 MiB of samples (about 6 minutes of stereo at
  44.1 kHz); longer recordings must stream. Damaged or truncated files are rejected, not
  decoded in part.
* The output device is chosen once (the system default). Device changes (headphones plugged in)
  are handled by the OS or miniaudio's default-device routing, not by the engine; a device that
  disappears is not re-opened.
* A restored snapshot's sounds start again within an audio period of where they were heard
  (positions are exact to the frame for the mixer, but the period being played when the snapshot
  was taken is lost or repeated). Restoring right after another restore can briefly need twice
  the voices: the old game's voices are freed only once the audio thread has stopped them, so a
  restore with more than 16 sounds playing may run some silently (with a warning).
* Playback control is state, applied once per audio period (about 10 ms): a pause and resume
  within the same period cancel out, and only the last volume set in a period is ramped to.
  Nothing is lost, but changes faster than one period are not individually audible.
* WAV files must be strictly consistent (see [Audio.md](Audio.md#formats)): a trailing partial
  frame, an unknown extensible sub-format or inconsistent valid bits make the whole file fail
  instead of being repaired.

## Resources and assets

* EngineDemo and ActorDemo require an absolute path when using `--assets`.
* PNG is the only image format. Images are always decoded to RGBA8; there is no greyscale or
  compressed-texture format, and no mipmaps.
* 16-bit PNGs without a `gAMA`/`sRGB` chunk are treated as linear and converted to sRGB (libpng's
  rule for the simplified API).
* Asset paths are compared case-sensitively, but macOS and Windows file systems are usually
  case-insensitive. A wrong-case path that works there fails on Linux; the engine does not
  detect the mismatch. Unicode normalisation (NFC/NFD) of file names is not handled either.
* Asset paths that would traverse above the asset root are rejected during normalization.
  Symbolic links inside the root are followed.
* No packed asset archives, hot reloading or asset database; the asset path is the resource's
  identity.
* Compiled assets (GameBuildRoadmap.md, Phase 1 and Phase 2 stages A to F) cover every authored
  resource kind: the game definition, rooms, interfaces, actors, items, animation resources,
  rigs, spritesheets and keyframe clips.
  * The build stages the program and the media into the output from the authored asset root,
    so `ActorDemo/LocalAssets` overrides (art that is not in the repository) are not in the
    compiled game.
  * Resources are compiled only when the game build reaches them: the game definition, a listed
    room, interface or item, an actor placed in a listed room, or a cursor. An actor or animation
    resource only a script names (none can yet) would be missing in compiled mode.
  * Objects and records of resources the game no longer uses stay in the cache (`Objects/`,
    `Records/`); the published output never holds them, but nothing prunes the cache.
  * Publishing writes the complete output each time something in it changed: a one-clip edit
    copies every file of the game again (no hard links or partial updates). The archive of
    Phase 3 replaces the directory.
  * On Windows, publishing fails while a running game holds files of the output open.
  * The game archive stores entries uncompressed, and each read loads a whole entry (a streamed
    Ogg file is read into memory first, as from a directory). There is no memory mapping and no
    partial read.
  * The archive is written after the output swap. If that write fails, the new `Output` stands
    next to the previous archive; the build reports the error and the next build writes it.
  * The development ActorDemo does not deploy the archive; the export (`ActorDemoExport`,
    [Releasing.md](Releasing.md)) ships it beside a branded launcher.
  * schuimmc writes the `-o` program file before it commits the output. If that commit fails
    (a rename error), the new program file stays while `Output` keeps the previous game.
  * The tests for links in the cache folders use POSIX symbolic links. Windows junctions take the
    same code path (`fs::linkInfo` reports every reparse point as a link) but have no test.
  * Collection limits (objects, regions, placed actors and scale-map points per room; 4096
    animation resources and animations per animated layer, object, item or actor; clips per
    animation resource; entries of each game-definition list) are shared by the JSON and
    compiled formats ([ResourceFormats.md](ResourceFormats.md)); a resource over one fails to
    load in both modes.
  * A compiled room's referenced files are not checked when it loads; the game build checked
    them, and a missing one is reported when the room loads it.
  * Compiled resources run from a directory only; there is no archive.
* The file system layer passes relative paths to the OS unchanged, so they resolve against the
  current directory. Engine code uses absolute paths (`AssetLocator` always does).
* `ResourceCache` releases a resource only when its last holder lets go (shared ownership);
  there is no memory budget or eviction.
* Animation frame size checks read the whole image file to inspect its PNG header. Room
  loading also decodes pixels to build the sprite picking masks.
* No application packaging (installers, icons, Info.plist customisation beyond the bundle ID).

## Rooms

See [Rooms.md](Rooms.md).
* Each adventure session has at most one active room. Scripts change rooms with `change_room`;
  one transition at a time (later requests are ignored until it completes, not queued). Rooms
  are not kept when left: entering a room again starts it from its authored defaults. See
  [Room transitions](Adventure.md#room-transitions).
* Transitions are immediate or fade through a colour (linear); there are no wipes, dissolves,
  scrolling or image transitions. A fade covers the room only, never interfaces or speech.
  Transition colours are opaque, and fades last at most 3600 seconds.
* `AdventureRuntime::enterRoom()` (hosts and tests) builds the new room before destroying the
  old one, unlike `change_room`; snapshot restoration has its own path (Snapshots.md) and does
  not reuse it.
* A fatal lifecycle error stops the game for good: the host restarts it (`GameSession::restart`)
  or reports it; the failed session cannot be resumed.
* Session snapshots (Snapshots.md) keep only the active room: rooms left earlier start from their resources when
  entered again, as without a snapshot.
* Game pausing is one flag (`pause_game`/`resume_game`), not a stack: nested pause requests
  (a menu opened from a paused cut-scene) are the game's to count.
* A sound keeps the pause context of the coroutine that started it, as it was then: a later
  `set_pauseable` on that coroutine or entity is seen through the key, but a sound started by a
  coroutine that ended does not follow a new coroutine.
* A frozen coroutine keeps its remaining wait; nothing catches up after the resume, so timers
  measure unpaused time only. There is no paused-time clock for scripts.
* `quit_game()` and `restart_game()` suspend, so a synchronous `init()` or `exit()` cannot call
  them. A restart keeps the audio bus volumes and speech settings only. Scripts save and load
  with `save_game()` and `load_game()` (SaveFiles.md); saves of one development build may not
  load in the next.
* Interface fades change opacity only, linearly; there is no sliding or scaling. A fading
  interface is composited at the virtual resolution through one shared render target, so a
  fading scene costs a target switch per frame.
* Light maps ([Rooms.md](Rooms.md#light-maps)) colour a whole entity by the light at its position,
  one sample per entity per frame: there are no light sources, shadows, normal maps or
  per-pixel lighting, and no transitions between maps or maps made at run time. Colours are
  multiplied as numbers, without colour management or gamma correction. A map's size is limited
  like any image (16,384 pixels a side); its texels stay in memory for as long as a room using it.
* Texture scale maps ([Rooms.md](Rooms.md#perspective)) are sampled once per entity at its
  position: a large object or layer is scaled uniformly, not distorted across its width. Walking
  over a texture map is integrated numerically: positions agree across frame rates within 0.001
  room pixels (a linear map is exact up to rounding). An update costs work in proportion to the
  texel lines crossed, so very fine maps under very fast walks cost more; 64 x 64 is usually
  plenty.
* Regions are not checked against the room bounds (walkable areas and scale-map points are).
* Loading reports the first error only, not every error in the file.
* Room object and actor references resolve against the active room and expire when it is destroyed.
  Item references are scoped to the game session; interface scene and interface object
  references to their scene instance (a persistent scene lives until it is unloaded, a temporary
  one until the next room change). An unloaded interface is not kept: loading it again starts
  from its resource.
* A `RoomInstance` must be destroyed outside the script scheduler update. Destruction cancels
  room-owned and actor-owned coroutines. Session work can survive the room change, though a
  session coroutine waiting on a cancelled room operation or entity event is also cancelled.
* Room ids are not checked for uniqueness across a game (a single file cannot know the others).

## Actors and animation

See [Actors.md](Actors.md) and [Animation.md](Animation.md).
* Actor scripts run as instance-owned handlers. A fresh room instance starts actors from
  their authored placements and initializes their script variables again. A session snapshot
  keeps the active room's actors (Snapshots.md), also in save files (SaveFiles.md). See
  [Actor scripts](Actors.md#scripts).
* Changing to a different directional clip restarts it, also when a walk turns at a waypoint,
  unless the animation has `preserve_phase` ([Actors.md](Actors.md#keeping-the-phase-across-directions)),
  which maps the normalised phase linearly (no per-frame foot matching or blending).
* Room [depth](Rooms.md#depth) is per entity: a ground y, a fixed depth or a depth line.
  Rendering has no per-pixel depth or authored occlusion masks, so an entity is wholly in front
  of or behind another. Contradictory depth lines are drawn in a fallback order with a warning;
  split such artwork into pieces. While a depth line is visible, composition costs O(L·N)
  comparisons plus the overlapping pairs of the other entities, per frame and pick.
  Interface scenes and items have no depth. Foreground [scenery layers](Rooms.md#scenery-layers)
  with `blocks_picking` can block [picking](Rooms.md#picking-entities) by their sprite alpha.
* [Parallax and zoom factors](Rooms.md#projection-and-appearance) change only where artwork is
  drawn and picked: an entity's logical position, interaction position, navigation and depth stay
  in room space, and the camera follows logical positions. Items cannot be rotated or flipped, and
  actors are not flipped by scripts (their facing mirrors them); text objects cannot be flipped.
  Items have no authored opacity or tint (scripts only).
* [Animated properties](Adventure.md#animated-properties) cover the position, rotation, manual
  scale, opacity and tint, each along one of four easing curves from its value at the start to
  one destination: no parallax, zoom factor, depth or flip operations, no paths, curves of the
  designer's own, delays, loops or sequences (a script waits and starts the next one), no tween
  objects to keep and restart, and no blending of several operations on one property (the last
  one wins).
* [Animation events](Animation.md#animation-events) start handlers without arguments, on actors,
  objects and items only (scenery layers and cursors have no behaviour). At most 1024 events per channel and 4096 in all are delivered per update; the
  rest are dropped with a logged warning. Handlers started by an update run after the coroutines
  that were already running, in start order, also a waiter of the playback whose last-frame
  event started them.
* Animation has no blending, cross-fading, state machines or priorities: of
  an entity's [playback channels](Animation.md#playback-channels) (at most 16, base included)
  the latest started wins. A script can wait for a non-looping playback to finish. Completion
  (`hold` or `release`) belongs to the animation; the script language has no optional arguments,
  so `play_animation` has no per-call override.
  Only actors can be [rigged](Rigs.md#rigged-actors); room objects, scenery layers and items use
  sprite clips. An actor has either a rig or sprite animations, never both, and one rig for its
  whole life (no rig changes at run time). Rigs have no mesh deformation, inverse kinematics or
  constraints; at most 1024 nodes, 64 levels deep. A rigged actor is picked by the alpha of its
  node sprites or by its hit area; its measured size is its drawn nodes' bounding rectangle, not
  a tight outline. Nodes whose composed transform leaves the
  [numerical limits](Rigs.md#numerical-limits-of-evaluated-geometry) (a scale factor beyond 65 536
  or a position beyond 2^20 pixels, after the hierarchy multiplies) are not drawn, picked or
  measured until they return within them. A rig's whole-actor mirroring comes from base only; an
  overlay cannot turn the actor round, so a gesture that should face the other way needs its own
  artwork or a node flip.
* Turning to a direction whose clip of the same animation loops differently (one direction
  looping, another not) ends the playback as replaced and continues with a new one.
* Clip frame rates are whole numbers from 1 to 240 FPS (no 23.976), and a clip is at most 2^20
  timeline frames. Animation time is rounded to the nearest flick (1/705 600 000 s) once per
  update: exact for every common update rate, at most half a flick per update otherwise (at
  most about 2.55 ms per hour at 1000 irregular updates a second).
* [Spritesheets](Sprites.md) use artwork as supplied: neither the engine nor the DevKit does
  automatic work on it. They do not
  pack atlases, split oversized pages or trim artwork. A page larger than the GPU's maximum
  texture size loads (only its header is read) but fails when its texture is created, with the
  page's path in the error. Every page is a separate texture; sprites on different pages still
  draw in submission order, possibly in more batches.

## Navigation and movement

See [Navigation.md](Navigation.md) and [Actors.md](Actors.md#movement).
* Each actor has one current walk. When movement is needed, `walk_to` and `walk_to_entity`
  suspend the calling script until the request ends. Replacing an in-progress walk cancels
  its waiter. Use `spawn walk_to(...)` to let the current script continue during the walk.
  See [Walk completion](Adventure.md#walk_to).
* `force_walk_to` is one straight line with no navigation at all: it does not stop at walls or
  other actors, and an actor it leaves outside the walkable areas cannot `walk_to` until it is
  back on walkable ground.
* [Continuous walking](Adventure.md#continuous-walking) keeps the walk playback only across
  requests made in the frame of an arrival (the script the arrival resumes). Time left over in
  that update is not carried into the next walk, which starts with the next update; a walk
  requested later, or in another direction, starts its clip as usual.
* Actors are points: no clearance, no collision or avoidance between actors (they may pass through
  one another), no acceleration.
* Navigation is static: no dynamic obstacles, navigation links or one-way areas.
* Paths are geometrically shortest; travel time (perspective speed) does not affect the route.
* At most 32 walkable areas, 256 walkable-area points and 512 navigation corners per room
  (visibility-graph cost).
* Authored polygon points must be more than 1/64 px apart (the geometry tolerance).

## Scripting

Language scope (version 4.5, see [Language.md](../Scripting/Language.md#12-limitations-version-45)):
* no `break`/`continue`, `//=`, `%=`, nested arrays, dictionaries, general structures,
  constants or exception handling (the files of a game form one program, without imports);
* no joining of coroutines (`wait(coroutine)`), spawned blocks, closures or coroutine groups;
* `str()` does not convert vectors, enums or references (only `print` shows them);
* authored identifiers are unique in the whole game, so rooms cannot reuse an object id such as
  `door`; only recurring actors (same id, same actor resource) share one. A recurring actor is a
  new instance in every room visit: no actor state carries over;
* object handlers use natives to reach object state. Global scripts choose which entity events
  to dispatch for player input;
* ActorDemo's camera follows the hero every frame, so a script's `set_camera_position` there lasts
  only until the next frame (zoom is kept);
* a game is compiled in one run (no incremental build cache); natives are linked by exact
  signature, and engine enums by qualified name and members.
* Bytecode format 4.5 reads 4.0 to 4.4 bytecode ([Bytecode.md](../Scripting/Bytecode.md)).
  Bytecode from earlier major versions requires recompilation.
* Conversations have no engine support beyond speech, text objects, events and coroutines
  ([Conversations.md](Conversations.md)): paging, scrolling and keyboard selection of replies are
  the game's to write. Interface objects cannot be created at run time, so a dialogue interface
  has a fixed maximum number of replies.

Inventory supports one ordered collection per game session. Item quantities and currency
are represented in script. Each item can be placed in one interface scene at a time.
Items are animated like room objects (sprite frames, channels, speed, events), not rigged.
Games author inventory layout, selection and combinations
in script. Interface scenes and their objects are declared in resources. Modality affects
picking; scripts decide how to handle the resulting mouse event. Session snapshots keep the
inventory (Snapshots.md), also in save files (SaveFiles.md).

Runtime:
* Coroutine state is captured and restored as part of a session snapshot (Snapshots.md), in
  memory or in a save file (SaveFiles.md).
* The save natives other than `save_game()` and `load_game()` read or delete files
  synchronously, during the script update; a slow disk still shows as a longer frame on screen,
  but that time is not game time (SaveFiles.md, "Time"). Their error
  texts (`get_save_error()`) are English; `get_save_date()` formats the time one way
  (`YYYY-MM-DD HH:MM`, local time).
* Saving and loading run synchronously on the main thread, between frames: a large save shows
  as one long frame. The time it took is taken off the next frame, so the game does not jump,
  but audio plays on meanwhile. There is no background or incremental saving and no cloud storage.
* Saves have no compatibility guarantee yet: a save of one development build, or of other game
  content, is refused by the next, never migrated (SaveFiles.md, "Development compatibility").
* A save made by the host (`GameSession::writeSave`) has no thumbnail and no continuation.
* Windows has no directory sync after the rename of a save; on POSIX systems a failed directory
  sync after the rename is logged and the save still counts as written (SaveFiles.md).
* A suspending **native** operation completes with no result or with a boolean (`walk_to`,
  `interact`); natives cannot return other types from a suspension. Script functions are not
  limited: a designer-written suspending function returns any type, such as the `choose()` of
  [Conversations.md](Conversations.md), which waits with `wait(0)` and returns an `int`.
* Script changes require a rebuild. With the Visual Studio generator, the regenerated bytecode
  is deployed when the demo executable relinks. Rebuild the affected demo after editing a script.
* Waits use the engine's clamped frame delta, so after a stall longer than 0.25 s waits run
  late by the clamped amount (as all game time does).
* Register types are verified at load time, but whether a register is written before it is read
  is not; the VM therefore still checks operand tags per instruction. This costs a little speed
  but keeps execution memory-safe for any bytecode.
* String and array values use non-atomic reference counts and belong to the game thread.

macOS 10.13: the scripting code avoids APIs newer than 10.13 and builds with
`-Werror=unguarded-availability-new`. Because Apple Silicon builds are checked against macOS 11
only, it was additionally built for x86_64 with deployment target 10.13 (binaries carry
`LC_VERSION_MIN_MACOSX 10.13`), and the unit tests passed under Rosetta on macOS 26. It has not
been run on a real 10.13 machine.

## Releases (Milestone 5, Phase 4)

* The export signs nothing, and builds no installer, ZIP or disk image: the release folder is
  the result ([Releasing.md](Releasing.md) gives the signing and notarization order).
* On Linux a launch error is reported on the console and in `Launcher.log` only: there is no
  error dialog without a GUI toolkit. A desktop entry names the launcher by an absolute path, so
  `install-desktop-entry.sh` must run again after the release folder moves. The window has no
  icon of its own (`_NET_WM_ICON`); the desktop shows the entry's icon through `StartupWMClass`.
* The version in the executable's information and the Info.plist is the engine's
  (`PROJECT_VERSION`); a game has no version of its own yet.
* The export settings and the resolution are part of the game definition, whose bytes count
  towards the save fingerprint: changing them makes earlier saves incompatible.
* The icons are scaled in sRGB, not in linear light (integer area averaging, so they are the same
  bytes on every platform), and every size comes from the one PNG: hand-drawn small sizes are not
  possible yet.
* The game player has no options menu of its own (window mode, volume): what the game's scripts
  offer is what the player gets.

## Platform caveats

**All**
* Fullscreen is borderless/desktop-resolution; exclusive fullscreen with mode changes is not implemented.
* When VSync is "on", the actual behaviour depends on drivers and compositors, which may override
  the swap interval. The self-test reports this as a warning.
* A failed OpenGL activation ends rendering on that device. Its private context
  reclaims abandoned objects on destruction. There is no automatic device recovery.

**CI**
* Hosted Windows and macOS runners have no usable OpenGL driver (Windows: GDI OpenGL 1.1 only;
  macOS: a VM with no hardware-accelerated pixel format), so integration tests (real window and
  context) are built but not run there. They are run by hand on machines with a GPU. The job
  summaries state this.
* Real audio output is tested in CI only on Linux, against a PulseAudio null sink. On Windows
  and macOS the `audio` test runs as an informational probe whose result (an output device or
  none) is reported but does not decide the job. The mixer and the miniaudio code path are
  covered everywhere by unit tests on the null backend.
* Integration tests on Linux CI use Mesa's software renderer (llvmpipe) under Xvfb without a
  window manager, so fullscreen and swap control are not exercised there (the EngineDemo
  self-test covers them on real desktops).

**Windows**
* A window's pixel format can be set only once. Re-creating an OpenGL surface on the same window
  re-applies the same format, which works with the tested NVIDIA driver (`LifecycleTests`); a
  request for a *different* format on the same window would fail.
* Windows 7/8 support is untested (no machine available). DPI handling falls back to system DPI
  awareness before Windows 8.1 and treats all monitors alike.
* While the window is dragged, the modal loop is kept rendering with a `USER_TIMER_MINIMUM` timer,
  which runs at roughly 60–100 Hz.
* WGL extension entry points are loaded from a bootstrap context and reused for the real context.
  This is standard practice but assumes both use the same ICD (true for a single GPU per
  process).

**macOS**
* NSOpenGL is deprecated (since 10.14) and OpenGL tops out at 4.1. It still works on current
  macOS, including Apple Silicon through Apple's Metal-based GL implementation. A Metal backend is
  the long-term path (see [Graphics.md](Graphics.md)).
* macOS 10.13 runtime is untested (no machine available). The x86_64 build declares 10.13 as
  its minimum and every engine and third-party source is compiled with availability errors
  against 10.13; the x86_64 build was run under Rosetta on a current macOS. arm64 binaries
  require macOS 11 by definition.
* A fully occluded window (e.g. a locked screen or a covered window) suspends the application.
  Unattended smoke runs continue while occluded. They still require a usable graphics context.
  During the native fullscreen animation the window is briefly reported as occluded, so the
  application pauses for about half a second while AppKit animates its own snapshot.
* With `OBJC_DEBUG_MISSING_POOLS=YES`, a fixed number of objects (about 500, independent of run
  time) is still reported at start-up. They are autoreleased on AppKit's and OpenGL's own worker
  threads, not on the engine's main thread, and are outside the engine's control.

**Linux**
* X protocol errors are logged and execution continues. Losing the X server connection (an Xlib
  I/O error) still terminates the process, as Xlib requires.
* X11 only. On Wayland desktops it runs through Xwayland. A native Wayland backend is planned
  (see [Platform.md](Platform.md#adding-a-wayland-backend)).
* Fullscreen needs an EWMH window manager. Without one (bare Xvfb) it is unavailable and logged.
* HiDPI on X11 is not scaled: logical size equals pixel size.
* Key-to-`Key` mapping relies on XKB key names; exotic keyboard geometries fall back to keysyms
  of the first group/level.

## Development Kit

[Playtesting](../DevKit/Playtesting.md) runs one game per DevKit instance. Builds read
a live asset tree. Stop the player before rebuilding, and avoid concurrent external
edits during compilation. Cache and inventory checks can take time on large projects.
[Export](../DevKit/Export.md) produces release directories. Signing, installers and notarization remain manual. See the [DevKit checklist](../DevKit/Testing.md)
for coverage and the [rendering notes](../DevKit/EmbeddedRendering.md) for X11 and graphics requirements.

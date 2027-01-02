# Architecture overview

## Goals

A small, native, testable engine core built from one source tree on Windows, macOS and Linux.

**Milestones 1 and 1.5** provided:
* one window with an OpenGL 3.3 core context;
* keyboard and mouse input, accurate frame timing and logging;
* a main loop with a clean lifecycle;
* CI, a file system layer and asset loading.

**Milestone 2** adds a real 2D renderer:
* textures with a texture cache, a camera and sprite batching with strict ordering;
* render targets and text with glyph atlases;
* audio playback;
* an interactive demo scene that uses all of them.

**Milestone 3** adds scripting ([Scripting/README.md](../Scripting/README.md)):
* a statically typed, Python-inspired script language with a standalone compiler (lexer, parser,
  type checker, IR, optimizer);
* a platform-independent, validated bytecode format;
* a register VM with native function registration;
* cooperative coroutines (wait, yield, instruction budgets) driven by the game loop.

**Room resources** ([Rooms.md](Rooms.md)) start the adventure layer:
* a versioned JSON room format (size, scriptable scenery layers, interactive objects, scale map,
  walkable areas, regions, optional compiled script), parsed and validated without a window;
* matching of the room script's `object` declarations against the room's objects;
* `RoomInstance`: live objects with their own handles and state, sharing the immutable resource
  and program.
* one composition for drawing and picking: depth (ground y, fixed depths, depth lines),
  per-entity projection (parallax, zoom factors) and appearance (opacity, tint, rotation,
  flipping), demonstrated by ActorDemo's street.

**The adventure API** ([Adventure.md](Adventure.md)) lets scripts drive the game: actors, room
objects, walking, animation and the camera (following with smoothing and a screen-space dead
zone, and eased camera movement and zoom). It is one native interface, which the compiler reads
and `AdventureContext` binds. Waiting for walks and animations goes through completion tokens,
so the VM stays free of adventure concepts. [Global input handlers](Adventure.md#global-input-handlers)
receive drained native events in room coordinates and can query the live entity under the mouse.
Scripts can invoke [entity events](Adventure.md#dynamic-entity-events) through the same scheduler,
with target ownership and linked completion. [Approaches](Adventure.md#approaching-an-entity)
retarget the movement controller as the destination changes. [Combined interactions](Adventure.md#combined-interactions)
let scripts replace an actor's pending approach and dispatch the selected event at arrival.

**Game-wide scripting** ([Adventure.md](Adventure.md#game-sessions-adventureruntime),
[Language.md](../Scripting/Language.md)) makes the scripts of a game one program:
* global variables, functions and enums declared in any file, used in every other file without
  imports; `room:`, `actor:` and `object` behaviours with private instance variables;
* project-wide compilation of a game's scripts into one linked, validated program, found
  through a minimal game resource (`schuimmc --game`);
* `AdventureRuntime`, the game session: the program, the global variables, the active room and
  who owns which coroutines;
* `GameSession`, a reusable host that starts, draws, restarts and quits a game.

Later milestones (adventure systems, editor) build on the interfaces described here, never on
native APIs.

Typed arrays and overloaded and variadic native calls are implemented in the standalone
scripting libraries. [Language.md](../Scripting/Language.md)

The game session owns one persistent instance per item resource and one ordered inventory
of references to those items. Placed items join the interface draw and picking order and
can supply cursor artwork. [Inventory and item behaviours](Adventure.md#inventory-and-item-behaviours)

The session owns interface scenes with their own scripts, objects, screen-space origins,
visibility and drawing layers: persistent ones for the whole session, temporary ones until the
next room change. They render between the room and cursor. Unified input picks in reverse draw
order and captures button targets when the native transition arrives.
[Interface lifecycle](Adventure.md#interface-lifecycle)

## Project structure

| Directory | Library target | Contents |
|---|---|---|
| `Source/Core/Common` | `schuimm_core` | `Error`/`Result`/`Status`, assertions, geometry, `Transform2D`, string helpers |
| `Source/Core/Image` | `schuimm_core` | `Image`, `PixelFormat`: CPU-side pixel data, no graphics API |
| `Source/Core/Audio` | `schuimm_core` | `SoundData`: CPU-side PCM samples, no audio API |
| `Source/Core/Text` | `schuimm_core` | UTF-8 decoding and encoding, colour codes, text block layout (`TextBlock`, [Text.md](Text.md)) |
| `Source/Core/Logging` | `schuimm_core` | `Logger`, `LogSink`, `ConsoleSink`, `FileSink` |
| `Source/Core/Timing` | `schuimm_core` | `Clock`, `FrameStatistics` |
| `Source/Core/Input` | `schuimm_core` | `Key`, `MouseButton`, `ButtonState`, `InputState` |
| `Source/Platform/Interface` | `schuimm_platform_interface` (headers) | `Platform`, `Window`, `WindowEvent`, `OpenGLSurface` |
| `Source/Platform/FileSystem` | `schuimm_filesystem` | UTF-8 path manipulation and file operations (POSIX or Win32) |
| `Source/Resource` | `schuimm_resource` | `AssetPath`, `AssetLocator`, `ResourceId`, `ResourceCache`; PNG, WAV and font loading ([Resources.md](Resources.md)) |
| `Source/Graphics/Interface`, `Source/Graphics/Common` | `schuimm_graphics` | `GraphicsDevice`, `Renderer2D`, `Texture`, `RenderTarget`, `Sprite`; `Camera2D`, `SpriteBatcher`, `TextLayout` ([Graphics.md](Graphics.md)) |
| `Source/GraphicsResources` | `schuimm_graphics_resources` | `TextureCache`, `Font`, `GlyphMetricsCache`, `drawTextBlock`: assets → GPU resources through `Renderer2D` ([Text.md](Text.md)) |
| `Source/Audio` | `schuimm_audio` | `AudioDevice`, `Sound`, `Mixer`: playback without an audio API ([Audio.md](Audio.md)) |
| `Source/Audio/Miniaudio` | `schuimm_audio_miniaudio` | audio output through miniaudio |
| `Source/Script/Bytecode` | `schuimm_script_bytecode` | bytecode `Module`, opcodes, shared arithmetic semantics, reader/validator, writer, disassembler ([Bytecode.md](../Scripting/Bytecode.md)) |
| `Source/Script/Compiler` | `schuimm_script_compiler` | lexer, parser, type checker, IR, optimizer, code generator ([Compiler.md](../Scripting/Compiler.md)); tools and tests only |
| `Source/Script/Runtime` | `schuimm_script_runtime` | `Value`, `Program`, `NativeRegistry`, VM, `ScriptScheduler`, `ScriptHost` ([Runtime.md](../Scripting/Runtime.md)) |
| `Source/Resource/Json` | `schuimm_resource_json` (internal) | shared JSON decoding helpers for the engine's resource formats ([Resources.md](Resources.md#json-resource-formats-resourcejson)) |
| `Source/Animation` | `schuimm_animation` | `SpriteDefinition`, `SpriteSheet` (JSON, [Sprites.md](Sprites.md)), `AnimationResource` (JSON), `AnimationPlayer`, animation time in flicks (`AnimationTime.h`) ([Animation.md](Animation.md)); `Rig`, `KeyframeClip` (JSON), `Pose` evaluation ([Rigs.md](Rigs.md)) |
| `Source/Navigation` | `schuimm_navigation` | polygon validation, walkable queries, A* paths ([Navigation.md](Navigation.md)) |
| `Source/Room` | `schuimm_room` | `RoomResource`, room resource loader (JSON), `RoomLibrary`, `RoomInstance`; `ActorResource`, `ActorLibrary`, `ActorInstance` ([Rooms.md](Rooms.md), [Actors.md](Actors.md)) |
| `Source/Adventure` | `schuimm_adventure_api`, `schuimm_adventure` | the adventure native interface (declarations only), `AdventureContext`, the game fonts, text objects and speech, session snapshots and save files ([Adventure.md](Adventure.md), [Speech.md](Speech.md), [Snapshots.md](Snapshots.md), [SaveFiles.md](SaveFiles.md)) |
| `Source/RoomGraphics` | `schuimm_room_graphics` | `RoomTextures`, `drawRoom`: a room's actors → textures and sprites through `Renderer2D` |
| `Source/Core/Application` | `schuimm_application` | `Application`, `ApplicationListener`, lifecycle |
| `Source/Platform/<OS>` | `schuimm_platform` | exactly one native backend, chosen at configure time |
| `Source/Graphics/OpenGL` | `schuimm_graphics_opengl` | OpenGL 3.3 core `GraphicsDevice`, batched `Renderer2D`, render targets |
| `Applications/EngineDemo` | `EngineDemo` | composition root, demo scene and assets, demo scripts, self-test |
| `Applications/ActorDemo` | `ActorDemo` | script-authored point-and-click controls, persistent interfaces, inventory and item cursors, with actor animation and room lifetime |
| `Applications/ScriptCompiler` | `schuimmc` | command-line script compiler with debug dumps |
| `Applications/GamePlayer` | `schuimm_game_player` (library) | the launcher of an exported game: runs one game file, no debugging tools ([Releasing.md](Releasing.md)); `schuimm_export_game` (`cmake/SchuimmExport.cmake`) builds a branded executable from it. [DevKit exports](../DevKit/Export.md) use a precompiled ReleasePlayer linked to the same library |
| `Applications/ScriptRunner` | `schuimm-run` | headless bytecode runner (runtime only) |
| `ThirdParty` | `schuimm_zlib`, `schuimm_png`, `schuimm_freetype`, `schuimm_miniaudio`, `schuimm_json` | vendored libraries (the C libraries and the header-only nlohmann/json), each used privately by one engine library ([README](../../ThirdParty/README.md)) |

Two folders were added to the structure requested for the milestone:

* `Source/Core/Input`: input *state tracking* is platform-independent and unit-tested, so it
  lives in Core. The native backends only translate OS events into `KeyEvent`/`Mouse*Event`.
* `Tests/TestFramework`: a ~200-line harness, so the tests need no external dependency.

`Source/Core/Application` is built as its own target (`schuimm_application`) because it depends
on the platform, graphics and audio *interfaces*, which in turn depend on `schuimm_core`.

## Dependency graph

```text
   schuimm_script_compiler ──► schuimm_script_bytecode ◄── schuimm_script_runtime ◄── schuimm_application
                                         │                          (optional ScriptHost service)
                                         ▼
                           schuimm_core (Common, Image, Audio data, Text, Logging, Timing, Input)
            ▲                  ▲                   ▲                     ▲
 platform_interface     schuimm_graphics     schuimm_audio      schuimm_filesystem (POSIX | Win32)
   ▲       ▲              ▲      ▲    ▲          ▲     ▲                 ▲
   │       └─ schuimm_application ┘   │          │     │         schuimm_resource ──► libpng, zlib, FreeType
   │          (also ──► audio)        │          │     │                 ▲
   │                                  │          │     │                 │
   │         schuimm_graphics_opengl ─┤          │  audio_miniaudio      │
   │           (──► platform_interface)          │   (──► miniaudio)     │
   │                                  └── schuimm_graphics_resources ────┘
 schuimm_platform (Win32 | Cocoa | X11)
        ▲
        └──────── EngineDemo (links the concrete backends) ────────
```

* The resource layer depends neither on windowing, graphics nor audio.
* The script libraries depend on `schuimm_core` only. The compiler is used by the `schuimmc`
  tool, the game build (`schuimm_game_build`, on top of the compiler and the resource loaders)
  and the tests; the game links the runtime and loads its precompiled program.
* Compiled assets follow the same split. The game build's cache (`Adventure/CompiledAssets.h`,
  in `schuimm_game_build`) compiles every authored resource kind into binaries: keyframe clips,
  spritesheets, rigs, animation resources, rooms, interfaces, actors, items and the game
  definition, plus the runtime manifest. The runtime reads them with
  `Animation/KeyframeClipBinary.h`, `Animation/AnimationRecords.h`, `Room/SceneRecords.h`,
  `Room/ActorRecords.h`, `Adventure/GameRecords.h`, `Adventure/RuntimeManifest.h`,
  `Room/CompiledResources.h` and `Adventure/GameResourceSources.h` and never links the build. The container and the record codec
  (`Resource/CompiledResource.h`, `Resource/RecordIO.h`) sit in the resource layer, each format
  in the layer of its resource; none depends on scripts or the compiler.
* `schuimm_adventure` holds the adventure API, the game session (`AdventureRuntime`) and its
  host (`GameSession`).
  It uses the renderer and window interfaces for software cursors, with the same texture cache
  and viewport as the game.
* `schuimm_navigation` depends on `schuimm_core` only. `schuimm_animation` depends on
  `schuimm_resource` only. `schuimm_room` depends on `schuimm_resource`, `schuimm_animation`,
  `schuimm_navigation` and `schuimm_script_runtime`, but not on the compiler,
  graphics or audio. Rooms, actors and animations are parsed, validated and played headlessly:
  image headers establish sprite sizes. Room loading decodes the pixel data needed to prepare
  compact, GPU-independent alpha masks for picking.
* `schuimm_room_graphics` (room + graphics resources) is the one place where rooms meet the
  renderer. It turns a room's actor images into textures through `TextureCache` and its draw list
  into sprites.
* The graphics and audio layers do not depend on the resource layer or on each other. They meet
  the resource layer only in Core's data types (`Image`, `SoundData`), and in
  `schuimm_graphics_resources`, the one bridge that turns image and font assets into GPU
  resources.

Rules enforced by this layout:

* Win32, Cocoa, X11, GLX and WGL headers are only included in `Source/Platform/<OS>`.
  Objective-C appears only in `.mm` files and backend-internal headers.
* OpenGL is only called in `Source/Graphics/OpenGL`. The OpenGL backend reaches the window system
  exclusively through the abstract `OpenGLSurface`.
* POSIX and Win32 file APIs are only called in `Source/Platform/FileSystem/{Posix,Windows}`.
* Each third-party library is included by exactly one engine file: `png.h` by
  `Source/Resource/Image/PngDecoder.cpp`, FreeType by `Source/Resource/Font/FontFace.cpp`,
  `miniaudio.h` by `Source/Audio/Miniaudio/MiniaudioAudioDevice.cpp`, nlohmann/json by
  `Source/Resource/Json/JsonDecoder.h`. Resource loader implementations can include the decoder
  directly or through private helpers such as `Room/HitAreaLoader.h`. Public headers keep JSON
  types out of their interfaces. Room tests also use nlohmann/json to build test documents.
* `Application` and all game code see interfaces only. The single place that names concrete
  backends is the composition root (`Applications/EngineDemo/main.cpp`).

## Design principles

* **Designers first.** SCHUIMM is for adventure game designers, many with little programming
  experience. Prefer language features and engine APIs that let them say what they mean
  directly, with minimal programming knowledge and boilerplate; add abstractions only when they
  solve a demonstrated problem. So the scripts of a game are one program without imports,
  exports or module declarations; a variable's place (a function, a behaviour, the top level)
  decides its lifetime; there are no classes, inheritance or member access; execution is
  sequential unless a script spawns; and the engine, not the script, decides what persists.
* **Dependency injection, no singletons.** `Logger`, `Platform`, `Window`, `GraphicsDevice`
  and `AudioDevice` are created in `main` and passed by reference. The `Clock` takes its time source as a function,
  which makes it deterministic in tests. The only process-wide state lives where the OS forces it
  (AppKit's `NSApp` and the per-frame autorelease pool, Win32 window class registration, the Xlib
  error handlers) and is confined to the backend. There is no global asset root or resource
  manager: `AssetLocator` and `ResourceCache` are created by the application and passed on.
* **Interfaces only where a second implementation exists or is planned.** `Platform`, `Window`,
  `OpenGLSurface`, `GraphicsDevice`, `Renderer2D`, `Texture`, `RenderTarget`, `GlyphSource`,
  `AudioBackend` and `LogSink` each have native and test/alternative implementations.
  Everything else is a concrete class (e.g. `AudioDevice`, `Camera2D`, `TextureCache`).
* **Events are queued, not called back.** Native callbacks only append to a per-window
  `WindowEventQueue`; the Application consumes events after `pollEvents()` returns. Engine code
  therefore never runs inside an OS callback, except for the explicit live-resize refresh
  (see [Lifecycle.md](Lifecycle.md)).

## Error handling

Fallible operations return `Result<T>` (`std::expected<T, Error>`) or `Status`
(`std::expected<void, Error>`). `Error` carries an `ErrorCode` category and a human-readable
message (for example the shader compile log or the WGL failure reason). Engine code does not
throw. Exceptions only appear in the test harness (`REQUIRE`).

Programming errors (violated invariants) use `SCHUIMM_ASSERT` (Debug builds) or `SCHUIMM_VERIFY`
(always on), which print the location and abort.

## Resource ownership

* Every owner is a `std::unique_ptr` or an RAII value; there are no owning raw pointers.
  Shared ownership is deliberate and limited to immutable resources: `ResourceCache` entries,
  `TextureCache` textures and audio `Sound`s are `std::shared_ptr<const T>`, so unloading never
  invalidates a user (see [Resources.md](Resources.md#loading-ownership-and-lifetime-resourcecachet)).
* OpenGL object names are wrapped in move-only `gl::Handle<Traits>` objects (buffers, vertex arrays,
  textures, framebuffers, shaders, programs).
* Objective-C objects are held by ARC-managed strong references inside the backend classes.
  Delegates and views get a non-owning back pointer that is cleared (`detach`) before the C++
  object dies, so late AppKit callbacks cannot reach a destroyed object.
* Destruction order is explicit and checked:

  | Must be destroyed first | …before | Enforced by |
  |---|---|---|
  | `Texture`, `RenderTarget`, `Font`, `TextureCache` | `GraphicsDevice` (renderer) | live texture/target counters, `SCHUIMM_VERIFY` |
  | `AudioDevice` | `Platform` | declaration order in `main` (sounds may outlive the device) |
  | `GraphicsDevice` (owns the `OpenGLSurface`) | `Window` | `hasSurface_` flag, `SCHUIMM_VERIFY` |
  | `Window` | `Platform` | declaration order in `main` |

  The graphics device makes its context current before deleting GL objects, and the surface
  releases the context (`wglDeleteContext`, `glXDestroyContext`, `clearDrawable`) before the window
  is destroyed. `main` tears everything down in reverse creation order and logs "Clean shutdown".

## Threading

Engine code runs on the main thread. Script coroutines are not threads: they run cooperatively
on the main thread inside `ScriptHost::update`. Window creation, event processing, resource loading and
every OpenGL call happen there, and the main thread also owns the GL context (made current once
at creation and again before teardown).

The exception is audio. The audio backend runs its own real-time thread, which only executes
the mixer. It communicates with the main thread through fixed per-voice atomic state (no queue
that could overflow), never through locks (see [Audio.md](Audio.md#threading-model)). `Logger` is thread-safe.

## Portability constraints worth knowing

* **macOS 10.13 deployment target:**
  * libc++ on 10.13 lacks `std::format`, `std::print` and `std::filesystem` (10.15), aligned
    `new` (10.14) and `atomic::wait` (11). The code uses `concat()`/`formatFixed()`
    (streams/`snprintf`) and its own file system layer (`Source/Platform/FileSystem`, POSIX and
    Win32 underneath; see
    [Platform.md](Platform.md#file-system-sourceplatformfilesystem-target-schuimm_filesystem)).
    `std::filesystem` is not used anywhere.
  * Clang rejects any newer libc++ symbol at compile time. Every engine target and every vendored
    library is compiled with `-Werror=unguarded-availability-new`, so a call to a system API
    newer than 10.13 (e.g. in CoreAudio) is a build error.
  * Note that 10.13 applies to the x86_64 slice: Apple Silicon (arm64) binaries always get a
    minimum of macOS 11, which is what the linker records for them.
  * The run time on a real 10.13 machine is untested (see
    [KnownLimitations.md](KnownLimitations.md)).
* **Paths** are UTF-8 strings with `/` separators throughout the engine. They are converted to
  UTF-16 and `\` only inside the Win32 file system implementation.
* **Script runtime and compiler on 10.13:** no `std::filesystem`, `std::format` or floating-point
  `std::to_chars`/`from_chars` (macOS 13.3); float text uses streams with the classic locale.
  Besides the arm64 CI builds, an x86_64 build with deployment target 10.13 (where the
  availability errors check against 10.13 rather than 11) builds cleanly and its unit tests pass
  under Rosetta; see [KnownLimitations.md](KnownLimitations.md).
* **Windows 7 target:** `_WIN32_WINNT=0x0601`. Newer APIs (`SetProcessDpiAwarenessContext`,
  `GetDpiForWindow`, `SetProcessDpiAwareness`) are resolved at run time with fallbacks.
* **Units:** window sizes and mouse positions are *logical* units (points on macOS, 96-DPI units
  on Windows, pixels on X11); framebuffer sizes are always physical pixels.

## Development Kit

The [DevKit](../DevKit/Architecture.md) is a separate wxWidgets application. Its headless
Editor Core reuses the resource and filesystem libraries. The [embedded preview](../DevKit/EmbeddedRendering.md)
hosts the engine renderer inside a wx-owned surface. [Visual authoring](../DevKit/VisualAuthoring.md) uses that boundary to edit rooms and interfaces directly in their shared resource documents and compose temporary previews. The [build controller](../DevKit/Playtesting.md)
launches the bundled host compiler and development player as separate processes.
Both tools and the game runtime build independently of wxWidgets.

### Visual resource authoring

[Milestone 7](../DevKit/VisualAuthoring.md) uses the same documents for rooms, interfaces, reusable actors, inventory items and game media declarations. The player consumes ordinary saved assets. Preview state remains in the DevKit. [Milestone 8](../DevKit/Milestone8.md) adds animation authoring, starting with the [spritesheet](../DevKit/Spritesheets.md), [sprite animation](../DevKit/Animations.md) and [rig](../DevKit/Rigs.md) editors.

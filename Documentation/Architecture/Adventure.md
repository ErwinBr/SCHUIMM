# Adventure scripting API

`Source/Adventure` connects scripts to the running game, including actors, room objects, inventory items, the camera and the
operations scripts wait for (walking, animation playback). It is the only place that knows those
mechanics. The VM, the compiler and the scheduler stay generic. They see natives, enums and
[completion tokens](../Scripting/Runtime.md#completion-tokens) only.

| Library | Depends on | Contents |
|---|---|---|
| `schuimm_adventure_api` | script bytecode | `adventureInterface()`: the declarations of every adventure function and of `enum Direction` |
| `schuimm_game_resource` | resource | `GameResource`: the game resource (`*.game.json`) |
| `schuimm_game_build` | compiler, room, game_resource, adventure_api | the game build: source discovery and project compilation (tools only) |
| `schuimm_adventure` | room, graphics interfaces, texture cache, window interface, script runtime, adventure_api, game_resource | `AdventureContext`: the implementations, entity resolution, operation tokens; `AdventureNatives` and `AdventureRuntime`: the game session |

## The interface and the build

The adventure API is a [native interface](../Scripting/Runtime.md#native-interfaces) named
`adventure`.
- **Compiler:** it reads the declarations (`schuimmc --interface adventure`, or
  `CompileOptions::interfaces`), so room scripts call `walk_to` or use `Direction.SOUTH` without
  declaring them.
- **Runtime:** `AdventureNatives::bind(registry)` binds the implementations to the same
  declarations (`AdventureContext::bind` for tests that drive a context directly).
- **Linking:** checks the signatures and the identity of `adventure.Direction`.

The compiler links only `schuimm_adventure_api`, which holds declarations and no engine code.

## AdventureContext

```cpp
adventure::AdventureContext adventure;
REQUIRE(adventure.bind(host.natives()));   // before loading room scripts
adventure.setActiveRoom(room.get());       // at most one active room
adventure.setCamera(&camera);
```

- **Active room.** There is at most one; `setActiveRoom(nullptr)` means none.
  - **Changing it** cancels every pending operation of the previous room with reason
    "destroyed", and makes the context the new room's event listener
    ([Rooms.md](Rooms.md#operation-events)).
  - **Destroying the active room** detaches it automatically: the room tells its listener first,
    and the context cancels the room's operations and forgets the room. Detaching explicitly
    first is still the clearer order.
  - There is no registry of actors or objects besides the room's own.
- **Camera.** `setCamera(camera)`: the camera natives fail without one.
- **Lifetime.**
  - Destroying the context detaches it from the room, so the room never reports to a dead
    listener.
  - A game binds through `AdventureNatives`, which gives the natives shared ownership of the
    context ([Game sessions](#game-sessions-adventureruntime)). Bound directly with
    `AdventureContext::bind`, the natives capture the context, which must then outlive every
    coroutine that can call them.
- **Headless.** No graphics device is involved; the tests run it without a window.

### Record, deliver, execute

The end of an operation goes through three separate steps:

| Step | When | What happens |
|---|---|---|
| **record** | the moment the walk or playback ends: arrival in `room.update`, `stop_walking` inside a native, a C++ `walkTo`, … | The room reports the event ([Rooms.md](Rooms.md#operation-events)), and the context records the outcome on that operation's token (`CompletionToken::recordCompleted` / `recordCancelled`). Nothing is notified and no script runs. |
| **deliver** | `adventure.publish()`, once per frame | The recorded outcomes are delivered (`CompletionToken::deliver`): waiting coroutines become Ready or are cancelled. |
| **execute** | the `ScriptHost` update that follows | Resumed coroutines continue. |

Because the outcome is recorded when it happens, it is never reconstructed from the entity's
later state. A walk that arrives and is followed by another walk before publish still resumes
its waiter, and the same holds for a finished playback followed by another playback.

### Update order

Once per frame, in the game's `onUpdate`, followed by the application's script update:

1. input and pending requests (and room changes: `enterRoom`, `leaveRoom`);
2. `room.update(dt)`: movement, then animation playback (outcomes are recorded here);
3. `adventure.publish()`: delivers the recorded outcomes (`AdventureRuntime::update` does 2 and 3);
4. `ScriptHost::update(dt)`, run by `Application` after `onUpdate`: resumed coroutines continue;
5. rendering, which only reads.

Consequences:
- A coroutine never resumes from inside movement or animation code.
- A walk that arrives in this frame's room update resumes its waiter in this frame's script
  update.
- A walk started by a script begins moving in the next room update.
- An operation that a script changes (`stop_walking`, a new `walk_to`, `stop_animation`) is
  recorded at once:
  - a later `wait(op)` in the same coroutine sees the outcome immediately;
  - coroutines that are already waiting are notified at the next `publish()`.

## Game sessions: AdventureRuntime

A running game is one **game session**: the scripts of the whole game compiled into one program
([Compiler.md](../Scripting/Compiler.md#project-compilation)), its global variables, persistent items and inventory, persistent interface scenes, and the room
the player is in. `AdventureRuntime` (`Adventure/AdventureRuntime.h`) owns it and fixes the order
in which its parts are created and destroyed.

```cpp
// Once, when the ScriptHost is created: the adventure API in its native registry.
auto natives = adventure::AdventureNatives::bind(host.natives()).value();

// A game session from the game resource (GameResource.h).
auto game = adventure::AdventureRuntime::create(host, natives, locator,
                                                AssetPath::parse("Kitchen.game.json").value(), &camera).value();
game->enterRoom(AssetPath::parse("Rooms/Kitchen/Kitchen.room.json").value());
game->dispatchRoom("init");          // the room's "room:" handlers
game->dispatchRoom("ready");
game->dispatchObject("oven", "use"); // an object's handler
game->dispatchActor("cook", "talk_to");
game->start("intro");                // a global function, owned by the session

// At startup, provide the window, texture cache and viewport settings.
game->attachCursorDisplay(window, textures, graphics.presentation());
// In ApplicationListener::onWindowEvent, forward each drained event.
game->collectInput(event);
// In onUpdate, ahead of the Application's ScriptHost update.
game->update(deltaSeconds);
// In onRender, after all other scene drawing.
game->drawCursor(renderer);
```

| Part | Owned by | Lives |
|---|---|---|
| `AdventureNatives` (natives and the `AdventureContext` they act on) | the game, created once per `ScriptHost` | as long as the natives are registered; the context is shared by the natives, so no native can reach a destroyed context |
| program (`script::Program`) | the runtime (and every coroutine running it) | one session |
| global variables (`GlobalState`) | the runtime | one session: initialised once, they survive every room change |
| `RoomLibrary` | the runtime | one session (cached resources) |
| the active `RoomInstance`, its objects and actors, their behaviour instances | the runtime | from `enterRoom` until the next `enterRoom` or `leaveRoom` |
| session coroutines (`start`) | the session's execution owner | until they end, or the session ends |

- **Natives without a session** fail with "no adventure game session is running". Only one
  session uses a binding at a time; a second `create` fails with `InvalidState`. A new runtime
  is a new game: every global starts again at its initial value.
- **enterRoom(room)** accepts only rooms of the game resource. It creates the new instance with
  every object and actor first (all or nothing: on failure the current room stays). Then it
  destroys the previous room and makes the new one active. Nothing is dispatched
  automatically.
- **Destroying a room** cancels its pending operations ("destroyed"), the coroutines it started
  (room and object handlers) and those of each of its actors, also when they are running a
  global function they called or spawned, and it expires the behaviour instances. The globals
  and the session's coroutines are untouched.
- **Destroying the runtime** cancels the session's coroutines, destroys the room and detaches
  from the natives. Suspended coroutines and pending walks are cleaned up safely.
- **References** to entities of a destroyed room stay invalid: a global holding an old actor
  reference does not refer to the new actor with the same placement id (handles are never
  reused).
- Rooms are entered and left, and the runtime is destroyed, **between frames only**, never while
  the `ScriptHost` updates (checked in every build).

### Coroutine ownership

Who started a coroutine decides who owns it, not the file of the function it runs:

| Started by | Owner | Cancelled when |
|---|---|---|
| `dispatchRoom`, `dispatchObject`, `RoomInstance::start` | the room instance | the room is destroyed |
| `dispatchActor` | that actor | its room is destroyed |
| `AdventureRuntime::start`, `start_game()`, item handlers | the session | the session ends |
| interface and interface object handlers | that interface scene | the scene is unloaded or destroyed (a temporary scene at the next room change) |

A spawned coroutine has its spawner's owner. A room handler that spawns the global function
`delayed_reward()` gives the room a coroutine that ends with the room. The same function started
with `start()` survives room changes.

### Game startup

`AdventureRuntime::startGame()` starts the game: it runs the global function `start_game()`, if
the game has one, once per session, as a session coroutine. It may suspend, play audio, show
interfaces and speech, and enter rooms; a game does not need a starting room. A game without
`start_game()` is valid (`startGame()` returns false). `create()` never calls it, so hosts call it
after configuring the viewport, and tests can build a runtime without it.

```python
func start_game():
	set_cursor("default")
	play_music("menu_music")
```

`start_game()` and the room and interface lifecycle handlers (`init`, `ready`, `exit`) take no
arguments and return nothing; the game build reports any other signature.

### Quitting and restarting

| Function | Category | Notes |
|---|---|---|
| `quit_game()` | suspending | asks the host to end the game; the caller does not continue |
| `restart_game()` | suspending | asks the host to start the game again from the beginning; the caller does not continue |

```python
object quit_button:
	func click():
		quit_game()
```

Both record a request (`AdventureRuntime::sessionRequest()`), which the host carries out between
script updates; quitting wins over restarting when both are asked for. The caller ends at the
next publish, so nothing after the call runs; other coroutines run until the host acts. Both
suspend, so a synchronous `init()` or `exit()` cannot call them.

A **restart** is a new game: the old runtime is destroyed (every coroutine, the room, the
interfaces, speech, sounds, music and fades end) and a new one is created and started (the
persistent interfaces' `init()`, then `start_game()`). Global variables, items, the inventory and
every reference start again; references from the old game do not resolve in the new one. Only
the player's preferences are kept: the audio bus volumes (`set_volume`) and the speech settings
(speed, automatic advance, text and voice), `AdventureRuntime::preferences()`.

### Game sessions and the host

`GameSession` (`Adventure/GameSession.h`) is a reusable host for one game. Applications create
it with their script host, the bound natives, the asset locator, the game resource and,
optionally, the texture and image caches, the audio device and the window; it creates the
runtime and starts the game, and owns the camera and the active room's textures.

```cpp
auto session = adventure::GameSession::create({.host = app.scripts(), .natives = &natives, .assets = &assets,
    .game = AssetPath::parse("MyGame.game.json").value(), .images = &images, .textures = &textures,
    .audio = app.audio(), .window = &app.window(), .presentation = app.graphics().presentation()}).value();
// onWindowEvent:  session->collectInput(event);
// onUpdate:       session->update(dt); if (session->quitRequested()) app.requestQuit();
// onRender:       session->draw(renderer);  (or serviceCaptures, drawRoom, then the host's
//                 own room-space drawing, then drawOverlay)
// onShutdown:     the session goes before the textures and the graphics device.
```

* **The screen:** the host creates the graphics device before the session, with the game's
  virtual resolution (`"resolution"`, default 640 × 360) and nearest-pixel scaling for a
  `"pixel_perfect"` game. `readGameDefinition(root, game, compiled)`
  (`Adventure/GameResourceSources.h`) reads the definition for that first, from its JSON or its
  compiled record, without resolving anything. ActorDemo and the game player both do so.
* **Releases:** the game player (`Applications/GamePlayer`) is the host of an exported game: one
  game file, no debugging tools. See [Releasing.md](Releasing.md).
* `update()` runs at the safe boundary (before the ScriptHost update): a quit, restart, load or
  save request first (in that order, [SaveFiles.md](SaveFiles.md), "Saving and loading during
  play"), then `AdventureRuntime::update`.
* **Saves** go to `GameSessionEnvironment::saveDirectory`, or by default to
  `<user data>/<game id>/Saves` (`saves()`); `discardElapsedTime(duration)` hands the host the
  time each save operation took (a save, a load, an immediate save native), to take off the next
  frame. Between frames the host can save and load itself with `writeSave(id, name)`
  and `loadSave(id)` ([SaveFiles.md](SaveFiles.md), "Saves made by the host").
* **Draw order:** the room through the camera, the room fade, the interfaces, speech, the cursor.
  Room textures are prepared when the room changes; `releaseGraphics()` lets go of everything
  that belongs to the graphics device (the capture target included).
* **Thumbnails:** `serviceCaptures()` carries out waiting `capture_thumbnail()` requests before
  the frame is drawn ([Thumbnails](#thumbnails)), and draws the thumbnail of a waiting save. `draw()` calls it; a host that draws the game
  itself calls it first.
* **Restart** keeps the window, renderer, audio device and resource caches; `restart()` lets a
  host restart the game itself (after a failure, for instance).
* **A lifecycle failure** (`AdventureRuntime::failure`) is logged once; the game stops advancing
  and `failure()` reports it.
* **Content fingerprints:** `create()` hashes every file the game references once
  (`manifest()`, `snapshotCompatibility()`), for session snapshots ([Snapshots.md](Snapshots.md)).
  A missing or broken referenced resource fails the creation.
* **Session snapshots:** `captureSnapshot()`, `validateSnapshot()` and `restoreSnapshot()`
  copy the whole game into memory and rebuild it later, between frames, without running
  lifecycle handlers; the player's preferences stay ([Snapshots.md](Snapshots.md), "The
  session API").

### Room transitions

Scripts change rooms with `change_room`; the engine carries the transition out. A host only
calls `update()` (and `startGame()` once); it never enters rooms itself.

| Function | Category | Notes |
|---|---|---|
| `change_room(target: room)` | suspending | leaves the current room and enters `target`; returns when the transition has completed |
| `change_room(target: room, entry: string)` | suspending | the same, with the id of an object of `target` as its entry point |
| `change_room(target, effect: Transition)`, `change_room(target, effect, duration: float)`, `change_room(target, effect, duration, color: string)` | suspending | with this effect (`Transition.IMMEDIATE` or `Transition.FADE`), fade duration (seconds per fade, ≥ 0) and colour (`"#RRGGBB"`); also after an entry: `change_room(target, entry, effect[, duration[, color]])` |
| `get_entry_point() -> object` | immediate | the object the current room was entered by, or `None` |

```python
object kitchen_door:
	func use():
		change_room(kitchen, "garden_door")

room:
	func init():
		place_at_entry(hero)   # a designer-written function, see below
```

**The sequence.** An accepted transition goes through these steps, all between script updates
(`AdventureRuntime::update`, never inside the scheduler):

1. **Preparation**, inside the `change_room` call: the destination room's resources are loaded
   and checked, and the entry object must exist in it. An error goes back to the caller and
   nothing has changed.
2. **Exit:** the departing room's `exit()` runs as an ordinary room coroutine. It may suspend
   (walk to the door, play an animation): the room stays fully alive meanwhile, and the next step
   waits until `exit()` ends. Whatever it started without waiting goes on.
3. **Swap:** the departing room is destroyed, which cancels everything it owns (its room,
   object and actor coroutines, walks, animations, interactions, speech and sounds). Then the
   destination is created from its authored defaults, made current (`get_current_room()`,
   `get_previous_room()`), and its entry object set. There is never more than one live room;
   for a moment there is none.
4. **Init:** the new room's `init()` runs synchronously ([Runtime.md](../Scripting/Runtime.md#synchronous-invocations)):
   it must not suspend, but it may spawn work and change anything immediately. It runs before
   anything of the room is drawn or picked.
5. **Completion:** the transition is over; `ready()` is scheduled (a room coroutine that may
   suspend and may change rooms again); then the caller of `change_room` resumes, if it still
   exists.

Missing handlers are skipped. Changing to the current room is a real transition: the room is
destroyed and created again, with fresh room variables. A transition from no room (the first one)
has no exit.

**Effects.** A transition is immediate or fades: `Transition.FADE` covers the room with a colour
before the swap (after `exit()`) and reveals the new room after `init()`, each fade lasting the
duration. Omitted options come from the game's `"transition"` settings
([ResourceFormats.md](ResourceFormats.md#the-game-resource)); without them transitions are
immediate, fades last 0.5 s and are black. The effect covers the room only: interfaces, speech,
narration and the cursor stay visible, and nothing of the audio changes. While the room fades
out it keeps living: walks, animations, speech and coroutines started by `exit()` go on.

**One at a time.** While a transition is in progress (`is_transitioning()`), further
`change_room` calls are ignored with a warning and return at once: the first accepted request
wins. There is no queue and no replacement.

**Ownership.** The transition belongs to the session, not to its caller: cancelling the caller
does not stop it. A caller owned by the departing room (a room or object handler, an actor's
handler, or anything they spawned) is cancelled when its room is destroyed and does not
continue after `change_room`. A session coroutine (a global function started by the host,
`start_game()`, items and interfaces) continues in the new room.

**Input** goes on during transitions: input handlers are called, nothing is locked and the
cursor stays. Room picking finds the departing room's entities while it fades out and the new
room's once it is created (after its `init()`); in between there is no room to pick. A game that
wants to ignore clicks meanwhile checks `is_transitioning()` itself:

```python
func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	if is_transitioning():
		return
```

**Rules.** `init()` and `exit()` cannot change rooms (also not through a function they call):
that is a runtime error, which fails the handler. `ready()` can.

**Entry points.** Any object of the destination room can be its entry point: a door, a rug, an
invisible area. Nothing is moved: the room's `init()` places whom it likes, for instance with
the object's interaction position and direction ([Interaction positions and directions](#interaction-positions-and-directions)):

```python
func place_at_entry(character: actor):
	var entrance: object = get_entry_point()
	if entrance == None:
		return
	if has_interaction_position(entrance):
		set_position(character, get_interaction_position(entrance))
	else:
		set_position(character, get_position(entrance))
	if has_interaction_direction(entrance):
		set_direction(character, get_interaction_direction(entrance))
```

A literal entry id that the destination room does not have is a build error when the room is
named directly (`change_room(kitchen, "back_door")`).

**Fatal lifecycle errors.** A failing `start_game()`, room `init()`, `ready()` or `exit()`, or
interface `init()` or `exit()`, stops the game session, and nothing of the game runs or plays any
more. The transition is abandoned, the coroutines of every owner end (the session's, which include
the items' handlers; every interface's; the room's), pending unloads and fades are cancelled, the
room is destroyed, and speech, sounds and music stop at once. `AdventureRuntime::failure()`
describes what failed (the handler, the room and the script error). The failed runtime stays for
inspection, with its interfaces and inventory, but `update()` does nothing and `start()`,
`startGame()`, `dispatchItem()` and `load_interface` refuse. The host reports the failure, and
`GameSession::restart()` starts a fresh game. Each handler's
outcome is watched through a completion token, so a `start_game()` or `ready()` that fails after
it suspended is caught as surely as one that fails at once.

**Lower level.** `enterRoom()` and `dispatchRoom()` remain for hosts and tests that drive rooms
themselves; they dispatch no handler automatically. `enterRoom()` is transactional: it builds the
new room before it destroys the old one, so a failing room leaves the previous one in place, and
for a moment two room instances exist. `change_room` instead guarantees at most one live room.
Session snapshots restore a room their own way, without handlers ([Snapshots.md](Snapshots.md)).

### Room fades

`fade_out()` covers the room with a colour; `fade_in()` reveals it again. Both wait until the fade
is done, so they read like a script:

```python
func flashback():
	fade_out(1.0)
	wait(0.5)
	fade_in(1.0, "#FFFFFF")
```

| Function | Category | Notes |
|---|---|---|
| `fade_out()`, `fade_out(duration: float)`, `fade_out(duration, color: string)` | suspending | covers the room; omitted values: the game's `"transition"` duration and colour |
| `fade_in()`, `fade_in(duration: float)`, `fade_in(duration, color: string)` | suspending | reveals the room (from the given colour) |

* **What fades:** the room presentation only (scenery layers, objects, actors), as a colour
  over the virtual screen. Interfaces, inventory items in them, speech, narration and the cursor
  are never covered. The camera does not move it. Fading changes no visibility, interactivity,
  animation, walking or audio: a covered room goes on living. It also works without a room.
* **One fade state.** `fade_in`/`fade_out` and fading transitions share one fade: a transition
  starts from wherever the fade is (`fade_out(1.0)` then `change_room(kitchen)` swaps without
  uncovering the old room first), and an immediate transition keeps a fade the game made itself
  (`fade_out(1.0)`, `change_room(kitchen, Transition.IMMEDIATE)`, `fade_in(1.0)`).
* **The last request wins.** A new fade replaces the one in progress from where it is; its
  duration is the time for the rest of the way (linear). The replaced fade's caller is cancelled.
  A fade already at its end completes at once, and a duration of 0 is immediate.
* **During a transition** the coordinator owns the fade: a fade in progress when a fading
  transition starts is taken over (its caller cancelled, its progress kept), and
  `fade_in`/`fade_out` calls are ignored with a warning (they return at once). A fade can never
  keep a transition from completing.
* Durations (of `change_room`, `fade_in` and `fade_out`, rooms and interfaces alike) must be
  between 0 and 3600 seconds, the same limit as the game resource's `transition.duration`.
  Colours are `"#RRGGBB"` or `"#RRGGBBAA"`. A **transition colour must be opaque** (`"#RRGGBB"`
  or alpha `FF`), in `change_room` and in the game resource, so a fully faded transition always
  hides the room swap. An independent `fade_out("#00000080")` may be translucent: it dims the room
  and never fully covers it. Anything else is an error.

Hosts draw it with `AdventureRuntime::drawRoomFade(renderer)`, after the room and before the
interfaces, speech and cursor.

### The game build

The build compiles a game's scripts with `schuimmc --game Game.game.json --assets DIR -o
Game.schb` (`Adventure/GameBuild.h`):
- the global scripts of the game resource;
- the script of each listed room;
- the script of each actor resource its placements use;
- the scripts of declared items and interfaces. Each source participates once and has one role.

Discovery also collects the **authored identities**: every actor placement, room object,
interface, interface object and item id. Each becomes an
[authored identifier](../Scripting/Language.md#38-authored-identifiers) of the scripts, an
external symbol of the program (`GameSources::identities`, `CompileOptions::externals`). Two
entities with the same id fail the build before compiling, naming both:

```text
ActorDemo.game.json: item 'lamp' (Items/Lamp.item.json) has the same id as actor 'lamp' (Rooms/Courtyard.room.json): every entity needs its own id, because scripts name it directly
```

The exception is a recurring actor: placements with the same id and the same actor resource in
several rooms. A script declaration with the name of an identity (a global `var hero`) is a
compiler error at the declaration.

At run time the adventure layer resolves each identifier through a slot table per type, which it
refreshes when the active room changes and when the session's items and interfaces are created
(`Adventure/AuthoredIdentifiers.cpp`). Reading `cook` is a table lookup that returns the current
cook or `None`.

After compiling, the build checks how the resources and scripts fit together, so a designer
finds a mismatch before entering the room:
- every object a room script declares is an object of each room using the script; each mismatch
  is an error at the declaration, and all of them are reported in one run;
- every actor placement's initial animation and facing resolve in its actor resource;
- each item with an associated script has an `item:` declaration in that source;
- interface object declarations match the objects in each scene that uses the script. An optional interface `init` handler takes zero explicit arguments.

```text
Rooms/Courtyard/Courtyard.sch:98:8: error: Room 'courtyard' (Rooms/Courtyard.room.json) has no object 'fann'.
    object fann:
           ^^^^
    note: The room's objects are 'chest', 'window', 'fan'.
```

| Checked by | What |
|---|---|
| the script compiler | the language: syntax, names, types, roles of declarations |
| the resource loaders | each resource on its own |
| the game build | relationships between resources and scripts, unique authored ids |
| the runtime (`RoomLibrary`, `RoomInstance`) | the same relationships again, defensively, for what it loads |

The game build validates [conventional input handler signatures](#global-input-handlers).
The runtime also checks those signatures when loading a compiled game.

The build and the runtime share one implementation of the object check
(`room::undefinedScriptObjects`, `Room/RoomScript.h`). The build reads only resource files and
image headers: no textures, decoded images or navigation graphs.

ActorDemo does it at build time (`Applications/ActorDemo/CMakeLists.txt`). A future DevKit calls
`compileGame(locator, game)` the same way and gets the program and the diagnostics with their
files.

### Compiled resources

The [game build roadmap](GameBuildRoadmap.md) adds an opt-in compiled asset output. It covers
every authored resource kind: keyframe clips (`*.clip.json`, Phase 1), rooms (`*.room.json`)
and interfaces (`*.interface.json`, Phase 2, stage A), spritesheets (`*.sprites.json`), rigs
(`*.rig.json`) and sprite animation resources (`*.anim.json`, stage B), and actors
(`*.actor.json`), items (`*.item.json`) and the game definition (`*.game.json`, stage C):

```bash
schuimmc --game Game.game.json --assets /abs/Assets -o Game.schb --compiled-assets /abs/Build/CompiledAssets
```

Running it prints `compiled resources: N converted, M reused`, the runtime manifest's size and
what it published (`published 143 files, 2 changed, 1 removed -> /abs/Build/CompiledAssets/Output`,
or `output up to date: 143 files -> …`); `--list-converted` names each resource converted and each
output file changed or removed in the run. The game build compiles what
the game loads: the game definition; every room, interface and item it lists; the actors placed
in those rooms with their animation resources, rigs, clips and spritesheets; and every animation
resource a scene's layers and objects, an item or a cursor names, with its spritesheets. The
cache is `Adventure/CompiledAssets.h`, part of the tools-only `schuimm_game_build` library. The
script compiler and the runtime don't depend on it.

| Path | Contents |
|---|---|
| `DIR/Objects/<path>.clipb`, `.spritesb`, `.rigb`, `.animb`, `.roomb`, `.interfaceb`, `.actorb`, `.itemb`, `.gameb` | the cache: one binary per logical resource (`Actors/Hero/walk.clip.json` → `Actors/Hero/walk.clipb`, `Actors/Hero/hero.actor.json` → `Actors/Hero/hero.actorb`, `Rooms/Hall.room.json` → `Rooms/Hall.roomb`, `Game.game.json` → `Game.gameb`, ...; layouts in [ResourceFormats.md](ResourceFormats.md#generated-binary-formats)) |
| `DIR/Records/<path>.json.record` | what that object was made from |
| `DIR/Output/` | the published game the runtime reads: the objects the game uses, the runtime manifest `<game>.manifestb`, the program and the media at their logical paths, and nothing else (below) |

A room, spritesheet, animation resource, actor or game named `X.json` (without `.room`,
`.sprites`, `.anim`, `.actor` or `.game`) compiles to `X.roomb`, `X.spritesb`, `X.animb`,
`X.actorb` or `X.gameb` too. Two sources with the same compiled
file are an error that names both.

**What is stored.** A compiled clip holds the decoded clip with its sprites already resolved. A
compiled spritesheet, rig or animation resource is a typed record of what its JSON loader returns,
with every sprite resolved too: a sheet's grids are expanded into named sprites and its page sizes
come from the image headers; a rig node's or frame's sheet sprite is stored as its image,
rectangle and pivot. So loading a compiled rig, animation resource or clip reads no spritesheet
and no image header. A compiled room or interface is a typed record of the resource the JSON loader returns: defaults
applied, values normalized (a rotation of -90 is stored as 270), omissions that mean something
kept (an object without `pauseable` still follows its room or interface), collections in their
authored order. It stores asset paths and clip and animation names as written; the runtime
resolves them through its loaders after decoding, as for a JSON room.

A compiled actor, item or game definition is a typed record in the same way, sharing the room
codecs for hit areas, interaction points, speech styles and object animation sets. It stores
references as written: an actor's animation resources and rig by path, each facing mapping by
resource and clip name (a rigged actor's by clip path); an item's sprite or animation set and
its hotspot only if authored; the game's rooms, interfaces, items, scripts, fonts, recordings
and cursors by path. Decoding runs the same resolution as the JSON: an actor loads its animation
resources or rig and binds every clip to the rig, an item measures its sprite or looks up its
clips, the game opens its fonts, checks its cursor images and looks up its animated cursors'
clips.

**Reuse.** A resource is reused only when all of these still match:
- the **key**: the SHA-256 of the kind, its resource compiler version (`clipCompilerVersion`,
  `spriteSheetCompilerVersion`, `rigCompilerVersion`, `animationCompilerVersion`,
  `roomCompilerVersion`, `interfaceCompilerVersion`, `actorCompilerVersion`,
  `itemCompilerVersion`, `gameCompilerVersion`), its binary format version, the options
  that affect it, the logical path and the source bytes. No option affects them yet;
  `-O0`/`-O1` only change the bytecode.
- every **dependency** the conversion read. A room, interface, actor, item or game definition
  has none besides its source (it stores paths and names, resolved again on every load). A
  spritesheet has its page images, by their header sizes. A rig, animation resource or clip has:
  - each spritesheet it names, as the SHA-256 of the resolved sheet (pages with their image
    sizes, and every sprite's page, image, rectangle and pivot);
  - each image it names directly, as its header size.
- the SHA-256 of the output file.

When everything matches, the build decodes the binary and the JSON decoder never runs. The
build's checks against other files still run on the decoded resource, so they never go stale:
- rig binding for clips. Rigs are not clip dependencies: a rig edit reuses every clip, but a rig
  that loses a node a clip animates still fails the build.
- an actor's references: a reused actor resolves its animation resources, rig and clips again,
  so an animation resource that drops a clip an unchanged actor names fails the build at the
  actor (`Actors/Walker/walker.actor.json: animations.wave.south.clip: ...`).
- for rooms, that every file the room names exists (`verifyRoomAssets`), and the placements
  against their actor resources;
- for rooms and interfaces, every animated layer's and object's mappings, resolved as on room
  entry (`resolveObjectAnimations`): an animation resource that drops a clip a reused room names
  fails the build at the room
  (`Rooms/Courtyard.room.json: objects[8] ('fan'): animations.spinning.clip: no clip 'spinning' in 'Rooms/Courtyard/fan.anim.json'`);
- fonts, scripts and ids across the game.

Reformatting a sheet converts only the sheet, to the same bytes; moving one rectangle converts
the sheet and every rig, animation resource and clip that uses it. A resized image converts the
sheets, rigs, animation resources and clips that read its size. Reformatting a room or interface converts it again (its source bytes changed), to
the same output bytes.

**Conversion.** Anything else runs the JSON loader. Its errors name the logical path and the
field, the same as without the cache:

```text
Rooms/Hall.room.json: actors[3] ('puppet'): Actors/Puppet/puppet.actor.json: animations.wave.any.clip: Actors/Puppet/wave.clip.json: tracks[0].keyframes[1].frame: must be an integer from 0 to 48, found -3
ActorDemo.game.json: Rooms/Hall.room.json: actors[0].facing: unknown facing 'sideways' (north, north_east, ...)
```

- **Failure.** The build fails, and the resource's previous object and record stay unchanged;
  nothing is published.
- **Success.** The new object is written, then its record, each atomically. An interrupted build
  shows up as a mismatch next time, never as a wrong reuse.
- **Self-check.** Each conversion also confirms that the binary decodes back to the same resource
  (for an actor, whose references are resolved objects, to the same record bytes).
- **Determinism.** Equal inputs give byte-identical outputs, in a clean build and in an
  incremental one.
- **Damage.** A damaged output or record is never reused; the resource is converted again.

**At run time.** `GameSessionEnvironment::compiledAssets` (a locator over `DIR/Output`) makes the
session read every compiled kind through `compiledGameResourceSources`
(`Adventure/GameResourceSources.h`, which extends `room::compiledResourceSources`): for the game
definition, room loading, actors, items and cursors.
The binaries decode into the same `GameResource`, `ItemDefinition`, `ActorResource`,
`SpriteSheet`, `Rig`, `AnimationResource`, `KeyframeClip`, `RoomResource` and
`InterfaceResource`; binding a clip to each rig is unchanged.

**Publishing.** Only a build that succeeds completely (every resource converted or reused, the
scripts compiled, every check passed) publishes. The published output `DIR/Output` holds
exactly the game the runtime manifest describes, as listed by `planGameOutput`
(`Adventure/GameOutput.h`, the same list the Phase 3 archive will take):

- the object of every resource the game uses;
- the program (the bytecode the build just compiled) and every media file (images, fonts,
  audio), copied as they are to their logical paths;
- the runtime manifest.

The plan is checked as a whole before anything is read or written. Two files at one path (an
image named `ActorDemo.manifestb`, a media file at a resource's compiled path such as
`Rooms/Hall.roomb`), two paths that differ only in letter case (one file on Windows and macOS),
or a path that would have to be both a file and a folder fail the build, naming the path and
both inputs:

```text
ActorDemo.manifestb: the runtime manifest of ActorDemo.game.json and the image ActorDemo.manifestb would both be published there
```

Nothing else: the files of the previous output that the game no longer uses (orphans), objects
of resources it stopped using and files put there by hand are gone from the new output. The
objects themselves stay cached in `DIR/Objects` for a later build. When `DIR/Output` already
holds exactly those bytes, it is left alone (`output up to date`). Otherwise the game build
writes the complete new output to `DIR/Output.next` (`CompiledAssetCache::prepare`) and the tool
that ran it swaps it in once its own work has succeeded too (`commit()`; `abandon()` drops it).
schuimmc commits last, after it has written and verified the program file of `-o`, so a failing
`-o` leaves the previous output. The swap is two renames (`DIR/Output` → `DIR/Output.old`,
`DIR/Output.next` → `DIR/Output`), then `DIR/Output.old` is removed; if that removal fails, the
build still succeeds (with a note) and the next one removes it. So `DIR/Output` is always a
whole game, the previous one or the new one:

- a failed build (a conversion, a script, a check, an I/O error while writing `Output.next`)
  leaves it as it was, still playable;
- opening the cache after an interrupted publish moves `DIR/Output.old` back if `DIR/Output` is
  missing and removes leftover `Output.next` and `Output.old`;
- a link (or Windows junction) at `DIR/Output.next` or `DIR/Output.old` is removed as the link,
  never followed, and never restored as the output; a `DIR/Output` that is a link is refused;
- on Windows, a running game that holds files in `DIR/Output` open makes the swap fail; the build
  then reports the error and the old output stays.

`DIR/Output` is the build's: do not keep files of your own there.

**One game file.** With `--archive FILE` (absolute), schuimmc also publishes the game as one
archive file ([ResourceFormats.md](ResourceFormats.md#game-archive)): the same files as
`DIR/Output`, uncompressed, with an index.
- `prepare()` encodes it, and `commit()` writes it atomically after swapping `DIR/Output` in, only
  when its bytes changed (`archive: 143 files, 1398065 bytes -> FILE` or `archive up to date: …`).
- A failed or abandoned build leaves it as it was.
- A one-clip edit converts one clip and gives a complete new file in which only that clip and the
  manifest differ.

```bash
schuimmc --game ActorDemo.game.json --assets /abs/Assets --compiled-assets /abs/Build/Cache --archive /abs/Build/ActorDemo.schuimm
```

`AssetLocator::openArchive` mounts it as the compiled root
([Resources.md](Resources.md#asset-root-and-path-resolution-assetlocator)): the session runs
from it exactly as from `DIR/Output`, with the same manifest and save fingerprints, and saves
move freely between the two.

So `DIR/Output` is a complete asset root for the compiled game: with `compiledAssets` set, the
session reads everything from it (the program, fonts, images and audio too) and
`GameSessionEnvironment::assets` is not used (it may be null). The host's image cache should read
from the same root.
A compiled room's referenced files are not checked again when it loads (the build did that); a
missing one is reported when the room loads it.

**The runtime manifest.** A successful build also writes the game's content manifest to
`DIR/Output/<game>.manifestb` (`ActorDemo.game.json` → `ActorDemo.manifestb`;
`Adventure/RuntimeManifest.h`, [ResourceFormats.md](ResourceFormats.md#runtime-manifest)): the
game id, every file the game references with its kind and the SHA-256 of its authored bytes,
the rooms' ids and paths, and the save fingerprints. Its program entry hashes the bytecode the
build just compiled, which is the program published beside it. A repeat build writes
the same bytes; a failed build leaves the previous manifest. schuimmc reports it as
`runtime manifest: 142 files, 5 rooms`.

A compiled session reads this manifest instead of walking the resources and hashing the
authored files ([Snapshots.md](Snapshots.md#the-content-manifest)), and registers the game's
rooms from it instead of loading every room at startup; a room loads when it is entered. So a
compiled game needs nothing but its output directory. The runtime refuses a stale manifest:

- a program that is not the one the manifest was made from (its program fingerprint differs):
  `ActorDemo.game.json: the program 'Scripts/ActorDemo.schb' is not the one the game's manifest
  was made from; rebuild the game`;
- rooms that are not the game definition's, at startup;
- a room whose resource has another id than the manifest's, when it is entered.

A missing manifest is `NotFound` with the rebuild hint, like any compiled resource. In the JSON
mode the session builds the manifest as before and also takes the room ids from it, so rooms
are no longer loaded twice at startup.

There is no fallback to the JSON. A missing binary is `NotFound` and names the resource, the
expected file and the compiled root. A damaged one is `InvalidData` (checksum, bounds,
truncation, or a value or combination the JSON loader never returns, with its field). One of
another format version is `Unsupported`. Each message ends with a rebuild hint:

```text
ActorDemo.game.json: compiled game 'ActorDemo.gameb' is missing from the compiled assets '/…/CompiledAssets'; rebuild them with schuimmc --game ... --compiled-assets, or run with the JSON files instead
Actors/Puppet/puppet.actor.json: animations.blink.any.clip: Actors/Puppet/blink.clip.json: compiled clip 'Actors/Puppet/blink.clipb' is missing from the compiled assets '/…/CompiledAssets'; rebuild them with schuimmc --game ... --compiled-assets, or run with the *.clip.json files instead
Rooms/Garden.room.json: compiled room 'Rooms/Garden.roomb' is missing from the compiled assets '/…/CompiledAssets'; rebuild them with schuimmc --game ... --compiled-assets, or run with the JSON files instead
```

The save fingerprints stay source-based: the manifest hashes each resource's authored file, in
the build for a compiled game and at startup for a JSON one
([Snapshots.md](Snapshots.md#the-content-manifest)). Saves move freely between the JSON and the
compiled mode.

**ActorDemo.** Configure with `-DSCHUIMM_ACTORDEMO_COMPILED_ASSETS=ON`. The game build then
caches the compiled resources in `<build>/Applications/ActorDemo/CompiledAssets/<config>`, and
the deployment copies `Output/` to `CompiledAssets` next to `Assets` (in the macOS bundle,
`Contents/Resources/CompiledAssets`). Both run as their own step on every build
(`ActorDemoCompiledAssets`): an unchanged game converts nothing and leaves `Output` alone, and a
file deleted from `Output` or from the deployed `CompiledAssets` comes back on the next build,
without relinking ActorDemo. When ActorDemo finds that directory, it runs the game from
it alone; `Assets` need not exist. (`LocalAssets` overrides apply to the deployed `Assets` only:
the build stages the repository's files.)

- `--compiled-assets PATH` names another compiled root; no asset root is needed then.
- `--game FILE` (absolute) runs one game file, such as `<cache>/ActorDemo.schuimm`, which the
  build also writes. An unsupported, truncated or damaged file stops the launch before the window
  opens: `Game file could not be opened: … is truncated: the header says 1398065 bytes, the file has 700000`.
- `--json-resources` ignores a deployed one.
- The log line `Game session started in … ms (resources: compiled, …)` shows the mode.

With the option off, the default, ActorDemo loads the JSON files as before.

```bash
cmake --preset macos-clang -DSCHUIMM_ACTORDEMO_COMPILED_ASSETS=ON
cmake --build --preset macos-clang-release --target ActorDemo
```

Each build publishes `Output/` as a whole, and the deployment replaces `CompiledAssets` with it, so
a deployed game never holds files it no longer uses.

## Entity references

`get_actor(id)`, `get_object(id)` and `get_layer(id)` look an entity up in the active room by its
id. They return a null reference if there is no such entity (or no active room). `get_item(id)`
looks up a declared item anywhere in the session. All use opaque, process-unique handles
(`ObjectRef`). A `layer` is a [scenery layer](Rooms.md#scenery-layers): an entity that scripts
can move, show, hide and animate but that is never interactive.

The engine resolves actor, object and layer references against the room (or the interface
scenes) and item references against the session.

| Reference | Result |
|---|---|
| null | script error "the actor reference is null" |
| expired: its room is no longer active, or its entity is gone | script error "actor reference #12 has expired: it is not in the active room 'plaza'" |
| a live actor, room object or item | the call proceeds if the entity supports the operation |

`is_valid(e)` never fails; it is false for null and expired references. Functions declared for
`actor` accept only actors, and the compiler enforces it. Use `as_actor(e)`, `as_object(e)`,
`as_item(e)` or `as_layer(e)` to get a matching live reference. Each returns a typed null for a different
entity kind or an expired reference. Room movement, position and animation operations require
a suitable room entity.

## Rooms

A `room` value names one of the game's rooms as authored: its resource's `id` is its authored
identifier (`kitchen`), valid whether or not the room is entered. Room ids share the game-wide
namespace of authored identifiers, so no actor, object, item or interface may use a room's id.
Each game session gives its rooms fresh handles: a room reference from an earlier session names
nothing.

| Function | Category | Notes |
|---|---|---|
| `get_room(id: string) -> room` | immediate | `None` for an unknown id; a literal unknown id is a build error |
| `get_current_room() -> room` | immediate | the entered room, or `None` |
| `get_previous_room() -> room` | immediate | the room the current one was entered from; `None` when it was entered from no room. Re-entering a room makes it its own previous room |
| `is_transitioning() -> bool` | immediate | whether a room transition is in progress |
| `is_valid(r: room) -> bool` | immediate | whether `r` names one of this session's rooms |

### Interaction positions and directions

The position and direction an actor takes to interact with an entity (the approach of
`interact()`, [Approaching an entity](#approaching-an-entity)) can be queried, for instance to
place an actor at a door:

| Function | Notes |
|---|---|
| `has_interaction_position(target: entity) -> bool` | an object's authored `interaction.offset`; an actor's for its current facing |
| `get_interaction_position(target: entity) -> vec2` | room coordinates (an actor's offset scaled with it); an error when there is none |
| `has_interaction_direction(target: entity) -> bool` | an object's `interaction.direction`; an actor's for its current facing |
| `get_interaction_direction(target: entity) -> Direction` | an error when there is none |

Actors use their current facing's interaction definition only: no fallback to another facing
and no mirroring. Interface objects and items have no interaction position or direction.

## Inventory and item behaviours

The session creates one persistent instance per declared item resource. Its handle, display
name, visibility, interactivity and private behaviour state last for the session, including
when it is removed from inventory or the room changes. `has_event` and `trigger_event` use
its `item:` behaviour. Item handlers and work they spawn have the session's execution owner.
Procedural or visual changes to room objects are authored separately in script, so a room
object and an item may have the same ID and independent state.

| Function | Result or effect |
|---|---|
| `get_item(id: string) -> item` | Find the declared instance or return a null item. |
| `add_inventory(target: item)` | Append a declared item. Adding an already possessed item has no effect. |
| `remove_inventory(target: item)` | Remove a possessed item. Removing an absent item has no effect. |
| `has_inventory(target: item) -> bool` | Check possession. |
| `get_inventory_count() -> int` | Count possessed items. |
| `get_inventory_item(index: int) -> item` | Fetch a zero-based entry. An invalid index raises a script error. |
| `get_inventory() -> array[item]` | Return an independent, ordered snapshot. |
| `set_inventory(items: array[item])` | Replace the inventory in the supplied order after checking every entry. |

Replacement rejects null, stale and duplicate entries before changing inventory. The engine
copies the supplied handles, so subsequent mutations to the array do not change inventory.
Removing and reacquiring an item places it at the end. A new session starts with empty inventory.

`get_name(target: entity)` and `set_name(target: entity, name: string)` read and write a
display name. Authored IDs and behaviour binding remain stable. Room entity names reset on
recreation. Item names can represent quantities that scripts compute, such as a coin balance
kept in an `int` variable and displayed using `str()`.

### Item presentation and layout

`set_interface(target: item, scene: interface)` assigns the existing item to a scene. Pass
`None` to detach it. `get_interface(target: item)` reads the assigned scene. Each item has
one local position, controlled with `get_position` and `set_position`, and starts visible
and interactive at `vec2(0, 0)`. The position and flags are retained on detach, reassignment
and inventory removal.

A visible scene draws its possessed, assigned, visible items directly from their authored
sprites. The item's hotspot sits at the scene origin plus its local position. Within a
scene, greater local Y draws in front. At equal Y, layers draw before objects and items,
and items draw in inventory order. The picker traverses the same order backward and uses
item alpha and interactivity. A placed item becomes eligible again when reacquired if its
visibility is still enabled.

`get_screen_width`, `get_screen_height` and `get_screen_size` read the configured virtual
resolution. An unconfigured headless viewport reports zero. `get_width`, `get_height`,
`get_size` and `get_hotspot` measure the current unscaled artwork of an entity. Animated
entities report source-frame dimensions and its authored pivot. A text object reports its
laid-out text (see [Text objects](#text-objects)). Entities without artwork report zero
dimensions and a zero anchor.

```python
func inventory_changed():
	var items = get_inventory()
	for i in range(len(items)):
		set_interface(items[i], inventory)
		set_position(items[i], vec2(100 + i * 80, 500))
```

The optional `inventory_changed()` handler runs on the next scheduler update after changes
are collected. Acquisition, removal, a different ordered replacement, and display-name
changes to possessed items all queue a notification. Repeated no-ops and presentation-only
changes leave the notification state alone. Notifications coalesce to at most one per
runtime update. The handler runs without suspending. Any mutations it makes can queue a
follow-up notification on the next update.

For static items, `get_animation` returns an empty string (with any channel name). Animation
controls have no effect,
and `play_animation` returns a completed operation that can safely be passed to `wait`.

### Animated items

An item resource may be animated like a room object ([ResourceFormats.md](ResourceFormats.md#inventory-item-resources)).
Its default animation starts on base when the session starts, and the animation natives work
on it exactly as on an animated object: `play_animation` (an operation to wait for, a
non-looping animation's), `get_animation`, `stop_animation`, `pause_animation`,
`resume_animation`, `get_animation_speed` and `set_animation_speed`, on base or a declared
channel; an unknown animation or channel is a script error naming the item.

* **One playback per item**, advanced once per update after the interfaces, whether the item is
  possessed or not, shown or not, placed in an interface or not: hiding, dropping and picking it
  up again never restart it. A pauseable item (`pauseable`, `set_pauseable`) freezes while the
  game is paused; one that is not plays on.
* **Drawing, size and picking** follow the shown frame (the latest started playback of the
  channels, as on objects): each frame's pivot sits on the item's position, `get_size` and
  `get_hotspot` report the frame's rectangle and pivot, and picking uses the frame's alpha. An
  item whose channels all stopped shows nothing.
* **Operations and events** outlive rooms, like the item: a `wait(play_animation(item, ...))`
  goes on across `change_room`. [Animation events](Animation.md#animation-events) run handlers
  of the item's script (`func activated():`).
* **As the cursor** (`set_cursor(item)`) the item draws its current frame, pivot on the
  pointer, from the same playback: the cursor never advances it, and drawing twice in an update
  shows the same frame.
* Textures of every frame's image are prepared once, when the item is first drawn or selected
  as the cursor; alpha masks when the session starts.

Tests: `Items_AnimatedItemResourcesAreChecked` (the format), `Items_AnimatedItemsPlayLikeObjects`
(frames of different sizes drawn, measured and picked; channels and speed; static items' no-ops;
errors; a waiter across a room change with the end event; hidden and dropped; pause) and
`Items_RestoredAnimatedItemsPlayOn` (snapshots with a waiter and a pending start, invalid
records, the manifest).

## Interface lifecycle

An interface scene is either **persistent** (`"persistent": true` in its resource) or
**temporary** (the default):

| | Persistent | Temporary |
|---|---|---|
| created | when the session starts | by `load_interface(id)` |
| room changes | kept, with all its state | destroyed (after its `exit()`) at the room swap |
| `unload_interface` | destroys it | destroys it |
| loaded again | a fresh instance from its authored defaults | the same |

**Startup.** The session creates every persistent scene (in the game's declaration order) and
resolves their authored identifiers before any of them initialises, so one may refer to another.
Their `init()` handlers then run synchronously, in declaration order, when the game starts:
`AdventureRuntime::startGame()` runs them before `start_game()` (or the first `update()` does,
for hosts that do not call `startGame()`), after the host has configured the viewport. Temporary
scenes do not exist until they are loaded.

| Function | Category | Notes |
|---|---|---|
| `load_interface(id: string) -> interface` | immediate | creates the scene, resolves its identifiers and runs its `init()` before it returns; an initialised scene is returned as it is (no second `init()`), and one whose `init()` runs or that is being unloaded is refused (see the lifecycle states below). An unknown id is an error (a literal one at build time) |
| `unload_interface(target: interface)` | suspending | destroys the scene between script updates: its `exit()` runs, everything it owns ends, then the caller goes on. An interface that is not loaded is ignored |

```python
func open_inventory():
	load_interface("inventory")
	set_visible(inventory, True)

object close_button:
	func click():
		unload_interface(inventory)
		print("never printed: this handler belonged to the inventory")
```

**Lifecycle handlers.** `interface: init()` runs once per scene instance, `exit()` before the
scene is destroyed (by `unload_interface` or a room change; not when the session ends). Both run
synchronously and cannot suspend ([Runtime.md](../Scripting/Runtime.md#synchronous-invocations));
a failure stops the session. Showing and hiding a scene runs neither. A scene cannot be unloaded
from its own `init()` or `exit()`, and while a room change destroys the temporary scenes no other
temporary scene can be loaded.

**`load_interface` returns only an initialised interface.** Each live scene is in one lifecycle
state (`InterfaceScene::Lifecycle`):

| State | `load_interface(id)` |
|---|---|
| not loaded | creates the scene and runs its `init()` |
| waiting for its `init()` (a persistent scene, before the startup order reaches it) | runs its `init()` now, then returns it; the startup order skips it later |
| running its `init()` | refused: a recursive load (A's `init()` loads B, whose `init()` loads A) |
| initialised | returns it as it is |
| being unloaded (pending, or running its `exit()`) | refused |

Referring to an interface by its identifier is not loading it: `hud` resolves during any
`init()`, also of a scene that is not initialised yet.

**What a scene owns.** Each loaded scene has an execution owner of its own: its handlers, and
what they spawn, belong to it. Destroying the scene cancels them (a handler that unloads its own
scene does not run on), and ends its objects' speech, speech settings and animation waits and the
sounds its coroutines started. Persistent scenes' coroutines, like the session's, survive room
changes.

**Destroying a scene resets it.** Its variables, its objects' variables, positions, visibility,
text and animation are gone; loading it again starts from the resource. The items placed in it
stay as they are (possession, order, names, variables, the item cursor) but are placed nowhere,
at position (0, 0), visible: the scene's `init()` places them again, for instance:

```python
interface:
	func init():
		for item in get_inventory():
			set_interface(item, inventory)
		layout_inventory()
```

Authored identifiers follow: after loading, `inventory` names the new scene and its objects;
after unloading, `None`. A captured `interface` reference stays with the old scene (invalid).

The scene has a virtual-screen origin. Its layers and objects use local positions, so moving the
scene offsets all of its artwork. A scene and its objects retain their identities, display names,
private state and playback across room changes. Hiding a scene leaves its object visibility
settings intact and its scripts and animations continue to advance.

| Function | Result or effect |
|---|---|
| `get_interface(id: string) -> interface` | Look up a scene, or return a typed null. |
| `get_interface_object(scene: interface, id: string) -> object` | Look up an object by its ID within that scene. |
| `get_interface_layer(scene: interface, id: string) -> layer` | Look up a [scenery layer](Rooms.md#scenery-layers) by its ID within that scene. |
| `get_position` / `set_position` | Read or move the scene origin in virtual-screen coordinates. For an interface object the position is local to its scene. |
| `is_visible` / `set_visible` | Read or change the visibility of the scene or object. |
| `is_valid(scene: interface)` | Check whether a scene handle is live in this session. |
| `is_modal` / `set_modal` | Read or change whether a visible scene stops picking through empty space. |
| `get_order` / `set_order` | Read or change the scene's signed integer stacking order (`"order"` in the resource). |
| `has_event` / `trigger_event` | Query or invoke handlers on a scene or one of its objects. |

Draw the active room, call `AdventureRuntime::drawInterfaces`, then draw the cursor. The
interface pass uses the virtual-screen view and restores the renderer's previous view.
Higher orders draw later. Equal orders draw in manifest order, with later declarations in
front. Within a scene, layers and objects use the room's Y-depth convention. Texture preparation happens when
a visible scene first draws. Unified picking uses this same order from front to back.
[Unified picking](#unified-picking)

### Interface fades

`fade_in(interface, duration)` shows a scene, fading it in from transparent; `fade_out(interface,
duration)` fades it out and then hides it; `fade_to(interface, opacity, duration)` changes its
opacity and leaves it shown or hidden. All three wait until the fade is done:

```python
func open_pause_menu():
	load_interface("pause_menu")
	fade_in(pause_menu, 0.3)
```

| Function | Category | Notes |
|---|---|---|
| `fade_in(target: interface, duration: float)` | suspending | shows a hidden scene at once, at opacity 0, and fades it in; a shown scene completes at once |
| `fade_out(target: interface, duration: float)` | suspending | fades the scene out, then hides it; a hidden scene completes at once, unless a `fade_to` is changing its opacity (below) |
| `fade_to(target: interface, opacity: float, duration: float[, easing: Easing])` | suspending | changes the opacity (0 to 1); never shows or hides the scene |
| `get_opacity(target: interface) -> float` | immediate | the group opacity |
| `set_opacity(target: interface, opacity: float)` | immediate | sets the group opacity at once; never shows or hides the scene |

* **One owner.** The scene's group opacity has one operation at a time, the scene's opacity
  operation ("Animated properties"); all three fades start it. A new fade replaces the one in
  progress from the current opacity; its duration covers the rest of the way, and the replaced
  caller is cancelled. A duration of 0 is immediate; a negative one is an error.
* **Only a completed `fade_out` hides.** The hide belongs to the `fade_out` and happens when it
  completes (at once for a duration of 0). A `fade_out` replaced by another fade, or ended by
  `set_opacity`, by cancelling its caller or by unloading the scene, never hides it: the scene
  stays shown at the opacity it reached.
* **A hidden scene.** `fade_out` on a hidden scene whose opacity rests does nothing (the opacity
  stays). While a `fade_to` changes a hidden scene's opacity, the last request wins: `fade_out`
  replaces it (its caller is cancelled) and takes the opacity to 0 over the duration, like
  `fade_to(scene, 0, duration)`; the scene stays hidden.
* **`set_opacity`** ends a fade (its caller is cancelled) and keeps the visibility.
  **`set_visible`** ends a fade and restores full opacity. When the game session stops for an
  error, a fading scene is left opaque.
* **Picking ignores the group opacity:** a scene at any opacity, 0 included, is picked, and
  modal, like an opaque one while it is shown. Its scripts and animations keep running. The
  opacity of its objects and layers is their own, and combines with the group's when drawn.
* **Drawing as one layer.** A scene below full opacity is drawn into a transparent render target
  the size of the virtual screen, which is then put on the screen at the scene's opacity. Its
  overlapping artwork, text and items blend with each other as when it is opaque, and only the
  result fades. One target, created when first needed and reused by every fading scene in turn,
  serves the whole session; opaque scenes are drawn directly. Hosts call
  `AdventureRuntime::releaseRenderTargets()` before the graphics device goes (destroying the
  runtime does the same).
* Room fades (`fade_out()` without an interface) never cover interfaces, and interface fades
  never touch the room.

## Game pausing

The game has one session-wide pause state. Pausing freezes the **automatic progression** of
everything pauseable and leaves everything non-pauseable running; it never cancels, recreates or
resets anything, and it adds no policy: no interface appears, nothing dims, the cursor and input
are unchanged. A designer builds the pause menu in scripts:

```python
func open_pause_menu():
	pause_game()
	set_visible(pause_menu, True)

func close_pause_menu():
	set_visible(pause_menu, False)
	resume_game()
```

| Function | Category | Notes |
|---|---|---|
| `pause_game()` / `resume_game()` | immediate | harmless when already in that state; no counters or nesting |
| `is_game_paused() -> bool` | immediate | |
| `set_pauseable(target, value: bool)` | immediate | for an `entity` (actor, object, item), `interface`, `room` (the active one) or `coroutine` |
| `is_pauseable(target) -> bool` | immediate | the **effective** pauseability (not whether it is frozen now); False for a coroutine that has ended |

Every session starts unpaused, a restarted one too: the pause state is transient session control
(a restored session snapshot is unpaused too).

**Pauseability.** Rooms, actors, interfaces and items are pauseable by default; room objects and
interface objects inherit their room or interface unless they say otherwise
([ResourceFormats.md](ResourceFormats.md#pre-release-resource-format-and-compatibility-policy)).
Actors have their own value, independent of the room. Inheritance stays dynamic: after
`set_pauseable(inventory, False)` every object of the inventory that has no value of its own
is non-pauseable. `set_pauseable` on an object gives it a value of its own for the rest of its
instance's life; definitions never change, so a new instance of a room starts from the
resource again. Null and expired references are errors as for other natives; a room must be the
active one.

**Pause contexts.** Whether a coroutine may run while the game is paused is its pause context,
separate from its execution owner (which still decides when it is destroyed;
[Runtime.md](../Scripting/Runtime.md#pausing)):

| Coroutine | Pause context |
|---|---|
| A room handler, room `start()` | the room |
| An actor handler | the actor |
| A room object or interface object handler | the object (still owned by the room or interface) |
| An interface handler | the interface |
| An item handler | the item |
| `start_game()`, `AdventureRuntime::start`, `inventory_changed()` | pauseable global |
| `mouse_pressed`, `mouse_released`, `mouse_moved`, `mouse_scrolled`, `mouse_over_changed`, `key_pressed`, `key_released` | non-pauseable global |

An ordinary function call keeps the caller's context, however deep, so a global helper called
by a non-pauseable clock goes on during a pause. `spawn` copies the spawner's context, including
an explicit coroutine override (`set_pauseable(task, True)`). `trigger_event` and `interact`
start the target's handler in the target's context; the caller keeps its own, and waits as
usual. A non-pauseable input handler can therefore drive a non-pauseable menu while a
pauseable room object's handler, dispatched the same way, waits for the resume.

A frozen coroutine keeps everything (frames, registers, remaining wait, awaited operation);
waits do not count down while it is frozen, and nothing catches up after the resume. Wait
time is counted at the start of the scheduler update, before any script runs, so a pause or
resume made by a coroutine during an update charges no paused time and loses no unpaused time
([Runtime.md](../Scripting/Runtime.md)). An
operation that completes meanwhile keeps its result for it. Cancellation, room and interface
destruction, restart and fatal-error cleanup work while paused. Synchronous lifecycle handlers
(`init()`, `exit()`) always run to completion when an engine operation invokes them, paused or
not; what they spawn follows its context.

Because `start_game()` and `AdventureRuntime::start` coroutines are pauseable, a game resumes
from a non-pauseable context: an input handler, or a handler of a non-pauseable menu.

**What freezes.** Each system skips only what is frozen; the engine's clocks keep running and
nothing is advanced later to catch up. Explicit changes (`set_position`, `set_visible`,
`set_camera_position`, `skip_speech`, `stop_sound` and the like) work while paused, from a
non-pauseable context.

| Progression | Frozen with | While frozen |
|---|---|---|
| Walking | the actor | stays where it is, with its path, segment progress and movement request |
| Approaches (`walk_to_entity`, `interact`) | the approaching actor | no replanning and no arrival; after the resume a target that moved meanwhile is followed |
| Animation | the actor or object (room or interface) | keeps its frame and the time within it, down to the fraction of a timeline frame (each entity's player keeps an exact position and simply receives no time) |
| Speech timers | the speaker; for a line without a speaker, the coroutine that said it | keeps its remaining time; its recorded voice freezes with it |
| Sounds (`play_sound`) | the coroutine that started it, as it was then | the voice is held from the `pause_game()` (or `set_pauseable`) call on, not from the next frame; a silent playback keeps its remaining time |
| Music | never | music plays on |
| Camera follow (`set_camera_target`), `move_camera_to`, `zoom_camera_to` | the active room | the camera stays and no operation time passes (nothing catches up after the resume); explicit camera calls and zero-duration operations still change it |
| Room fade (`fade_in`/`fade_out`, transition fades) | the active room (global without a room) | keeps its amount |
| Interface fades | the interface | keeps its opacity |
| Room transitions | the active room (global between rooms) | no phase advances and no swap starts; it continues from the same phase after the resume |

The game pause is separate from the explicit pauses: `pause_animation` and `pause_sound` stay
in effect after `resume_game()`, and `resume_sound` during a game pause clears only the explicit
pause (the voice stays held until the context is no longer frozen). `is_paused(sound)` reports
the explicit pause. An unpauseable actor walks on while the game is paused; when it arrives,
the result waits for a frozen waiter, which continues after the resume.

## Thumbnails

`capture_thumbnail()` returns a picture of the game as the player sees it, as an `image`
(Language.md, "Images"), for a save slot or a preview:

```python
func show_preview():
	var shot: image = capture_thumbnail()
	print(get_image_size(shot))
	var small: image = capture_thumbnail(96, 96)
```

| Function | Category | Notes |
|---|---|---|
| `capture_thumbnail() -> image` | suspending | fitted in the game's `"thumbnail"` size (default 320 × 180) |
| `capture_thumbnail(width: int, height: int) -> image` | suspending | fitted in this size; each side 1 to 4096 |

**What it shows.** The room through the camera, the room fade, the interfaces and speech, at the
virtual resolution: no letterbox, no cursor, and nothing the host draws on top (debugging aids).

**Size.** The picture keeps the game's aspect ratio and fits inside the requested size; it is
never larger than the virtual resolution and each side is at least one pixel. A 640 × 480 game
in 320 × 180 gives 240 × 180. It is scaled down by averaging the covered pixels (in premultiplied
alpha, so transparent pixels do not bleed colour), and its pixels have straight alpha, like
images loaded from files.

**When.** The request waits for the next rendered frame. The frame order is: the update runs
scripts (the request), then the host renders (the capture, then the normal frame), then the next
update delivers the image and the caller continues. So the picture shows the game as it is at
the end of the update that asked for it; a change the caller makes after the call is not in it.
Several requests in one frame share one render, and their callers continue in request order.

**Saves.** A save keeps a thumbnail of its own ([SaveFiles.md](SaveFiles.md), "Thumbnails of
saves"); `get_save_thumbnail(id)` returns it as an `image` and `set_save_thumbnail(object, id)`
shows it like `set_image()`.

**Pausing.** Capturing happens while the game is paused. A caller that is frozen gets its image
when the game resumes.

**Ending early.** A caller that is cancelled drops its request. Restarting, quitting and a stopped
game cancel waiting requests. A failed read-back fails the caller with an error naming
`capture_thumbnail()`; the frame is drawn as usual. More than 16 waiting requests is an error
(a loop that does not wait for its captures). A headless session without textures fails the
request.

**Identity and lifetime.** Each capture is a new image; it lives as long as a script value or an
object showing it ([Dynamic images](#dynamic-images)) refers to it.

## Dynamic images

A room or interface object can show an `image` instead of its artwork:

```python
func show_preview():
	var shot: image = capture_thumbnail()
	set_image(preview_large, shot)
	set_image(preview_small, shot, vec2(80, 45))

func hide_preview():
	reset_image(preview_large)
	reset_image(preview_small)
```

| Function | Category | Notes |
|---|---|---|
| `set_image(target: object, picture: image)` | immediate | shows the image at its own size; replaces an earlier image |
| `set_image(target: object, picture: image, size: vec2)` | immediate | scaled to `size` (virtual pixels; each side above 0, at most 16384) |
| `reset_image(target: object)` | immediate | shows the object's own artwork or text again; nothing happens without an image |

Room objects and interface objects can show images; actors and items cannot (the `object` type
excludes them). A `None` image, an invalid size, or a null or expired object is an error, and
the object keeps what it showed.

**What stays underneath.** The image replaces only what is drawn. An animated object keeps
playing (its operations, events and frame changes go on); a text object keeps its text, and
`set_text` and the other text natives change it while the image is shown; after `reset_image`
the object shows its current artwork or text. Position, visibility, interactivity, depth order,
pausing and opacity of a fading interface work as before.

**Anchor.** The image keeps the object's anchor relative to its size: the hotspot is the
artwork's pivot scaled by display size ÷ artwork size. For an animated object this is the
current frame's pivot and size, so the image follows the frame's anchor as the animation plays.
A text object or an object without artwork puts the image's top-left corner at its position.
For a 64 × 64 sprite with pivot (32, 64), an image shown at 128 × 32 has its hotspot at (64, 32).

**Measuring.** `get_width`, `get_height`, `get_size` and `get_hotspot` report the image as shown:
its display size (the width and height rounded to whole pixels) and its hotspot. They work while
the object is hidden.

**Picking.** An authored `hit_area` stays the object's area. Without one, the image's own pixels
decide: a point hits where the pixel drawn there has any alpha (the rule of the artwork's alpha
masks), read from the image in memory, never from the GPU. A text object shown as an image picks
by the image, not by its text rectangle.

**Identity and lifetime.** An object shows the image itself, not a copy: showing one capture on
several objects shares its pixels and its texture, which is uploaded once when first drawn.
The image lives as long as a script value or an object refers to it. An object's image ends with
the object: when its room is left, when a non-persistent interface is unloaded, or when the game
restarts. A persistent interface keeps its objects' images across rooms. The texture of an
image goes at the first frame after nothing holds the image any more.

## Functions

| Function | Category | Notes |
|---|---|---|
| `get_actor(id: string) -> actor`, `get_object(id: string) -> object`, `get_layer(id: string) -> layer` | immediate | null reference if missing |
| `set_blocks_picking(target: layer, blocks: bool)`, `blocks_picking(target: layer) -> bool` | immediate | whether a scenery layer's non-transparent pixels stop picking behind it |
| `as_layer(e: entity) -> layer` | immediate | the entity as a scenery layer, or a null layer |
| `get_parallax(target: entity) -> vec2`, `set_parallax(target: entity, parallax: vec2)` | immediate | how a room actor, object or layer follows the camera, per axis, from −4 to 4 ([Projection and appearance](Rooms.md#projection-and-appearance)); interface entities and items are errors |
| `get_zoom_factor(target: entity) -> float`, `set_zoom_factor(target: entity, factor: float)` | immediate | how strongly a room actor, object or layer follows the camera zoom (camera zoom to this power), from 0 to 4; interface entities and items are errors |
| `get_opacity(target: entity) -> float`, `set_opacity(target: entity, opacity: float)` | immediate | 0 to 1, for every entity; visibility is unchanged, a fully transparent entity is not picked |
| `get_tint(target: entity) -> string`, `set_tint(target: entity, tint: string)` | immediate | an opaque `"#RRGGBB"` multiplied with the artwork, for every entity; `"#FFFFFF"` is none. It is the manual tint: a [light map](Rooms.md#light-maps) multiplies it when drawing, and `get_tint` never returns the combination |
| `get_light_map() -> string`, `set_light_map(name: string)` | immediate | the active room's selected [light map](Rooms.md#light-maps) (`""`: none, neutral white light); selecting an unknown name is an error and changes nothing. An error without an active room |
| `is_light_map_enabled(target) -> bool`, `set_light_map_enabled(target, enabled: bool)` | immediate | whether the room's light map lights a room `actor`, `object` or `layer` (typed: items are compile errors; interface objects and layers are errors). Actors take part by default, objects and layers when they opt in |
| `is_perspective_scaling(target) -> bool`, `set_perspective_scaling(target, enabled: bool)` | immediate | whether the room's scale map scales a room `actor`, `object` or `layer` ([Rooms.md](Rooms.md#perspective); typed: items are compile errors; interface objects and layers are errors). Actors take part unless their resource opts out, objects and layers when they opt in. An actor's walking speed follows `perspective_speed`, not this flag |
| `get_rotation(target: actor \| object \| layer) -> float`, `set_rotation(target: actor \| object \| layer, degrees: float)` | immediate | clockwise around the anchor (an actor's ground point: the whole sprite or rig turns, never its position, facing, path, depth or interaction points); returned normalized to 0 up to 360. Items and interfaces: compile error |
| `is_flipped_x`/`is_flipped_y(target: object \| layer) -> bool`, `set_flip_x`/`set_flip_y(target: object \| layer, flip: bool)` | immediate | mirrors around the anchor; a text object is an error. Actors and items: compile error |
| `get_depth(target: entity) -> float`, `set_depth(target: entity, depth: float)` | immediate | a room actor's, object's or layer's [depth](Rooms.md#depth) (for an entity with a depth line its reference depth). `set_depth` fixes it (finite, within ±1,048,576); there is no way back to the automatic ground-y depth. A depth line's reference moves with its entity, so `get_depth` can return up to ±3,145,728 after a move. Interface entities and items are errors: they are ordered by y |
| `is_valid(target: entity) -> bool` | immediate | |
| `has_event(target: entity, event: string) -> bool` | immediate | whether the target's behaviour has the named handler |
| `trigger_event(target: entity, event: string, ...arguments) -> bool` | suspending | invokes a handler with validated arguments and waits for completion |
| `interact(character: actor, target: entity, event: string, ...arguments) -> bool` | suspending | approaches a room target if applicable, then invokes its handler and waits for the result |
| `is_approaching(character: actor) -> bool` | immediate | whether the actor has a pending interaction |
| `is_interacting(character: actor) -> bool` | immediate | whether an interaction handler is executing for the actor |
| `cancel_interaction(character: actor)` | immediate | cancels the actor's pending and executing interactions |
| `get_position(target: entity) -> vec2` / `set_position(target, p)` | immediate | an actor's ground point, an object's anchor; validated (finite, within 2²⁰ px). Moving an actor stops its walk |
| `is_visible` / `set_visible(target: entity, v: bool)` | immediate | drawing and picking. Movement, animation and scripts continue |
| `is_interactive(target: entity) -> bool` / `set_interactive(target: entity, interactive: bool)` | immediate | controls picking independently of drawing |
| `get_entity_at(position: vec2) -> entity` | immediate | room-only picking at a room-space point |
| `get_entity_at_screen(position: vec2) -> entity` | immediate | unified picking at a virtual-screen point |
| `get_direction(target: actor) -> Direction` / `set_direction(target, d)` | immediate | the current animation must have a clip for the direction; turning stops a walk |
| `get_animation(target: entity) -> string` | immediate | the logical animation on base |
| `get_animation(target: entity, channel: string) -> string` | immediate | the logical animation on a channel (`""` if none was played there) |
| `play_animation(target: entity, name: string) -> operation` | background | on base; see [Animation operations](#animation-operations) |
| `play_animation(target: entity, name: string, channel: string) -> operation` | background | on a channel ([Animation.md](Animation.md#playback-channels)) |
| `stop_animation`, `pause_animation`, `resume_animation(target: entity)` | immediate | playback controls of base; they never affect walking |
| `stop_animation`, `pause_animation`, `resume_animation(target: entity, channel: string)` | immediate | the same for a channel; stopping removes what the channel contributes |
| `walk_to(target: actor, destination: vec2)` | suspending | see [walk_to](#walk_to) |
| `force_walk_to(target: actor, destination: vec2)` | suspending | a straight line that ignores the walkable areas; see [force_walk_to](#force_walk_to) |
| `walk_to_entity(character: actor, target: entity)` | suspending | walks to the target's authored position and applies its optional facing |
| `stop_walking(target: actor)` / `is_walking(target: actor) -> bool` | immediate | |
| `get_scale(target: entity) -> vec2` | immediate | the manual scale of each axis ([Rooms.md](Rooms.md#projection-and-appearance)) |
| `set_scale(target: entity, s: float)`, `set_scale(target: entity, s: vec2)` | immediate | a number scales both axes; each axis from 0.001 to 1000 (mirror with `set_flip_x`/`set_flip_y`); any entity, items included |
| `get_effective_scale(target: entity) -> vec2` | immediate | manual × the room's perspective scale at a room actor's, object's or layer's position when it takes part; the manual scale of an interface entity or item. Never the camera zoom |
| `get_walk_speed` / `set_walk_speed(target: actor, s: float)` | immediate | the reference speed at perspective scale 1; changing it keeps the walk in progress |
| `get_camera_position() -> vec2` / `set_camera_position(p)` | immediate | the view centre, clamped to the camera's bounds; setting it stops following and a camera movement |
| `get_camera_zoom() -> float` / `set_camera_zoom(z)` | immediate | finite, positive and at most 1e30; clamped to the camera's limits; setting it stops a zoom operation |
| `set_camera_target(target: actor)` / `clear_camera_target()` | immediate | the camera centres on the actor now and follows it from then on with its smoothing and dead zone; it stops a camera movement. Clearing leaves the camera where it is |
| `get_camera_smoothing() -> float` / `set_camera_smoothing(s: float)` | immediate | how quickly the camera follows: 0 at once, larger is quicker; 0 to 1000000, default 4 |
| `get_camera_dead_zone() -> vec2` / `set_camera_dead_zone(half: vec2)` | immediate | the half width and height, in virtual-screen pixels, in which the followed actor moves without moving the camera; 0 turns an axis off; 0 to 1000000, default (0, 0) |
| `move_camera_to(position: vec2, seconds: float[, easing: Easing])` | suspending | moves the camera to `position` over `seconds` (0 to 3600; 0 is at once) with the easing (default `Easing.LINEAR`); stops following. Waits until it ends |
| `zoom_camera_to(zoom: float, seconds: float[, easing: Easing])` | suspending | changes the zoom to `zoom` (the same values as `set_camera_zoom`, clamped alike) over `seconds`; following goes on. Waits until it ends |

**The camera** starts again for every room: when a room is created (by a transition or
`enterRoom`) its camera is the room's authored `"camera"` (a centre, a zoom, the smoothing and
the dead zone), or (0, 0) at zoom 1 with smoothing 4 and no dead zone, kept inside the room's
bounds, and it follows nobody. This happens before the room's `init()`, which may change it.
Changes at run time belong to that room instance: nothing carries over to the next room, or to
the same room entered again. Screen and room coordinates always use the current camera, and
`pixel_perfect` snapping applies as before (to the drawing only: positions stay exact).

#### The camera

**Following.** `set_camera_target(actor)` centres the camera on the actor (within the bounds)
and from then on follows the actor's logical position: not its perspective scale, parallax,
zoom factor, hotspot or tint. Each update the camera covers the part
`1 − exp(−smoothing · dt)` of the distance that is left, so a stationary target is approached
the same way at any frame rate (a moving target is sampled once per update). Smoothing 0
follows at once. The dead zone is a rectangle of half extents `(w, h)` in virtual-screen pixels
around the view centre; in room units it is `(w, h) / zoom`, so it keeps its size on the screen
when the camera zooms. Inside it the actor moves freely; when it leaves it, the camera moves
only as far as needed to bring the actor back to the nearest edge (with the smoothing). Each
axis is independent, and 0 turns an axis off. Following works from the camera's effective
position, so a camera held at the room's edge builds up no lag. When the actor is gone (its
room left), the camera stops following and stays where it is.

**Moving and zooming.** `move_camera_to` and `zoom_camera_to` are timed operations with an
easing (`Easing.LINEAR`: `t`; `EASE_IN`: `t²`; `EASE_OUT`: `1 − (1 − t)²`; `EASE_IN_OUT`: `2t²`
below one half and `1 − 2(1 − t)²` from it). With `t = elapsed / duration`, the value is
`start + (destination − start) · ease(t)`, from the effective value when the operation began. It
ends when its time is up, exactly at the destination: a position the bounds keep the camera
from stays the requested position (`Camera2D::requestedPosition`), and the camera stops at the
bound; a later zoom-in or a larger view can reveal it. Both zoom functions take the same zooms:
finite, positive and at most 1e30, clamped to the camera's limits when the request is made (in
full precision, so a tiny positive zoom becomes the least zoom, not 0). A duration of 0 is the
same as the immediate setter. Invalid requests (a non-finite position, a zoom that is not
accepted, a negative, non-finite or too long duration) are script errors and change nothing:
an operation they would have replaced goes on.

**Channels.** The position and the zoom each have at most one operation, and they run
independently, so a cinematic can do both at once with `spawn`. A new operation on a channel
starts from where the camera is and replaces the one in progress, whose waiter is cancelled
("replaced"); the other channel goes on.

| Function | Movement | Zoom operation | Following |
|---|---|---|---|
| `set_camera_position` | cancelled | unchanged | stops |
| `move_camera_to` | replaced | unchanged | stops |
| `set_camera_zoom` | unchanged | cancelled | unchanged |
| `zoom_camera_to` | unchanged | replaced | unchanged |
| `set_camera_target` | cancelled | unchanged | starts (or another actor) |
| `clear_camera_target` | unchanged | unchanged | stops |
| `set_camera_smoothing`, `set_camera_dead_zone` | unchanged | unchanged | unchanged (with the new setting) |

Following does not come back on its own after a movement: call `set_camera_target` again.

**Each update**, after the actors moved: the zoom operation advances, then the movement, or
else (no movement) the following; the bounds and the dead zone use the zoom of this update.
Following and a movement never both move the camera in one update. A completed operation's
waiter goes on in the same frame (its outcome is delivered with the others before the scripts
run). A paused room freezes all three, and no time is counted while it is paused, so nothing
catches up after the resume; an unpauseable room's camera goes on.

**Ending.** Cancelling the waiting coroutine stops its operation where it is. Leaving the room
(a transition, entering a room directly, restarting, ending the session, or a fatal error)
cancels both operations and stops following; the next room starts from its own camera.

```
# A short cinematic: follow the courier while zooming in, then move and zoom out together.
func cinematic():
	set_camera_target(get_actor("courier"))
	zoom_camera_to(1.5, 1.5, Easing.EASE_OUT)
	spawn zoom_camera_to(1.0, 2.0, Easing.EASE_IN_OUT)
	move_camera_to(vec2(640, 220), 2.0, Easing.EASE_IN_OUT)
	set_camera_target(get_actor("visitor"))
```

Invalid requests are script errors naming the function, with the script location and call
stack. Examples are a scale of 0, a non-finite position, an unknown animation, or a walk for an
actor that cannot walk. They change nothing.

`Direction` maps to the engine's `Facing` through an explicit table (`facingFromDirection`,
`directionFromFacing`), never by ordinal.

For example, a script can pick an entity at a known room position before making it
temporarily unselectable:

```python
func disable_target(position: vec2):
	var target: entity = get_entity_at(position)
	if is_valid(target):
		set_interactive(target, False)
```

## Global input handlers

Declare any of these optional functions in the game-wide script environment. Each has
no return value. A function with a conventional name must match the parameter types shown.
Update and rebuild games that still declare two-parameter button handlers.

```python
func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	pass

func mouse_released(button: MouseButton, position: vec2, target: entity):
	pass

func mouse_moved(position: vec2):
	pass

func mouse_scrolled(delta: vec2):
	pass

func key_pressed(key: Key):
	pass

func key_released(key: Key):
	pass

func mouse_over_changed(target: entity):
	pass
```

`MouseButton` exposes `LEFT`, `RIGHT`, `MIDDLE`, `EXTRA_1` and `EXTRA_2`. `Key`
uses [physical key positions](Input.md#keys-are-physical), including `A` through `Z`,
`DIGIT_0` through `DIGIT_9`, `F1` through `F12`, `SPACE`, `LEFT_SHIFT` and the
four arrow keys. The interface uses upper snake case for multiword key names, such
as `PAGE_UP`. Wheel deltas use lines, with positive y away from the player.

Each button event captures a room position and a unified pick together when the native
transition arrives. Use the captured position as a walking destination and the captured
target to dispatch an event. Scripts receive a null entity for a miss, a blocking layer or
uncovered modal space. The handler still runs in each case.

```python
func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	if button == MouseButton.LEFT:
		if is_valid(target):
			print("There is something here.")
		else:
			walk_to(hero, position)
```

| Immediate function | Result |
|---|---|
| `get_mouse_position() -> vec2` | current room position, or `vec2(0, 0)` if the pointer is outside the active viewport or there is no active room |
| `get_mouse_screen_position() -> vec2` | current virtual screen position, or `vec2(0, 0)` outside the active viewport |
| `screen_to_room(position: vec2) -> vec2` | virtual screen to room |
| `room_to_screen(position: vec2) -> vec2` | room to virtual screen |
| `get_entity_at_screen(position: vec2) -> entity` | unified pick at the supplied virtual-screen point |
| `get_mouse_over() -> entity` | unified pick at the current pointer, or a null entity |
| `is_mouse_down(button: MouseButton) -> bool` | current gameplay mouse-button state |
| `is_key_down(key: Key) -> bool` | current physical key state |

Coordinate conversions use the camera's current transform, including zoom and pixel
snapping. Without a camera or active room, explicit conversions return the supplied
position. Button and motion events use virtual-screen coordinates when the room or camera
is absent. Motion and wheel callbacks can run before the first room is entered, provided
the pointer is in the playable viewport.
[Focus and viewport behaviour](Input.md#adventure-games)

Each button, key and scroll handler is a session-owned coroutine and can suspend
independently. A suspended button handler retains both arguments while later events
run. Queued buttons survive room replacement. Check `is_valid(target)` before using a
captured room entity since its original room may have expired. The scheduler runs `mouse_moved` and `mouse_over_changed` to completion within their
instruction budget. Calling a suspending function from either produces a script error,
including when called through a helper. Work explicitly started with `spawn` has its
usual separate coroutine.

The application drains native events in window order, updates input state and forwards them
to the runtime, which records each button's position and target at event time. The game
applies any deferred room replacement before the runtime's update. The runtime refreshes moving-target routes, updates room movement
and animation, then checks approach arrival against the new scene. It publishes engine operation
outcomes before queuing input handlers and sampling the mouse-over entity. The application
runs the scheduler once. At the end of that update, the adventure context hands off any
ready interactions after processing the frame's input. The application draws the room and
overlays, then draws the software cursor using the current virtual-screen mouse position and
the selection after that frame's scripts. The runtime samples hover every
update even when the mouse is stationary. A notification is queued when the picked
entity identity changes, including switching to a null entity when the pick is blocked
by a blocking layer or visible modal scene, or when the pointer leaves the viewport. The script query recalculates immediately, including
after a scripted mutation. Changes made by scripts during the scheduler step are
sampled for notifications on the following update.

## Unified picking

Native pointer input uses the focused virtual viewport, accounting for DPI and letterboxing.
The picker visits visible interface scenes from front to back. Each scene tests its objects
items and layers in reverse draw order, using the scene origin to convert to local
coordinates. When an eligible interactive object or item is hit, the picker returns its handle. A visible blocking layer's
covered pixels stop the search and return a null entity. Transparent pixels and layers without
`blocks_picking` allow the search to continue; a layer is never returned. A visible modal scene also stops the search at empty
space. Otherwise the picker converts the point through the room camera and applies the room's
existing hit tests. [Room hit tests](Rooms.md#picking-entities)

Modality affects this search boundary only. Scripts can use the room coordinates and query
or change room entities while a modal scene is visible. Movement, rendering, animation and
scheduler updates continue normally.

## Sounds

The game's recordings (`"audio"`) play as **sound effects** on the effects bus
([Audio.md](Audio.md#adventure-audio)). A `sound` is a handle to one playback, not to the
recording: the same recording can play several times at once.

| Function | Category | Notes |
|---|---|---|
| `play_sound(id: string) -> sound`, `play_sound(id, loop: bool) -> sound` | background | starts at once; the caller continues. An unknown id is an error |
| `wait(s: sound)` | suspending | until it plays out or is stopped; at once if it already ended; an error for a looping sound |
| `stop_sound(s)`, `pause_sound(s)`, `resume_sound(s)` | immediate | no effect on a playback that ended; a null handle is an error |
| `is_playing(s) -> bool`, `is_paused(s) -> bool` | immediate | both false once it ended |
| `set_volume(s: sound, volume: float)` / `get_volume(s) -> float` | immediate | 0 to 1; 0 once it ended |
| `set_pan(s: sound, pan: float)` / `get_pan(s) -> float` | immediate | −1 (left) to 1 (right) |
| `set_volume(bus: AudioBus, volume: float)` / `get_volume(bus) -> float` | immediate | `AudioBus.MASTER`, `MUSIC`, `EFFECTS`, `SPEECH`; affects playing and future sounds |

```python
func open_door():
	wait(play_sound("door_open"))
	say(hero, "It's open.")
```

A playback started by a room's or actor's coroutine stops when the room is left; one started by
a session coroutine (global functions, items, interfaces) plays on until the session ends.

## Music

One looping track at a time, on the music bus, for the whole session
([Audio.md](Audio.md#music)).

| Function | Category | Notes |
|---|---|---|
| `play_music(id: string)`, `play_music(id, fade: float)` | immediate | the current track again does nothing; another one crossfades over `fade` seconds (0: at once) |
| `stop_music()`, `stop_music(fade: float)` | immediate | `get_music()` is `""` at once; the track stops or fades out |
| `pause_music()`, `resume_music()` | immediate | both playbacks of a crossfade, and the fade itself |
| `restart_music()` | immediate | the current track from the beginning, at full volume |
| `get_music() -> string` | immediate | the current track, or `""` |
| `is_music_paused() -> bool` | immediate | true after `pause_music()` until the music resumes (or a new track is asked for) |

A literal track id the game does not declare is a build error, like `play_sound("x")`.
Cancelling the coroutine that waits for a sound does not stop the sound.

## Speech

`say()` shows a line for an entity, or without a speaker, and waits for it to end
([Speech.md](Speech.md)). Conversations are built from it and from text objects, events and
coroutines; there is no dialogue system ([Conversations.md](Conversations.md)).

| Function | Category | Notes |
|---|---|---|
| `say(speaker: entity, text: string)`, `say(speaker, text, seconds: float)` | suspending | one line per speaker; a new line replaces the old one (whose `say` is cancelled) |
| `say(text: string)`, `say(text, seconds: float)` | suspending | a line without a speaker (one at a time) |
| `say(speaker: entity, text: string, voice: string)`, `say(text: string, voice: string)` | suspending | a voiced line: lasts as long as the recording `voice` (a game audio id) |
| `set_speech_text_enabled(on: bool)` / `is_speech_text_enabled() -> bool` | immediate | off: voiced lines that start later show no text |
| `set_speech_voice_enabled(on: bool)` / `is_speech_voice_enabled() -> bool` | immediate | off: lines that start later play no recording |
| `skip_speech()`, `skip_speech(speaker: entity)` | immediate | ends the current lines successfully; never the lines that start because of it |
| `is_speaking() -> bool`, `is_speaking(speaker: entity) -> bool` | immediate | |
| `set_speech_speed(speed: float)` / `get_speech_speed() -> float` | immediate | characters per second (1 to 1000) for lines that start later |
| `set_speech_auto_advance(on: bool)` / `get_speech_auto_advance() -> bool` | immediate | off: lines that start later wait for a skip |
| `set_speech_color`, `set_speech_outline_color(speaker: entity, color: string)` and getters | immediate | per entity instance |
| `set_speech_outline_width(speaker: entity, width: int)` / `get_speech_outline_width` | immediate | 0 to 32 pixels |
| `set_speech_font(speaker: entity, font: string)` / `get_speech_font` | immediate | a game font id |
| `set_speech_offset(speaker: entity, offset: vec2)`, `get_speech_offset`, `has_speech_offset`, `clear_speech_offset` | immediate | from the entity's origin (actors: scaled); clearing returns to "above the artwork" |
| `set_speech_position(speaker: entity, position: vec2, space: SpeechSpace)`, `clear_speech_position(speaker)` | immediate | `SpeechSpace.ROOM` or `SCREEN` |
| `set_narration_position(position: vec2, space: SpeechSpace)`, `clear_narration_position()` | immediate | for lines without a speaker |

Games draw speech with `AdventureRuntime::drawSpeech(renderer)` between `drawInterfaces` and
`drawCursor`.

## Text objects

Room and interface objects authored with a `"text"` appearance show text in one of the game's
fonts ([Text.md](Text.md#text-objects)). Scripts read and change it:

| Function | Notes |
|---|---|
| `get_text(target: object) -> string` / `set_text(target, value: string)` | UTF-8; `"\n"` starts a line |
| `get_text_font(target) -> string` / `set_text_font(target, font: string)` | a font id of the game; an unknown id is an error |
| `get_text_color(target) -> string` / `set_text_color(target, color: string)` | `"#RRGGBB"` or `"#RRGGBBAA"` (straight alpha); returned in upper case, without `AA` when opaque |
| `get_text_outline_color(target) -> string` / `set_text_outline_color(target, color: string)` | the same codes |
| `get_text_outline_width(target) -> int` / `set_text_outline_width(target, width: int)` | 0 (no outline) to 32 pixels |
| `get_text_max_width(target) -> float` / `set_text_max_width(target, width: float)` | wraps at this width, outline included; 0 = no wrapping; up to 100 000 |
| `get_text_line_spacing(target) -> float` / `set_text_line_spacing(target, spacing: float)` | extra pixels between lines, 0 to 1 000 |
| `get_text_horizontal_alignment(target) -> HorizontalAlignment` / `set_text_horizontal_alignment(target, a)` | `LEFT`, `CENTER`, `RIGHT`: which edge of the block is at the position, and how lines align |
| `get_text_vertical_alignment(target) -> VerticalAlignment` / `set_text_vertical_alignment(target, a)` | `TOP`, `MIDDLE`, `BOTTOM` |

Calling one on an object without a text appearance (or on another entity) is a script error;
a script cannot turn a sprite object into text. Each change lays the text out again on its next
use, so it can be measured at once:

```python
func show_reply(label: object, line: string, y: float) -> float:
	set_text(label, line)
	set_position(label, vec2(100, y))
	return y + get_height(label) + 12
```

## Software cursors

[Static cursor resources](ResourceFormats.md#the-game-resource) belong to the session and
remain available across room changes. The renderer places the artwork at the virtual-screen
pointer position minus the authored hotspot. It uses the standard texture cache and
premultiplied-alpha drawing, independent of the room camera and hit testing.
`"pixel_perfect": true` rounds the cursor anchor, the camera's screen translation,
and the final top-left of interface layers, objects, and items to whole virtual pixels.
Interface picking uses the same snapped placements. Authored hit areas move with the
artwork, and an artwork-free object's hit area follows its snapped anchor. Script positions
and the pointer coordinates used for input and picking retain their precision.

| Script call | Result |
|---|---|
| `set_cursor(id: string)` | selects a declared cursor. Pass `""` to select the operating-system cursor |
| `set_cursor(target: item)` | selects the item's existing sprite and hotspot (an animated item: its current frame and pivot) |
| `get_cursor() -> string` | returns the selected named cursor ID, or `""` for the operating-system cursor or an item cursor |
| `get_cursor_item() -> item` | returns the selected item or a typed null |
| `set_cursor_visible(visible: bool)` | shows or hides whichever cursor is selected in the focused viewport |
| `is_cursor_visible() -> bool` | returns the designer's visibility setting, initially `True` |

### Animated cursors

A cursor declared with `"animation"` and `"clip"` instead of `"image"` and `"hotspot"`
([ResourceFormats.md](ResourceFormats.md#the-game-resource)) plays that clip of a sprite
animation resource:

```json
{"id": "busy", "animation": "Interface/Cursors/busy.anim.json", "clip": "spin"}
```

* **Its hotspot is each frame's pivot**, so frames of different sizes stay anchored on the
  pointer; frames may come from several images (spritesheet pages). The renderer draws the
  current frame at the pointer minus its pivot, in screen space, rounded like a static cursor
  with `pixel_perfect`. Picking and pointer positions are unaffected.
* **It plays from its start when it is selected** after another cursor, the system cursor or an
  item cursor (`set_cursor`, or as the game's `default_cursor`); selecting the selected cursor
  again changes nothing.
* **It runs on its own clock:** advanced once per update, also while the game is paused (a busy
  cursor turns while a menu holds the game), never by drawing. A clip that does not loop holds
  its last frame. A cursor has no behaviour: it has no animation events, operations, channels
  or speed, and the animation natives do not reach it.
* Textures of every image of its frames are loaded when the cursor display is attached, with the
  static cursors' images. A save keeps the playback, and loading goes on from there. Nothing
  pauses, stops or speeds up a cursor's playback, so a save holding such a state is rejected
  ([Snapshots.md](Snapshots.md)).

Tests: `Runtime_CursorResourcesValidateIdentifiersImagesHotspotsAndDefault` (the format),
`Runtime_AnimatedCursorsPlayOnTheirOwnClock` (frames of different sizes and images, selection
rules, item cursors, a clip that does not loop, the pause) and
`Cursor_RestoredAnimatedCursorsGoOnWhereTheyWere` (snapshots, invalid records, the manifest) and
`Cursor_OnlyReachableCursorPlaybackIsRestored` (states a cursor cannot reach, a clip that does
not loop, the pause after a restore).

The game build checks literal IDs in `set_cursor` calls against the cursor declarations.
An unknown ID computed by a script raises an error when passed to `set_cursor`.
Scripts can hide the pointer even in a game with no custom cursor resources. A selection
change preserves the visibility setting. The native cursor resumes its usual behavior
in the letterbox bars, outside the window, without focus, and after the session ends.
An item can supply the cursor while hidden, unpossessed, detached, or also visible in a
scene. Possession changes leave the cursor selection alone. The cursor pass shares the
item's texture with the scene pass and draws above it.

The cursor can be drawn with no active room. Headless sessions can use the script calls
and skip attaching a cursor display.

## Dynamic entity events

Actors take their handlers from their actor script's `actor:` block. Room objects take theirs
from named `object` blocks in room and interface scripts. Items and scenes use their
`item:` and `interface:` blocks. The engine resolves the handler name
at run time and runs the handler with the target as typed `self`, with access to its private
instance variables.

```python
func inspect(target: entity):
	if is_valid(target):
		if not trigger_event(target, "look_at"):
			print("Nothing interesting.")
```

`has_event()` checks availability without executing the handler. It also finds handlers with
explicit parameters. Pass typed arguments after the event name. The runtime validates
their count and types against the selected handler and supplies `self`. An `int` can widen to
`float`, and actor, object and item references can widen to `entity`. A compatible array
argument retains the same storage. An incompatible count or type raises a script error.
A successful handler yields `True` regardless of its own return value. A missing handler
yields `False` immediately.

```python
func use_selected(target: entity, selected: item):
	if not trigger_event(target, "use_with", selected):
		print("I can't use those together.")
```

Direct invocation uses a live entity reference regardless of visibility or interactivity.
The caller chooses the event name and any movement separately. A caller can ignore the
boolean result or use `spawn trigger_event(target, "look_at")` to start an independent
invocation.

The scheduler runs each selected handler for the target's owner (the room for objects and
the actor for actors, and the session for items, interfaces and interface objects). Called global helpers run with that same owner. The caller waits for
the handler's completion token. Cancelling the caller cancels this invocation. Cancelling
the handler, including during room destruction, cancels the waiting caller. A handler error
fails the caller and retains both the target and caller stack frames. Work separately started
by `spawn` follows its normal ownership rules.

## Approaching an entity

`walk_to_entity(character, target)` waits for the character to reach the target's authored
interaction position, then applies the optional final facing. The target can be an actor
or a room object. An offset without a direction keeps the arrival facing. A direction
without an offset turns the character immediately. Omitting both leaves the character
where they are. An actor's active definition comes from its current facing. An unauthored
facing gives it neither a position nor a final direction.

```python
func approach_then_use(character: actor, target: entity):
	walk_to_entity(character, target)
	if not trigger_event(target, "use"):
		print("I don't know how to use that.")
```

[Object offsets](Rooms.md#object-interaction-positions) follow the object's origin.
[Actor offsets](Actors.md#actor-interaction-positions) follow the target actor's position,
facing and effective perspective scale. If an offset places the destination outside the
walkable area, the actor approaches the nearest reachable point.

Each approach uses one completion token. During a walk, the runtime replans when the
interaction position has moved more than four room pixels from the last requested point.
At the route endpoint, it uses the tighter navigation tolerance to check the updated
destination before completing the approach. If
needed, it starts a fresh route under the same token. If the target loses its interaction
position, the walk ends and the current optional direction is applied.

This operation uses live targets regardless of visibility or interactivity. A character
approaching itself is a script error. An item or interface object has no room approach and completes immediately. A replacement walk, explicit stop, caller cancellation
or room destruction cancels the affected approach. Navigation or animation errors fail the
waiting script with its call-site location.

## Combined interactions

`interact(character, target, event)` uses the target's authored approach point and final facing,
then dispatches the named event on the target. It returns `True` after a successful handler.
A missing handler returns `False` after the optional approach, including if the target point
had to be projected onto the nearest reachable location. Use `has_event()` first when the
designer wants to skip the approach for a missing event.

These operations use live targets regardless of visibility or interactivity. Changes to either
flag during the approach leave the interaction running. Item and interface object targets
have no room approach. `walk_to_entity` completes immediately for those targets and
`interact` dispatches their handlers without moving or turning the actor.

`interact` accepts the same typed event arguments as `trigger_event`. The runtime captures
them before movement begins, so changing a selected item variable during the approach leaves
the captured handle intact. Mutations through an array alias remain visible to the handler.

```python
func mouse_pressed(button: MouseButton, position: vec2, target: entity):
	if button == MouseButton.LEFT and not is_interacting(hero):
		if is_valid(target):
			if not interact(hero, target, "use"):
				print("I don't know how to use that.")
		else:
			cancel_interaction(hero)
			walk_to(hero, position)
```

An actor's pending interaction is replaceable. An accepted `interact()` for that actor
cancels the previous pending call and its route. Stopping or replacing the route also
ends its pending interaction. Different actors can have their own pending interactions.

A ready interaction remains pending until dispatch, including when the route has just
arrived or the target only has a final direction. At the end of the scheduler update, after
input handlers have had their turns, the runtime checks the actor, target, and current
interaction pose. A changed target pose may require a further approach. At dispatch
the pending phase and executing phase change together. The target handler runs on its next
scheduler turn. A cancellation before dispatch prevents the named event from running.

An executing interaction continues through subsequent input and through other interactions
started for the same actor. Designers can use `is_interacting()` to decide whether to accept
such input. The query stays true while any linked handler for that actor is executing.
`cancel_interaction()` terminates all pending and executing interactions for the actor.
Their waiting invocations are cancelled. Ordinary walks, standalone `walk_to_entity()`
calls, direct `trigger_event()` calls and independently spawned work retain their own
lifetimes. Room destruction cancels both phases.

## walk_to

`walk_to(hero, vec2(450, 800))` starts a walk and suspends the caller until **that** walk ends.
- **Destination.** Always the nearest reachable point: a destination outside the walkable area,
  or in a disconnected area, becomes the closest point of the actor's own area. Arriving there is
  success.
- **Rejected requests** are script errors and change nothing: the actor cannot walk, stands
  outside the walkable area, has no clip for a needed direction, or the destination is not
  finite.
- **Already there:** returns at once, without suspending.
- **Concurrent walks** use `spawn walk_to(guard, ...)`. There are no non-blocking variants.

Internally each accepted request gets a completion token keyed by its `MovementRequestId`. The
room reports how *that* request ended, when it ends:

| The request ended because | The waiting coroutine |
|---|---|
| it reached its destination | resumes |
| it was stopped (`stop_walking`, `set_position`, `set_direction`, an explicit `play_animation`) | is cancelled ("stopped") |
| another request replaced it (a later `walk_to`, possibly from another coroutine or from C++) | is cancelled ("replaced") |
| the room was left or destroyed | is cancelled ("destroyed") |

Cancellation is normal and is not reported as a script failure.

If the **waiting coroutine** is cancelled, for example because its room was left or a script
called `cancel(task)`, its walk stops where the actor is. This happens only if that walk is
still the actor's current one: a newer walk of another coroutine is never stopped.

## force_walk_to

`force_walk_to(hero, vec2(-60, 820))` walks the actor in a straight line to the destination and
suspends the caller until that walk ends, exactly as `walk_to` does
([Actors.md](Actors.md#forced-walking)).
- **No navigation:** the line goes through obstacles and may start or end outside the walkable
  areas or the room, for entrances from off-screen and exits through an edge. A room needs no
  walkable areas for it.
- **Rejected requests** are script errors and change nothing: the actor cannot walk, the
  destination is not finite or lies beyond ±1048576, or the walk or idle animation has no clip
  for the line's direction.
- **Everything else is `walk_to`'s:** walk speed and perspective speed, direction, the walk and
  idle animations, the outcomes in the table above, cancelling the waiter, the game pause, and
  `spawn force_walk_to(...)` for a walk the caller does not wait for.
- **Afterwards:** `walk_to` needs walkable ground under the actor, so an actor forced off the
  walkable areas walks back with `force_walk_to` (or is placed with `set_position`).
- An approach (`walk_to_entity`, `interact`) is always navigated; a forced walk is never
  replanned.

## Continuous walking

A walk that arrives does not switch to idle at once. The idle animation is pending until the
scripts that the arrival resumed have run in that frame:

```python
func enter_street():
	force_walk_to(hero, vec2(120, 640))   # in from off-screen
	walk_to(hero, vec2(700, 640))         # on across the street, without a pause
	force_walk_to(hero, vec2(1400, 640))  # and out through the right edge
```

- **Chained walks** in the same direction keep one walk playback: no idle frame and no restart
  between the requests (`walk_to` and `force_walk_to` in any order). A request in another
  direction changes the clip as a turn does.
- **Anything else** decides too: an explicit `play_animation` (or `stop_animation`,
  `pause_animation`, …) replaces the pending idle; `set_direction` and an approach's final facing
  settle it in the new direction; `say` and its talking animation work as after any walk.
- **Otherwise** the idle animation is selected after the frame's scripts, before the frame is
  drawn; its clip starts from the beginning in the next update. Until then `get_animation`
  reports the walk animation, which is still the one playing: a script resumed by the arrival
  sees `"walk"`, and `"idle"` from the next frame on.
- **Pausing:** a frozen (pauseable) actor does not move, so it does not arrive. An unpauseable
  actor that arrives during the pause turns idle in that frame even if its waiting script is
  frozen.
- **Timing:** time left over in the update of an arrival does not carry into a request started by
  the resumed script; the new walk starts with the next update.

The runtime settles the pending idles in a `ScriptScheduler::afterUpdate` callback that it queues
in every update with a room, after the room update. So an idle left pending by the scripts
themselves is settled before drawing too: for example, a zero-distance `walk_to` or
`force_walk_to` while the actor walks completes at once. The callback has run by the end of the
frame, so a snapshot boundary never has an idle pending ([Snapshots.md](Snapshots.md)).

## Animated properties

`move_to`, `rotate`, `scale_to`, `fade_to` and `tint_to` change a property of an entity over
time, the way `move_camera_to` moves the camera. Each is a timed operation, not an animation
resource: it has no clips, frames or events, and nothing walks. Every function also takes an
`Easing` as its last argument (`EASE_IN`, `EASE_OUT`, `EASE_IN_OUT`; `LINEAR` without one), and
each waits until its operation is done.

| Function | Targets | Changes |
|---|---|---|
| `move_to(target, position: vec2, seconds: float)` | actor, object, layer, item, interface | the position (`set_position`) |
| `rotate(target, degrees: float, seconds: float)` | actor, object, layer | the rotation, **by** this many degrees (`set_rotation`) |
| `scale_to(target, scale: float \| vec2, seconds: float)` | actor, object, layer, item | the manual scale, both axes or each (`set_scale`) |
| `fade_to(target, opacity: float, seconds: float)` | actor, object, layer, item, interface | the opacity (`set_opacity`) |
| `tint_to(target, color: string, seconds: float)` | actor, object, layer, item | the tint, `"#RRGGBB"` (`set_tint`) |

(Interface objects and layers count as objects and layers. An item is never rotated, and an
interface as a whole has only a position and a group opacity, "Interface fades".)

**Rotation** is a turn, not a destination: `rotate(cook, 720.0, 2.0)` turns the cook clockwise
twice in two seconds, `rotate(cook, -90.0, 0.5)` a quarter counterclockwise. The angle runs
unwrapped from the rotation at the start to start + degrees, and the entity shows it normalized
(0 up to 360, what `get_rotation` returns): crossing zero is no jump, and a whole number of turns
ends where it began. A turn is at most ±1048576 degrees.

**Scale** is the manual scale only (0.001 to 1000 per axis): both axes follow the same progress,
and the perspective scale of a room's scale map multiplies it as always
(`get_effective_scale`). **Opacity** is from 0 to 1 and changes nothing else: an entity stays
visible, interactive and animated; as with `set_opacity`, fully transparent artwork is not
picked. **Tint** is an opaque `"#RRGGBB"`; each channel is rounded from the start and the
destination at the current progress (never from the previous frame's colour), so it ends
exactly on the colour. The rounding is in integers: the progress as a 32-bit fraction
`P = floor(progress · 2³²)`, the channel `from ± round(|to − from| · P / 2³²)` with halves away
from the start, so rising and falling channels round alike, and every build gives the same
colour (`#030303` to `#000000`, five sixths of the way: `#010101`). The light map is the room's and stays apart: `get_tint` returns the tint
alone.

**Values.** The position is the one `set_position` takes: room coordinates for room entities,
virtual-screen coordinates for an interface (its origin), for its objects and layers and for
items placed in it. With `t = elapsed / duration`, every value is
`start + (destination − start) · ease(t)` (the camera's easings, "The camera" above), computed
in double precision from the value when the operation began, never from the previous
frame's. Each product that meets a sum, in the easing and here, is one fused multiply-add
(`std::fma`, correctly rounded everywhere), so every compiler and processor computes the same
bits and a save restores on any platform. So the frame rate does not change where the entity is at a given time, and the
operation ends exactly at the destination, never beyond it.

**Requests.** The duration is from 0 to 3600 seconds. The whole request is checked before
anything changes: the target must exist (in the active room or a loaded interface, or an
item, of a kind the function takes), and the destination must be valid for its setter (a
position within 1048576 pixels of the origin, the ranges above). An invalid request is a script
error, and an operation in progress goes on. A duration of 0 sets the value at once, like the
setter, and returns without suspending.

**One operation per entity and property.** An entity can move, turn, scale, fade and change
colour at once, each with its own duration and easing, while it walks or plays animations on
any channel. A new operation of the same entity and property starts from the current value and
replaces the one in progress; the replaced caller is cancelled ("replaced") and does not
continue. Cancelling the waiting coroutine stops the property where it is, and the cancellation
of a replaced caller never touches its replacement. The setter of the property
(`set_position`, `set_rotation`, `set_scale`, `set_opacity`, `set_tint`) ends its operation
(its caller is cancelled); the others go on.

**Walking.** `move_to` of an actor stops its walk (the walk's caller is cancelled "stopped",
and so is an approach of `walk_to_entity`) and the actor turns idle as after any stopped walk.
It also ends ("stopped") every interaction of the actor with a room target that has not reached
its handler: one still approaching, and one that arrived and waits for its handler to start
(even in the same update). A handler that already runs goes on, and so does an interaction with
an interface object or an item, which waits for no position. During the operation, the actor's facing and animation stay as they are: it
slides in a straight line, through obstacles and outside the walkable area if the destination
is there, and nothing is navigated. A walk that starts (`walk_to`, `force_walk_to`,
`walk_to_entity`, an interaction's approach, or an approach replanned for a moving target)
replaces the operation ("replaced") and walks from where the actor is. Depth lines move with
their layers; an explicit depth stays.

**Each update**, after the room moved its actors and before the camera follows them, each
operation advances by the frame's time, unless its target is frozen: a pauseable entity or
interface stops while the game is paused, and no time is counted, so nothing catches up after
the resume. The operation follows its target, not its caller: an unpauseable target goes on
(and can complete) while its paused caller waits, and the caller continues after the resume.
The pauseability is read at every update, so an entity made unpauseable during a pause moves on,
and one made pauseable stops. An operation started during a pause (by an unpauseable caller)
for a pauseable entity waits from its start; one of 0 seconds applies at once, as the setter
does. `pause_animation` has no effect on operations. A completed operation's caller continues in the
same frame, as with the other operations (record, deliver, execute).

**Ending with the entity.** Leaving the room (a transition, entering a room, restarting, ending
the session) cancels the operations of the room's actors, objects and layers ("destroyed");
operations of interfaces, their objects and layers, and items go on in the next room. Unloading
an interface cancels its operations and those of its objects and layers, and the operations
of the items placed in it (those return to the origin when the interface detaches them).
Ending the session cancels everything.

```python
# A crate slides off a ledge while the hero waits; the menu slides in.
func push_crate():
	move_to(get_object("crate"), vec2(640, 420), 0.6, Easing.EASE_IN)
	play_sound("thud")

# A ghost spins twice while it fades, and glows.
func vanish(ghost: actor):
	spawn rotate(ghost, 720.0, 1.5, Easing.EASE_IN)
	spawn tint_to(ghost, "#80FFC0", 0.5)
	fade_to(ghost, 0.0, 1.5)

func open_menu():
	set_position(menu, vec2(-300, 0))
	set_visible(menu, True)
	move_to(menu, vec2(0, 0), 0.4, Easing.EASE_OUT)
```

## Animation operations

`play_animation(target, name)` changes the logical animation on base, and
`play_animation(target, name, channel)` on a declared channel
([Animation.md](Animation.md#playback-channels)); both return an `operation` for the resulting
**playback**. They do not suspend. An unknown channel is a script error.
- **Same playback.** If the clip was already playing or paused, the playback continues (the
  player's same-clip rule), and the same operation is returned.
- **New playback.** Otherwise a new playback, and a new operation, starts.
- **Identity** is the entity, the channel and that channel's playback generation
  ([Animation.md](Animation.md#playback)), not the animation name. Playbacks on different
  channels are different operations, and ending one never touches another.

**Playback speed** (Milestone 4.10 Part III, [Animation.md](Animation.md#playback-speed)):

| Function | Notes |
|---|---|
| `get_animation_speed(target: entity) -> float`, `get_animation_speed(target, channel: string)` | base, or a channel; 1.0 until changed |
| `set_animation_speed(target: entity, speed: float)`, `set_animation_speed(target, speed, channel: string)` | 0.001 to 1000; anything else is a script error |

The channel comes last, as in `play_animation(target, name, channel)`. Speed belongs to the
channel: it stays for every later animation there, until it is changed again, and it never
restarts, pauses or replaces the playback. Speed is not coupled to walking speed. A static room
object or layer refuses it like the other controls; a static item keeps the documented no-op
(`get_animation_speed` returns 1.0); an animated item has speeds like an object.

```python
func hurry(cook: actor):
	set_animation_speed(cook, 1.5)            # Base: walking and idling at 1.5x.
	set_animation_speed(cook, 0.5, "gesture") # The gesture channel at half speed.
	wait(play_animation(cook, "wave", "gesture"))
```

How the playback ended, as the room reports it:

| The playback | Waiters of the operation |
|---|---|
| finished (a non-looping clip reached its end) | resume, even if another playback started before publish |
| ended unfinished: another `play_animation` on its channel, `stop_animation` of its channel, a walk's automatic walk/idle clip (base), a direction change selecting another clip (base) or finding none (another channel) | cancelled ("replaced") |
| the room was left or destroyed | cancelled ("destroyed") |
| is paused | still waiting (pausing neither completes nor cancels) |

- **Looping animations** never complete, so waiting for one is a script error ("animation 'spin'
  loops, …"). The animation itself keeps running.
- **Several waiters.** Any number of coroutines may wait for the same operation.
- **Cancelling a waiter** removes its subscription and never stops the animation.
- **Retained outcome.** An operation keeps its outcome after later playbacks: waiting for a
  finished playback returns at once, even if another animation plays now.
- **No history.** A record nobody can observe any more (no script value, no waiter) is dropped at
  the next publish.

## Animation events

A clip's [animation events](Animation.md#animation-events) start handlers of the entity that
plays it: an event named `footstep` calls `footstep()` in the entity's behaviour.

```python
actor:
	func footstep():
		play_sound("Audio/step.wav")

	func reach_handle():
		play_animation(get_object("door"), "open")
```

- **Who handles them.** Actors and objects, in the room or in an interface, through their
  behaviour scripts (as `trigger_event` reaches them). Scenery layers have no behaviour: their
  events are ignored. A missing handler is ignored, like any event nobody handles.
- **No parameters.** Handlers take none. One that declares parameters cannot be started: the
  script host logs it, and the game goes on.
- **When.** Events are recorded while the room and the interfaces update, in the order they
  happen ([Animation.md](Animation.md#animation-events)), and `publish()` starts their handlers
  in that order, before delivering the outcomes of that update: an event on the last frame of a
  clip is started before the waiters of the playback's finish are resumed. All of them then run
  in the frame's script update in start order (ScriptScheduler.h), so a coroutine that was
  already waiting for the playback runs before handlers started in that update.
- **Ordinary coroutines.** A handler may wait, play or stop animations (also the one that
  reached it: the events it had already passed are still delivered), walk, speak or change
  rooms. Its events are delivered even if the playback was replaced or finished after passing
  them, as long as the entity still exists. An entity destroyed meanwhile (the room was left)
  receives none: its pending events are dropped.
- **Limits.** At most 1024 events per channel and update, and 4096 in all per update; the rest
  are dropped with one logged warning per update. Only extreme speeds on very short clips get
  there.
- **Saving.** Events are recorded and delivered within one update, so none are pending between
  frames. Started handlers are ordinary coroutines in the snapshot, and a playback whose start
  has not been reached yet keeps that ([Snapshots.md](Snapshots.md)), so a restored game reaches
  the same events as the uninterrupted one.

## How movement and animation interact

| Call | Walk | Playback operations |
|---|---|---|
| `walk_to`, `force_walk_to` | replaces the current walk (its waiter: "replaced") | the walk clip replaces the current playback, unless the same clip continues ([Continuous walking](#continuous-walking)) |
| `stop_walking` | stops (waiter: "stopped") | idle replaces the walk clip |
| `set_position` (actor) | stops (waiter: "stopped") | idle replaces the walk clip |
| `set_direction` | stops, if it succeeds | replaced if the clip changes |
| `play_animation` (actor) | stops, if it succeeds (the explicit animation wins) | a new playback, unless the clip continues |
| `stop_animation` | unchanged: an actor may walk with its animation stopped | replaced |
| `pause_animation` / `resume_animation` | unchanged | unchanged (same playback) |
| any of these with a channel other than base | unchanged | only that channel's playback |

These are the actor contract of [Actors.md](Actors.md#movement), unchanged. The adventure layer
only reports the outcomes.

## Authoring the ActorDemo interface

ActorDemo is a `GameSession` host plus engine debugging tools (the G overlay and actor
inspection). Everything about the game's lifecycle is scripted: the
[game script](../../Applications/ActorDemo/Assets/Scripts/Game.sch)'s `start_game()` starts the
music and fades in a non-persistent main menu. New game shows the persistent verb bar and calls
`change_room(courtyard, Transition.FADE)`. The doors are ordinary objects used as entry points:
a door's `use` handler plays its opening animation, spawns a line of speech and calls
`change_room(target, entry)`, so the animation and the line carry on into the fade-out. Each
room's `init()` calls `place_at_entry(hero)`, which stands the hero at the entry door's
interaction position. Esc loads and fades in the pause menu (Resume, Restart, Quit) and pauses
the game; the menu is `"pauseable": false`, so its fade and buttons work, and so does the
courtyard's beacon, an animated object that keeps flickering. I and Shift+I capture a thumbnail
and show it on the objects of a preview panel (also unpauseable). Tab and R are script shortcuts
that call `change_room`. `--auto` starts the global `auto_tour()`, which the smoke test uses to
visit every room; it pauses the game itself, so it runs its steps in a coroutine it makes
unpauseable with `set_pauseable(tour, False)`. The game's [global interface script](../../Applications/ActorDemo/Assets/Scripts/Interface.sch)
chooses its verb and uses the captured target and position to call `interact` or `walk_to`. It updates the cursor on hover or on a verb change and uses `is_interacting`
to decide when to accept another click. With Walk selected, a click calls `walk_to`.
During an approach, a new interaction for the same hero replaces the pending one.

The [courtyard resource](../../Applications/ActorDemo/Assets/Rooms/Courtyard.room.json)
places the fan and authors where the hero should stand and face. Its
[room script](../../Applications/ActorDemo/Assets/Rooms/Courtyard/Courtyard.sch)
can focus on the response:

```python
object fan:
	func use():
		if get_animation(self) == "spinning":
			play_animation(self, "idle")
			print("fan: off")
		else:
			play_animation(self, "spinning")
			print("fan: on")
```

The game script calls `interact(hero, fan, "use")` for an ordinary click. Its F shortcut
calls `trigger_event(fan, "use")` and stays put. The rectangular plate uses `set_position`
to move its hit area between two painted spots. The moving gardener's event and its
directional approach offsets come from the actor script and resource.

The [inventory script](../../Applications/ActorDemo/Assets/Scripts/Inventory.sch)
lays out possessed items on the modal bag scene when `inventory_changed()` runs. The input
script gives the open bag first refusal, so an empty click can close the bag without issuing
a walk. Picking a possessed item gives the game its item handle. The script temporarily hides
the item from the bag and passes the same handle to `set_cursor`. Using the item on a target
restores its visibility before calling `interact(hero, target, "use_with", tool)`. The local
`tool` still refers to the selected item when the room handler receives it after the approach.

The [key's item script](../../Applications/ActorDemo/Assets/Items/Key.sch) receives another
`item` in `combine_with`. The demo exchanges two possessed items for one persistent item.
The script also keeps a purse amount and calls `set_name` on a single coin item when
the amount changes. Its snapshot stores the ordered inventory and that amount independently:

```python
var inventory_snapshot: array[item] = []
var purse_snapshot: int = 0
var purse: int = 0

func capture_inventory():
	inventory_snapshot = get_inventory()
	purse_snapshot = purse

func restore_inventory():
	set_inventory(inventory_snapshot)
	purse = purse_snapshot
	set_name(coins, str(purse) + " coins")
```

The [game resource](../../Applications/ActorDemo/Assets/ActorDemo.game.json) declares the named
cursors, the item registry, the room transition (a 0.4 s black fade), the persistent verb bar and
coin, and the non-persistent bag, main menu and pause menu. The [play checklist](ManualTesting.md#actordemo)
shows how to exercise the menus, doors, interfaces, room changes and item workflow.

## Tests

`Tests/Adventure/AdventureTests.cpp` (headless, real `ScriptHost`, scripts compiled with the
interface) covers:
- the interface and its binding agreeing;
- the Direction table;
- lookups, null and expired references;
- every state native and its validation, with rejected requests changing nothing;
- `walk_to`:
  - suspension and arrival;
  - nearest reachable destinations;
  - already-there;
  - stopping, replacement and repositioning;
  - concurrent walks with spawn;
  - cancelling a walking coroutine;
- animation operations:
  - immediate return and waiting;
  - looping errors;
  - stop and replacement;
  - pause and resume;
  - several waiters;
  - cancelling a waiter;
  - locomotion replacing a playback;
  - outcomes retained after later playbacks;
- the camera;
- leaving the room cancelling its operations, with every token reclaimed;
- completion recorded at the source:
  - walk A arrives and C++ starts walk B before publish: A's waiter resumes;
  - the same for a finished playback followed by another;
- record and deliver separated (a stop is seen by the same coroutine at once, by suspended
  waiters at publish);
- destroying the active room, or the context, without detaching first;
- 20 000 spawned coroutines reclaimed, with bounded scheduler storage;
- the ActorDemo game, compiled by the game build and run by an `AdventureRuntime`: the courtyard
  walkthrough, real game input scripts, repeated room replacement and the garden walkers;
- the ActorDemo's scripted lifecycle through a `GameSession`: the main menu, doors as entry
  points (the door animation and a speech line carrying into the fade-out), music across rooms,
  the Tab and R shortcuts, the faded bag, the pause menu, restart (preferences kept, state reset)
  and quit.

`Tests/Adventure/RuntimeTests.cpp` (headless, a game of global, room and actor scripts compiled
by the game build) covers the game session:
- source discovery (each source once, conflicts) and the game resource's validation;
- globals that persist while rooms are destroyed and recreated, global functions of an inactive
  room;
- room, object and actor variables: per instance, reset with the room;
- `init` seeing every entity;
- coroutine ownership: room- and actor-owned global functions cancelled with the room, session
  coroutines surviving;
- old references staying invalid after a room is recreated;
- a new session starting afresh after one ended with suspended coroutines and a pending walk;
- natives without a session, a second session, unknown rooms, a missing or broken program.
- forced and continuous walking (`Runtime_ChainedWalks…`, `Runtime_WhatFollowsAnArrival…`,
  `Runtime_ForcedWalksRespectTheGamePause`, `Runtime_ApproachArrivalsEndIdle…`): the four chains
  of `walk_to` and `force_walk_to` keeping one walk playback frame for frame, the terminal idle
  before drawing, waits, explicit animations, zero-distance and rejected requests, `spawn`, the
  pause with pauseable and unpauseable actors, and approach arrivals;
- game pausing (`Pause_*`): pause contexts and inheritance, what freezes, animation phases kept to the fraction of a timeline frame, and voices held from the `pause_game()` call;
- thumbnails (`Capture_*`, with `FakeRenderer`): the size rule and the `"thumbnail"` setting,
  delivery after the next frame in request order, one render for several requests, no cursor in
  the capture, a frozen waiter continuing after the resume, cancelled, failed, invalid and
  too many requests, and restart. `RenderingTests` checks the OpenGL read-back (orientation and
  straight alpha); `CoreTests` the un-premultiplying and the area average.
- dynamic images (`Images_*`): the anchor of static, animated, text and artless objects, explicit
  sizes, measurements, the animation and text going on underneath, invalid requests keeping the
  current image, picking by the image's alpha (room and interface objects) and by an authored
  area, one texture for an image on several objects, and images released with their room while a
  persistent interface keeps its own.

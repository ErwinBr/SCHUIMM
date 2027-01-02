# Manual integration testing

EngineDemo is the per-platform integration test. Automated parts run with `--self-test`; the rest
needs a person at the machine.

## Automated: `EngineDemo --self-test [--screenshot out.ppm]`

Runs 30 frames, then checks, in order, and logs `PASS`/`FAIL` for each step:

1. **opengl-context**: core profile, version ≥ 3.3.
2. **scene-assets**: the scene loaded its textures (9, through the texture cache), its five
   render targets and two fonts (glyph atlas pages), with no missing glyphs. If an audio device
   is open, a chime is played. Without one, the log says audio was not exercised; that is a
   warning, not a failure. The pixel transition is switched on for the next steps.
3. **resize**: `setSize(960×540)`, the size is reported back and a resize event arrives.
4. **fullscreen-enter** and **fullscreen-leave**: state and event round-trip.
5. **vsync**: frame rate with the swap interval at 0 versus 1 (the transition is switched off
   again first). It passes if "off" is more than 20 % faster; if the driver or compositor forces
   sync, this is a warning, not a failure.
6. **scene-render**: the last frame drew more than 100 quads in at least one draw call and switched
   render targets at least four times (world and minimap targets).
7. Optional screenshot of the composited back buffer (PPM), then clean shutdown.

Exit code 0 means all steps passed. The screenshot is inspected for the scene:
* the meadow background and the cobblestone road (a repeating texture);
* trees, a rock and flowers with transparent edges and soft shadows;
* the player in front of the road;
* the help panel (sized to its text), the minimap with the camera frame and the status panel;
* the Western European sample line "Café crème, naïve Noël, Ñandú, Größe, garçon, €5", rendered
  with correct accents and kerning.

## Manual checklist

Start `EngineDemo` normally and check:

| # | Check | How |
|---|---|---|
| 1 | Window opens with the scene | as described above; log shows `Scene loaded` and `Audio device started` |
| 2 | OpenGL version | log line `OpenGL version: …`, `Context: x.y core profile` |
| 3 | Walking and camera | WASD/arrows move the player smoothly; the camera follows with easing, stops at the world edges, and the minimap frame follows; Shift runs |
| 4 | Click to walk | clicking a point (also after zooming, resizing or in fullscreen) walks the player exactly there |
| 5 | Layer order | walk above and below trees and houses: the player is hidden behind objects lower on screen and in front of higher ones; flowers sway (rotation around their base) |
| 6 | Zoom | Q/E and the wheel zoom smoothly between 0.75× and 3×, 0 resets; UI and minimap stay fixed while the world and the shop signs scale |
| 7 | Render targets | Tab: the world dissolves into big pixels and dims; Tab again returns; the UI stays sharp |
| 8 | Text | accents in the sample line and the signs ("Bäckerei «Zoë»", "Café & Crêperie"); F1 hides/shows the help |
| 9 | Audio | Space plays a chime (rapid presses overlap); footsteps while walking; N pauses/resumes the ambience; −/= change the volume shown in the status line |
| 10 | Modifiers left/right | LeftShift vs RightShift etc. logged separately with `--verbose` |
| 11 | Layout independence | with AZERTY active, the physical "Q" key still zooms out (the US position) |
| 12 | Resize | drag the border: content stays letterboxed and keeps animating during the drag (Windows/macOS) |
| 13 | Fullscreen | F11 / Alt+Enter (and Ctrl+Cmd+F on macOS) in and out; window position and size restored |
| 14 | VSync | press V: FPS jumps from the display rate to hundreds or thousands, and back |
| 15 | Minimise | log shows `Suspended`, CPU drops to ~0 %, the ambience stops; restore shows `Resumed`, the ambience continues, no animation jump |
| 16 | Focus | hold a walking key and Alt-Tab/Cmd-Tab away: the player stops; `Window lost focus` |
| 17 | Close | window close button, Alt+F4 (Windows), ⌘Q (macOS): log ends with `Audio device stopped`, `Clean shutdown, exit code 0` |
| 18 | HiDPI | on a scaled display the scene is sharp (nearest scaling) and the framebuffer size in the title is the pixel size |

## ActorDemo

Run `ActorDemo` from the build's executable directory and watch the console for responses.
The game starts with its main menu (`start_game()`): it fades in over a black screen with the
courtyard's music, and the verb bar is hidden. **New game** fades the menu out, shows the verb bar
and fades into the courtyard; **Quit** ends the application. Use **Z** to fit the courtyard in the
viewport so both the balcony and the chest are visible from the starting position. The **mouse
wheel** adjusts the zoom gradually.

### Rooms, doors and menus (Milestone 4.7)

Everything below is scripted (`Scripts/Game.sch`, the room scripts, `Scripts/MainMenu.sch`,
`Scripts/PauseMenu.sch`); the C++ host is a `GameSession` plus the engine's debugging keys.

1. **Doors.** The courtyard's door (top left, in the corridor) leads to the kitchen; the kitchen
   has a door back (left) and one to the garden (middle); the garden's door (right) leads back.
   **Use** a door: the hero walks to it, the door swings open while the room fades to black, and
   the hero's line stays on screen during the fade (the room fade never covers speech or the
   interfaces). In the kitchen the hero stands in front of the door it came in by, facing south.
2. **Music** plays on across rooms: the courtyard's theme continues from the menu into the
   courtyard and garden, and crossfades into the kitchen's.
3. **Tab** fades to the next room (courtyard, hall, garden, kitchen, street); **R** enters the current
   room again at once.
4. **B** loads the inventory (a temporary interface) and fades it in; **B** or **Close** unloads
   it. Its `init()` places the items again, the selected item stays on the cursor.
5. **Esc** fades in the pause menu (Resume, Restart, Quit) with a clang, and pauses the game:
   walks, animations (the lamp at the left edge of the courtyard), speech, sounds and room
   scripts stop where they are; the music plays on, and the beacon on the courtyard's north wall
   (`"pauseable": false`) keeps flickering. Clicks only reach the menu. **Resume** (or Esc) lets
   everything continue from where it stopped. **Restart** starts the game again from the main menu:
   the score, the inventory and the rooms start afresh, the music and effects volumes (**N**,
   **E**) and the speech settings (**A**, **T**) are kept. **Quit** ends the application.
6. **I** captures a thumbnail of the game (160 × 90, without the cursor) and shows it in the
   preview panel at the top left, large and small; **Shift+I** captures into a 96 × 96 box
   (96 × 54) and replaces both. The panel's text names the size. Press I while paused: the
   capture shows the paused game, and the panel works. **Close** resets the objects and unloads
   the panel. Hidden interfaces and debugging aids (G) are not in the capture.
7. Look closely at a fading menu or the inventory: the panel, its text and the items fade as one
   layer (text outlines do not show the panel through them).

| Input | What to check |
|---|---|
| **Left-click** with the Walk verb | The hero walks around the fountain, turns at corners and idles on arrival. Click the balcony to walk to the nearest reachable point. Click again while walking to redirect the hero. Letterbox clicks are ignored. |
| **Right-click** or **C** with an empty hand and the bag closed | Cycles Walk, Look, Use and Talk. The console names the current verb. The arrow becomes a cyan diamond over a target for Look, Use and Talk. |
| **Look** at the chest | Pick the chest's sprite and walk to its authored point beside it. The handler describes the brass latch. |
| **Look** at the middle painted window | The window is clickable within its chamfered polygon. Its point lies above the accessible floor. The hero walks to the nearest reachable point, faces the window and describes it. |
| Quickly **Look** at the chest, then the window | The first approach is replaced and only the window handler runs. |
| **Use** the fan | The hero approaches the animated fan, faces it, and toggles it. The first use awards ten points after a short wait. Click another target during that wait to check the game's choice to ignore input while the handler runs. |
| **F** | Calls the fan's `use` event directly. The fan toggles without starting an approach. |
| **Use** the chest | The hero approaches it and the console prints “I don't know how to use that.” |
| **M** | Moves the invisible rectangular hotspot from one painted plate near the hero's starting position to the other. Hover or Look at each plate to check which is active. Using the active plate also moves the hotspot. |
| **Talk** to the moving gardener | The hero adjusts its approach as the gardener walks and turns, then the gardener answers after a short wait. |
| **Hover** over the courtyard lamp | The lamp stays visible and animated while the pointer uses the default arrow. The decorative scenery layers (columns, fountain, crates) do not offer actions. The front crate lets clicks through its artwork. |
| **S** | Explicitly cancels the current interaction and stops a walk. |
| **P** | Starts the courtyard walkthrough. Watch the hero walk to the reachable point below the balcony, press the button and set the fan spinning. The camera zooms in and back while the gardener changes patrol. Press P again to restart or left-click to interrupt. |
| **G** | Shows walkable polygons, visibility edges, current paths, and requested and resolved approach points. |
| **Tab** / **R** | Leaves or re-enters a room (scripted, through `change_room`). The hotspot and fan reset for each visit, and the score and visit totals carry over. |

In the hall and garden, the player controls the `visitor` (a walker, which cannot walk), so
Look and Talk act on the walkers without an approach. The walkers (the visitor, the guards and
the garden's `groundskeeper`) track individual looks and conversations, wave, and award points.
In the garden, the lamp is visible after the courtyard fan has been fixed.

The demo's scripts name entities by their ids (`hero`, `fan`, `brass_key`, `verb_coin`), so every
id is unique in the game. The verb buttons are `verb_walk` … `verb_talk` and `verb_bag` on the verb
bar, `coin_walk` … `coin_talk` on the verb coin, and the bar's status light is `status_lamp`.

### Inventory and persistent interfaces

1. In the courtyard, click **Use** in the top bar. Click the brass key and the coil of cord
   on the path to the right of the hero's starting point. The hero walks to each pickup
   and the room sprite disappears. Both items appear in the bag.
2. Click **Bag** or press **B**. With the bag open, click the chest or any empty area.
   The script closes the bag and consumes the click. The hero stays put.
3. Reopen the bag and click the brass key. The bag closes and the key becomes the cursor.
   Press **B** while holding it to see its place in the bag empty. Right-click to restore
   the key to the bag and restore the named cursor.
4. Select the key again, press **B**, and click the cord. The bag now contains a tethered
   key. Select it and click the chest on the right side of the courtyard. Use **Z** to
   fit the room if the chest is offscreen. The hero approaches the latch before the
   console reports the chest opening and the purse gaining three coins.
5. Open the bag and click **Save**. Press **Tab** to go to the hall, then open the bag again
   (a room change closes it: it is a temporary interface). The verb bar and its pulsing status
   light stay in place. Click **Spend**
   three times and check the console for the new display names. The coin disappears at
   zero. Click **Load** to restore the inventory contents, their order and the purse
   amount. This snapshot covers those values for the current session.
6. Close the bag with **Close** or **B**. Press **Q** to open the contextual verb coin
   at the pointer. It draws above the bar where they overlap. Click a verb on it or
   click a visible room target outside the controls to check that the coin allows
   room picking. **Q** also closes it.
7. Return to the courtyard with **Tab**. The pickups remain gone. With **Look** selected,
   hover over the edges of the plaque behind the left balcony column, then over its
   center. The plaque is selectable at its sides. With **Walk** selected, click the
   column over the plaque's center at floor height. The hero walks toward the clicked
   point even though the column layer blocks the plaque. The inventory tray's front lip layer also
   occludes the bottom of the tethered key sprite.

### The kitchen: speech, conversations and audio

Go through the courtyard's door, or press **Tab** three times, to reach the kitchen. Run with
sound.

1. On entry the courtyard's music crossfades into the kitchen's over two seconds, the radio hums
   quietly from the left, and a narration line appears near the top. Walking from the courtyard
   to the garden and back never restarts the courtyard's theme; the hall keeps whatever plays.
2. Hover over the cook, the stove and the radio: the verb bar's status line names them
   ("talk to cook"). Interface buttons and inventory items add no name.
3. **Talk** to the cook. The hero's and the cook's lines are voiced (babble), outlined and
   coloured (blue, gold); the cook's mouth moves while it speaks and stops with the line. During
   the conversation a click skips the current line, and clicks on the room or the verbs do
   nothing.
4. The dialogue panel shows four replies; the long first one wraps and pushes the others down.
   The reply under the pointer turns yellow. Clicking quickly twice on a reply answers it once.
5. "Have you seen my keys?": the cook talks while it walks to the window (its walk animation, not
   the talking one) and back. "What's cooking?": the cook starts stirring in the middle of its
   line and keeps stirring after it; the clang sounds before the question; answering "Yes,
   please!" shows the next line higher up (a runtime speech offset). "What's on the radio?": the
   radio's long forecast wraps and stays inside the left screen edge, the cook comments while it
   plays, and the announcement replaces the forecast.
6. Pick up the brass key in the courtyard and come back: the topics now offer "Which door does
   this key open?". **Use** the cook for the sequential version of the chat.
7. Keys: **A** switches to manual advancement (lines then wait for a click or **K**, voiced
   lines too); **T** cycles text and voice, text only and voice only (a line without a recording
   still shows its text); **N** and **E** step the music and effects volume (1, 0.5, 0); **X**
   pauses and resumes the music, including a crossfade in progress.
8. Use the radio to pause and resume its hum. Leave the kitchen in the middle of a conversation:
   the dialogue closes, the hum stops, the music plays on, and clicks behave normally again.

`Adventure_TheDemoKitchenConversations` drives the same scripts headlessly.

### The street: scenery layers (Milestone 4.9)

Tab from the kitchen leads to the street (`Rooms/Street.room.json`, `Rooms/Street/Street.sch`);
its door goes back to the courtyard. The room is 1280 x 440 and the camera follows the visitor,
so walk from one end to the other and watch the layers:

* **Parallax.** The sky (parallax 0.1, zoom factor 0.2) and the mountains (0.3 across, 0.15 down,
  zoom factor 0.5) move more slowly than the houses; the lamp post in front (1.3, zoom factor
  1.4) moves more quickly. Walking to the back and front of the plaza moves the camera a little
  vertically: the mountains move less down than across. The dark frame around the screen
  (parallax 0, zoom factor 0) never moves.
* **Zoom.** **U** zooms the camera in to 1.6 and out again, **Z** to 0.67: the sky and mountains
  grow and shrink less than the street, the lamp post more, the frame not at all.
* **Depth.** The ghost (a tinted, translucent mover) walks behind the market stall and then in
  front of it; its side runs back diagonally, so the ghost passes behind it there too (a depth
  line with three points). Walk the visitor behind and in front of the diagonal railing (a
  two-point depth line). The tree stands at a fixed depth: in front of the visitor below its foot,
  behind above it.
* **Picking.** With the camera near the middle of the street the lamp post covers the coins: a
  click on the post finds nothing, while the coins' visible edge is still clickable; the fog over
  them never stops a click. Pick the coins up with **use**. The inn sign is rotated: look at it
  and use it where it is drawn (using it straightens it).
* **Keys.** **H** moves the stall forward and back (its depth line moves with it), **J** puts the
  tree in front of everyone and back, **L** cycles the fog (tinted and faint, white and thick,
  hidden), **O** flattens the mountains onto the houses (parallax 1, zoom factor 1) and back,
  **Y** turns the inn sign by 15 degrees, **W** flips the pennant horizontally and the old sign
  vertically (it is authored upside down), **D** pauses and resumes the flag. Each key prints the
  street's state (`street: ...`).
* **Saving.** Change several of them, save (F5), change them again, load (F9): every layer,
  object and actor is back as saved, the flag paused or waving as it was.

### The street: the camera (Milestone 4.9 Part III)

The street's camera (`"camera"` in `Street.room.json`) follows the visitor with smoothing 4 and
a dead zone of 80 x 40 virtual-screen pixels either side of the centre. Each key below prints
the street's state and the camera (`street: camera ...`).

* **Following.** Walk the visitor a little: within the dead zone the camera stays put; when the
  visitor leaves it, the camera catches up smoothly until the visitor is on the zone's edge.
  **G** cycles: at once, smoothly, at once with the dead zone, smoothly with it. At once, the
  camera sticks to the visitor; with only a dead zone it moves in steps. **-** halves and **=**
  doubles the smoothing (from 0, **=** gives 1): watch the lag shrink and grow. Zoom in with **U**:
  the dead zone keeps its size on the screen.
* **Easing.** **V** glides the camera to the far end of the street and back with the next easing
  (`LINEAR`, `EASE_IN`, `EASE_OUT`, `EASE_IN_OUT`, printed), then follows the visitor again. At
  the right end the camera stops at the room's edge and still ends on time. Press **V** again
  while it glides: the new glide starts from where the camera is.
* **Cinematic.** **9** sends the courier round and follows it while zooming in (`EASE_OUT`),
  then moves to the middle of the street while zooming out at the same time (both
  `EASE_IN_OUT`), prints `street: cinematic over, camera (640.0, 220.0) zoom 1.0 ...` and follows
  the visitor again. **9**, **V** or Esc (pause) in the middle: a new one replaces it from where
  the camera is; the pause freezes it.
* **Saving.** Press F5 in the middle of a glide or the cinematic and F9 later: the camera continues
  from the same point along the same easing, and the cinematic ends as before.

### The street: light, perspective and walking (Milestone 4.9 Part II)

The street has three light maps (`day`, the default, `dusk` and `night`) and a texture scale
map (`Rooms/Street/slope-scale.png`: the street gets nearer downwards and slopes up to the east).

* **Light.** **1** day, **2** dusk, **3** night, **0** no light map. The visitor, the ghost, the
  courier, the inn sign, the stall and the plank take the light where they stand; the sky, the
  mountains, the houses, the fog and the lamp post stay as painted. At night walk the visitor
  towards the lamp post: it turns from moonlight blue to the lamp's warm yellow. Move the
  camera and zoom (**U**, **Z**): the light stays where it is in the room.
* **Who takes part.** **4** switches the inn sign's light on and off, **5** the visitor's. **7**
  cycles the visitor's tint (white, rose, green): the tint and the light multiply, so rose at
  night is a dim violet, and with **0** the tint shows as it is.
* **Perspective.** The visitor and the ghost grow as they come down the street, and a little
  as they go east. The plank on the cobbles (by the east end) is scaled by the map too; **6**
  turns that off (it jumps to its painted size) and on again. Its picking follows what is drawn.
* **Forced and continuous walking.** **8** sends the courier round: it comes in from beyond
  the left edge (`force_walk_to`, off the walkable area), walks across the street (`walk_to`)
  and leaves through the right edge (`force_walk_to`) without stopping: one walking animation,
  no idle frame at either hand-over. A second later it comes back from the right and walks to
  the railing, where it ends idle (`street: the courier is back`). Press 8 again during the
  round to start over.
* **Saving.** Press **3** and **8**, and F5 while the courier is coming in; let it go on, then F9:
  the street is at night and the courier is mid-entrance again, still forced, and finishes the
  round. Each key prints the street's state, now with the light map, the sign's and visitor's
  light, the visitor's tint, the plank's scale and whether the courier walks.

### Sprites, pages and frame rates (Milestone 4.10 Part I)

The cook's art is one spritesheet on two texture pages (`Actors/Cook/cook.sprites.json`:
`cook_1.png` holds the even columns of the drawn sheet, `cook_2.png` the odd ones; a grid on
each, an unused cell, and trimmed talking sprites with their own pivots). Its walks, talking and
stirring change page with every drawing, and the walks start on the second page; the mover uses
one regular grid, the walker packed rectangles, and the lamp, fan, door and flag standalone
images ([Sprites.md](Sprites.md), [Animation.md](Animation.md)).

1. In the kitchen, ask "Have you seen my keys?" and watch the cook walk to the window and back
   in every direction: no flicker, jump or wrong frame when the page changes, the feet stay on the
   ground point (the trimmed talking frames too: the body does not shift when the mouth opens),
   and the westward walk (east mirrored) is placed like the eastward one.
2. Hover over the cook while it walks and stirs: it is picked exactly on its visible pixels, on
   both pages.
3. Timing is that of earlier builds: the cook's walk is 6 FPS with every drawing held 13
   timeline frames (about 2.2 s per drawing), the mover and the flag 15 FPS on twos, the walker's
   wave 15 FPS ending on a longer hold, the lamp and the door 60 FPS. Nothing runs faster or
   slower with VSync off or on a 120 or 144 Hz display.
4. Pause the game (Escape) while the cook walks or stirs: its drawing and the part of its current
   frame stay; after resuming it goes on from there.
5. Save (or Shift+F5) while the cook walks (its first drawing is on the second page), go on, and
   load (Shift+F9): the same drawing comes back and the walk continues smoothly. Quit,
   start ActorDemo again and load the save: the same.
6. `ActorDemo --auto` sends the cook to the window during the kitchen visit; its snapshots every
   2 s and relaunches every 5 s restore it mid-walk (the log shows "kitchen: the cook reached the
   window" with "Snapshot restored" and "Relaunch" lines before it).

### The hall: a rigged puppet (Milestone 4.10 Part II)

The hall's puppet (`Actors/Puppet`) is a rigged actor ([Rigs.md](Rigs.md)): a hierarchy of
eight nodes (root, legs, torso, head, eyes, mouth, two arms) drawn from one spritesheet on two
texture pages (`puppet_body.png`, `puppet_face.png`, made by
`Tools/generate_actor_demo_assets.py`), animated by keyframe clips on four channels: `base`
(idle, walk, bow), `gesture` (wave, squash, swap, spin), `face` (surprised, sad) and `blink`.
The keys are in `Rooms/Hall/Hall.sch`; after each one the log prints every channel's animation
(`hall: base idle, gesture wave, face , blink blink, ...`). Press **Tab** until the hall shows.

1. **Hierarchy and interpolation.** Standing, the head sways smoothly (idle, ease in/out) and the
   eyes and mouth turn with it; the front arm moves with the torso's breathing. No part drifts
   away from its parent or jumps at the loop point.
   **Mirroring:** face the puppet west (**9**, on its way back) and start any overlay (**1**, **6**,
   **3**): the whole puppet keeps facing west; the overlays are authored once (`"any"`) and never
   turn it round, when they start, finish, are released or stopped. Only its base animation
   (idle, walk, bow) decides which way it faces.
2. **Sprite switching.** **9** walks the puppet right and back: the legs change drawing every
   three frames, the arms swing; walking west mirrors the whole rig about its feet. **6** cycles
   the face: surprised (open mouth, wide eyes: other sprites, from the second page), sad (frown),
   none.
3. **Independent x/y scale.** **3** squashes and stretches the whole puppet from its feet (wider
   and shorter, then thinner and taller) and ends at its normal size; then the gesture is
   released.
4. **Visibility.** The eyes close briefly every few seconds (the `blink` channel); **7** pauses
   the blinking (eyes stay as they are) and resumes it, independently of every other channel.
5. **Draw order.** **4** swings the arms so the back arm comes in front of the body and the front
   arm goes behind it, every second; **4** again stops it.
6. **Several channels and per-property overrides.** **U**: the puppet walks (base), waves
   (gesture, only the front arm and head), looks surprised (face, only the mouth and eyes) and
   blinks, all at once; the legs and back arm still walk. With **6** to the sad face, the head
   tilts (the face clip animates the head's rotation) over the idle's sway; stopping the face
   (**6** again) gives the sway back.
7. **Latest started wins, base included.** Start the wave (**1**) and then bow (**2**): the bow,
   started later on base, takes the front arm and the head from the wave while it runs. Bow
   first, then **1**: the wave's arm and head win over the bow; the bow still holds the torso.
8. **Hold and release.** The bow (**2**) stops bowed and stays bowed (hold) until **2** again.
   The wave (**1**) ends with the arm raised and is then released: the arm drops back to the
   idle at once. The log prints `hall: the wave ended` when the waiting coroutine continues.
9. **Pause and resume one channel.** During the swap (**4**) or the spin (**5**), **8** freezes
   that gesture where it is while the head sway, the blink and any walk go on; **8** resumes it.
10. **Multi-revolution rotation.** **5** spins the head twice (720 degrees, easing in and out)
    while tinting it orange halfway; it ends upright.
11. **Picking.** With the Look cursor, click the puppet's raised hand during a wave, its arm in
    front of the walker and the space between its arm and body: only painted pixels of the parts
    as drawn select it (`puppet: looked at N times, ...`); a click through a gap selects what is
    behind. Talk to it: it waves.
12. **Saving with several channels.** Press **U**, then **7**, then F5 while it walks and waves;
    let it go on; F9: the walk, the wave (its waiting coroutine prints `the wave ended` once),
    the surprised face and the paused blink come back exactly as they were. Quit, start
    ActorDemo again and load the quicksave: the same.

`ActorDemo --auto` presses every hall key once in the tour (`hall_tour()` in `Hall.sch`), then
saves as `tour_hall` while the puppet walks, waves, looks surprised and has its blinking paused,
loads it and prints `tour: before saving, ...` and `tour: after loading, ...`, which must agree
(only the position moves on by one frame). `ActorDemo --load tour_hall --save-dir <the same
folder>` starts from that save. `Adventure_TheDemoPuppetIsDrawnAndPickedAsItsPartsMove` checks
the two pages and the picking of the raised hand; `Animation_RestoredRigChannelsMatchUninterruptedPlayback`
compares a restored rigged session with an uninterrupted one frame by frame.

### Compiled resources (Milestone 5, Phases 1 and 2)

The game plays the same with every authored resource compiled: the game definition, rooms,
interfaces, actors, items, animation resources, rigs, spritesheets and keyframe clips
([Adventure.md](Adventure.md#compiled-resources)).

1. Configure with `-DSCHUIMM_ACTORDEMO_COMPILED_ASSETS=ON`, build ActorDemo and start it. The log
   shows `Game session started in … ms (resources: compiled, …/CompiledAssets)`.
2. Repeat the hall checks above. The idle sway, walk, wave (with its `wave_peak` and `wave_done`
   events), squash, swap, spin, faces and blink should look as they do with `--json-resources`.
   Visit every room through the doors and the menus: layers, objects, light maps, perspective,
   walkable areas and the interfaces (verb bar, verb coin, inventory, menus, dialogue) should
   look and behave as in JSON mode. Sprite animations (the walkers, the cook, the fan, the flag,
   the doors, the busy indicator, the orb item and its cursor) play as in JSON mode. The actors
   walk, face and speak as in JSON mode; the inventory shows every item with its name and
   hotspot; cursors, fonts, the speech style, fades and the save thumbnails follow the game
   definition.
3. Save in compiled mode, quit, start with `--json-resources` and load the save (and the other
   way round): both load.
4. Build again without changes. The schuimmc step prints
   `compiled resources: 0 converted, 56 reused`, `runtime manifest: 142 files, 5 rooms` and
   `output up to date: 143 files`. Change one keyframe value in
   `Actors/Puppet/wave.clip.json` and build: `1 converted`, and the wave shows the change. Move an
   object in `Rooms/Hall.room.json`: `1 converted`, and the object moves. Change the `fps` of a
   clip in `Rooms/Courtyard/fan.anim.json`: `1 converted`, and the fan spins at the new rate.
   Change `default_scale` in `Actors/Walker/walker.actor.json`: `1 converted`, and the walkers
   change size. Rename an item in `Items/Key.item.json`: `1 converted`, and the inventory shows
   the new name.
5. Start with `--compiled-assets` pointing at an empty directory. Startup fails with
   `ActorDemo.game.json: runtime manifest 'ActorDemo.manifestb' is missing from the compiled
   assets …` (the runtime manifest is the first file a compiled session reads).
6. Copy the deployed ActorDemo (on macOS the app bundle) elsewhere and delete its `Assets`
   directory. It still starts in compiled mode, visits every room, plays its sounds, saves and
   loads: a compiled game reads only its `CompiledAssets`. Started with `--json-resources`, the
   copy fails because no asset root is found.
7. Copy `Interface/cursor-default.png` to `Interface/spare-cursor.png`, add a cursor
   `{ "id": "spare", "image": "Interface/spare-cursor.png", "hotspot": [1, 1] }` to
   `ActorDemo.game.json` and build: the deployed `CompiledAssets` has `Interface/spare-cursor.png`.
   Remove the cursor again and build: the schuimmc step prints `… 1 removed`, and the image is gone
   from `CompiledAssets`. Then break a room (for example `"id": 5` in `Rooms/Hall.room.json`) and
   build: the build fails, and the game deployed by the last good build still starts and plays.
8. Delete `Rooms/Garden.roomb` from both `<build>/Applications/ActorDemo/CompiledAssets/<config>/Output`
   and the deployed `CompiledAssets`, and build ActorDemo again: the schuimmc step prints
   `0 converted` and `published 143 files, 1 changed`, both copies have the file again, and the
   executable is not relinked. Build once more: `output up to date`.
9. Run the game file the build wrote, from a copy of ActorDemo without `Assets` or
   `CompiledAssets`: `ActorDemo --game <build>/Applications/ActorDemo/CompiledAssets/<config>/ActorDemo.schuimm`.
   Play through rooms, save, quit, start again and load. Then cut the file short (`head -c 700000`)
   and run that: the launch stops with `Game file could not be opened: … is truncated`.
10. The exported release ([Releasing.md](Releasing.md)): build `ActorDemoExport` and copy
    `<build>/Export/ActorDemoExport/<config>` somewhere else.
    * **macOS:** the Finder shows `ActorDemo.app` with the bubble icon; double-click it; the
      window title is "SCHUIMM Actor Demo"; play, save, quit from the menu, start it again and load.
      Replace `Contents/Resources/ActorDemo.schuimm` with a short copy (`head -c 700000`) and
      double-click: an error dialog "SCHUIMM Actor Demo cannot start" names the truncated file.
    * **Windows:** Explorer shows `ActorDemo.exe` with the icon, and Properties → Details shows
      "SCHUIMM Actor Demo" and the version; double-click starts it without a console window. A
      damaged `ActorDemo.schuimm` gives the error dialog.
    * **Linux:** run `./install-desktop-entry.sh`; the desktop's application menu lists "SCHUIMM
      Actor Demo" with the icon; start it from there; the dock or task bar shows the same icon.
      Move the folder, run the script again, and start it once more.

### The hall: speech channels, speed, phase, events, an animated item and cursor (Milestone 4.10 Part III)

Part III's additions, mostly in the hall (`Rooms/Hall/Hall.sch`; the help line lists the keys).
Play it **with sound**: several checks are footsteps, a latch and a chime. The art and sounds
come from `Tools/generate_actor_demo_assets.py` and `generate_actor_demo_audio.py`.

1. **Speech on its own channel.** **L**: the puppet says a line; its mouth opens and closes
   (`talk`, on the `speech` channel, only the mouth) whatever else it does. Try it during **U**:
   it walks, waves, looks surprised and talks at once. A second into the line the script plays
   `surprised` on the speech channel: the mouth stays open, and when the line ends the log's
   `speech` column still shows `surprised` (a line stops only the playback it started). **0**
   clears it. Lines in a row (**L** twice quickly) keep talking without a restart of the mouth.
2. **Speed.** **H** cycles the puppet's base speed (normal, half, double: `x0.5` in the log),
   **J** its gesture channel's, independently: walk (**9**) at half speed while waving (**1**) at
   double; the stroll's distance is unchanged, only its animation is slower. Pause the gesture
   (**8**) during a spin (**5**), press **J**, resume (**8**): it goes on from where it was at the
   new speed. The wave's waiting coroutine prints `the wave ended` when it really ends, half as
   soon at double speed.
3. **Keeping the step (preserve_phase).** **W** starts the two striders on squares (east, north,
   west, south). Their walk clips differ per direction (12, 16 and 10 frames per second; 12, 8
   and 4 frames long). The left strider keeps its stride at every corner: the leg forward before
   the turn is forward after it. The right one starts each new clip over, so its legs snap to the
   first drawing at each corner. **D** changes their speed (both).
4. **Animation events.** The striders' footfalls are `step` events: a footstep sounds on each,
   in time with the legs at every speed (**D**). The puppet's wave logs `the arm is up` when the
   arm is highest, and counts its last frame (an endpoint event). In the courtyard the kitchen
   door clicks (`unlatch`, frame 4 of its opening) as it starts to swing, before the fade.
5. **The orb (an animated item).** **O** puts the orb in the inventory (**B** shows it pulsing);
   **O** again plays `activate`: it flares up over four frames of different sizes without moving,
   chimes on its last frame (`orb: flash`), and the coroutine waiting for it then logs
   `orb: activated`. Select it in the inventory: it disappears from the panel (hidden) and pulses
   on the cursor, centred on the pointer. Change rooms (**Tab**) with it on the cursor: it keeps
   pulsing without a restart.
6. **The busy cursor (an animated cursor).** **Y** swaps the pointer for a spinner whose frames
   alternate in size; the lit dot turns around the pointer, centred, without wobbling. It keeps
   turning while the game is paused (**Esc**) and on hovering; **Y** again gives the usual cursor.
7. **Saving all of it.** With the striders walking (**W**), the puppet talking (**U**, **L**), the
   orb activating and the busy cursor shown, F5 and then F9: every animation goes on where it
   was, at its speed, with no repeated or missing footsteps or chime; the line still owns its
   talking. Quit and load the quicksave in a new process: the same.

`ActorDemo --auto` runs most of this in `hall_tour()` and the street part of `tour_steps()`,
saving and loading in the middle, and checks the results with `check()` (`Scripts/Game.sch`):
each prints `tour: ok, ...`, and a failed one prints `tour: CHECK FAILED, ...`, which fails
the `ActorDemoSmoke` and `ActorDemoRelaunch` tests.

### Animated properties: scale, rotation and timed operations (Milestone 4.10 Part IV)

Part IV's additions are in the hall (**G**, **V**), the street (**,**), the pause menu and the
coins. Watch for steady, continuous motion: no jumps at the ends, no snapping back.

1. **Everything at once in the hall.** **G** runs `demonstrate_transforms()`: the visitor (a
   sprite walker) slides across and back with `move_to` while it turns two whole turns
   (`rotate` by 720, eased in and out) and stretches wide and flat (`scale_to` a `vec2`), then
   shrinks back to its default scale of 2; the puppet (a rig) turns 25 degrees one way, 50 the
   other and back, while it blinks and whatever else it does goes on (try **G** during **U**:
   it walks, waves, talks and turns at once); the left guard slides across and back while it
   waves, without walking; the right guard fades almost out and back (`fade_to`); the right lamp
   glows orange and returns to white (`tint_to`). Each prints `hall: ...` when it ends, with
   rotation 0, opacity 1 and tint `#FFFFFF` exactly.
2. **Picking turned artwork.** With **Look**, during **G**, hover the puppet: only its painted
   pixels count, turned with it; its hit area turns and scales with the actor, never with the
   pose.
3. **Ending an operation early.** **V** in the middle of **G** sets everything back at once:
   each setter ends its property's operation, and the waiting coroutines stop (no `hall: ...`
   end messages). **G** twice quickly replaces each operation from where it is: no jump.
4. **The street (,).** The ghost stretches while it walks its rounds, and the scale map still
   makes it bigger nearer the bottom (manual and perspective scale multiply); the visitor's tint
   turns rose and back while the light map lights it as before (**1**, **2**, **3** during it);
   the plank slides along the cobbles, its perspective scale following; the inn sign turns once;
   the fog fades out and in. `street: the transforms ended` follows after two seconds.
5. **The pause menu.** **Esc** during **,** in the street: the menu slides down into place while
   it fades in, its panel, title and buttons fading as one picture (no lighter overlaps). Behind
   it the street stops: the sign stays where it was turned. **Esc** again: the menu slides up
   while it fades out, and the street's operations go on from where they stopped.
6. **A scaled item.** The coins are 1.25 times as wide as they are high (`"scale"` in
   `Items/Coins.item.json`), in the bag and as the cursor (centred on the hotspot).
7. **Saving all of it.** F5 in the middle of **G** (or **,**), then F9: every operation goes on
   where it was and ends exactly; quit and load the quicksave in a new process: the same.

The tour checks this: `hall_tour()` saves and loads in the middle of **G** and checks every
property afterwards; `tour_steps()` saves in the middle of **,** in the street, runs it again
under the pause menu, and checks that the sign waited and that the menu slid into place.

### Saving and loading

Everything here except Shift+F5/Shift+F9 is ActorDemo's own policy, written in
`Scripts/Saves.sch` with the ordinary save functions ([SaveFiles.md](SaveFiles.md)): four save
slots, a load list of every save four to a page, quicksave, quickload and one autosave. The
engine has no save menu, slots or quicksave of its own; another game lays them out as it likes.

* **Where the saves go.** By default `<user data>/actor_demo/Saves`: on macOS
  `~/Library/Application Support/actor_demo/Saves`, on Windows `%LOCALAPPDATA%\actor_demo\Saves`,
  on Linux `$XDG_DATA_HOME/actor_demo/Saves` or `~/.local/share/actor_demo/Saves`. The log says
  `Saves: <folder>` at start. `--save-dir PATH` (absolute) uses another folder; `--load ID`
  loads a save right after starting.
* **Save menu.** Esc, then **Save game**. The pause menu goes and the save menu shows the four
  slots, each with its thumbnail, name (the room), date and playtime, or `empty`. Click a slot:
  the menu closes, the game resumes and `Saved in slot N.` shows at the top. A used slot is
  overwritten without asking. The thumbnail is the game as it was when Esc was pressed (taken
  with `capture_thumbnail()` before the menu opened), so no menu is in it.
* **Load menu.** Esc, then **Load game** (also on the main menu). Every save, newest first,
  four to a page (**Newer**/**Older**). Click a row to choose it, then **Load** or **Delete**.
  A save without a thumbnail says `(no preview)`. Loading replaces the game at once, menus and
  all; the game is not paused afterwards. **Close** or Esc goes back (to the game, or to the
  main menu).
* **Errors.** A damaged save, one made by another build of the game, or one that has gone
  shows the text of `get_save_error()` in the menu's status line (`The save 'slot_1' is
  damaged.`) and nothing else changes. To try it, overwrite a `.sav` file in the save folder
  with a few bytes, or cut one short, and load it.
* **Quicksave and quickload.** **F5** during play saves as `quicksave` (`Quicksaved.`; the
  thumbnail is the frame at that moment); in a menu or on the title screen it says
  `Quicksave works during play.`. **F9** loads it, also from the menus; without one it says
  `There is no quicksave yet.`.
* **Autosave.** Tying the key to the cord (the inventory combination) saves as `autosave`
  (`Autosaved.`).
* **Execution state is restored.** A save holds the running scripts, including the one that
  called `save_game()`. So after loading a slot the `Saved in slot N.` notice shows again: the
  saving script continues after its call. Walk across the courtyard, press F5 mid-walk, let
  the hero arrive, press F9: the hero is mid-walk again and arrives; the music, a speech line
  and its voice continue from where they were.
* **Save, close, reopen, load.** Save in a slot (or F5), note where everything is, close the
  window, start ActorDemo again (with the same `--save-dir` if one was used), choose **Load
  game** on the main menu and load the save: the game continues exactly as saved, without the
  main menu's music or any room's `init()`/`ready()` output. `ActorDemo --load quicksave` does
  the same from the command line.

`ActorDemoSmoke` runs `ActorDemo --auto`, which starts the game's `auto_tour()`: the menu, the
courtyard's and kitchen's smoke callbacks, both doors, the inventory, the hall (every puppet key,
then a save and load with four channels active), the street (its
smoke callback presses each street key once) and the pause menu,
with two thumbnail captures shown in the preview while paused (the tour runs in a coroutine that
is not pauseable); it ends with `quit_game()`, so the run lasts as long as the tour (about 25
seconds). Every two seconds of the tour the host captures a session snapshot and restores it at
once (walking, with sounds and crossfading music, in the pause menu), and every five seconds it
relaunches from disk: it saves as `auto_relaunch`, destroys the session, creates a fresh one and
loads the save (log: `Relaunch: the game was saved, closed, started again and loaded`). In the
street the tour switches to night, starts the camera cinematic (**9**: the courier comes in on
its forced walk while the camera follows it and zooms in) and, in the middle of it, prints the
street's state and the camera (`tour: before saving, ...`), saves itself (`save_and_load_tour()` in `Game.sch`: `tour: saved, loading the
save`), loads that save and continues from inside its own `save_game()` call (`tour: continued
after loading the save`) and prints them again (`tour: after loading, ...`). The street's state
must match; the camera has moved on by the frame in which the save was written, and the
cinematic then finishes (`street: cinematic over, ...`) before the pause menu. A rejected restore or load, or a tour without a restore or a
relaunch, fails the run. The test passes `--save-dir` with a folder in the build tree.
`ActorDemoRelaunch` then runs `ActorDemo --load tour` with the same folder: a new process loads
the tour's save, prints `tour: continued after loading the save` again and finishes the tour.
`Adventure_TheDemoLifecycleIsScripted` drives the menus, doors, entry points, Tab/R, the
inventory, the pause menu (the game paused, the lamp frozen, the beacon flickering), restart and
quit headlessly through a `GameSession`.
`Adventure_TheDemoGameRunsThroughItsRooms` covers the complete walkthrough headlessly.
`Adventure_TheDemoStreetPicksAndDrawsWhatItShows` checks the street headlessly: the lamp post
hides the coins' middle at one camera position and not at another, the visitor is drawn
behind or in front of the railing by its depth line, the night light is blue and warm by the
lamp on lit entities and neutral on the houses, the scale map grows downwards and eastwards,
and the courier's round keeps one walking playback from its entrance to its exit and ends idle.
`Adventure_DemoPointAndClickInputsAndRoomReplacement` drives the shipped scripts with
mouse and keyboard events, then repeats room changes with interactions pending.
`Adventure_DemoInventoryWorkflowPersistsAcrossRooms` drives the inventory walkthrough
through real game bytecode and repeats room and session changes while checking the scheduler,
completion tokens, array storage and room resource cache.
Use `--frames N --screenshot FILE.ppm` to capture the last rendered frame.

If `Applications/ActorDemo/LocalAssets` exists (it is not in git; see its README), its files replace
the repository's generated files at the same paths when the demo is built (currently the mover's
`mover.png` and `mover.anim.json`, whose standalone frames then leave the generated
`mover.sprites.json` unused).

With a game that defines [software cursors](Adventure.md#software-cursors), hover over a
pickable object and switch between two cursors with different hotspots. Check that the click
still lands on the same point while the artwork shifts. Zoom or pan the camera and change
rooms with a cursor selected. Move into the letterbox bars, switch to another window, return
without moving the pointer, and then quit. Check that the native cursor resumes when it leaves
the viewport, loses focus, or the game quits. Within the focused viewport, check that
`set_cursor_visible(False)` hides either cursor and `set_cursor_visible(True)` shows the
current selection. Try `set_cursor("")` while hidden and check that the pointer stays hidden
until shown again. With `pixel_perfect` enabled, resize to a non-integer scale and check
that the cursor and camera align to whole virtual pixels.

**All rooms:**

| Key | Action | What to check |
|---|---|---|
| **Tab** | next room (scripted) | The room fades out and the next one fades in. The new room's actors have new handles (G overlay, title). |
| **R** | re-enter the current room (scripted) | Every change made during the visit (facing, scale, visibility, animation) is gone, and the actors stand at their authored placements. |
| **1**–**9** | select an actor | The yellow marker moves to its ground point. |
| **arrows** (two at once for diagonals) | facing | `west`/`north`/`south` switch clips. `east` mirrors the west clip and continues playback ("same clip"). Facings without artwork use the fallback (south). The feet stay on the marker. |
| **Space** | pause / resume | The actor freezes and continues where it was. |
| **V** | visibility | The actor disappears, but keeps animating: make it visible again and it is mid-cycle. |
| **−** / **=** | scale | The figure scales around its feet. |
| **Esc** | pause menu (scripted) | The game pauses behind it; Save game, Load game, Restart and Quit are in the menu; Esc again closes it, or the save/load menu; closing the window quits too. |
| **I** / **Shift+I** | thumbnail preview (scripted) | A capture of the game without the cursor, large and small; also while paused. |
| **F5** / **F9** | quicksave / quickload (scripted, on disk) | See "Saving and loading" below. |
| **Shift+F5** / **Shift+F9** | capture / restore a session snapshot (host, in memory) | [Snapshots.md](Snapshots.md). Shift+F5 logs what it captured (or why it cannot: a room transition, an interface loading). Shift+F9 puts the game back where Shift+F5 was: actors mid-walk, the cook mid-line with its voice at the same word, the music where it was (a crossfade too), the inventory and the menus. No `init()`/`ready()` output appears, the game is not paused afterwards, and the volumes set with N/E stay as they are now. Shift+F9 works again and again. |

The lamps flicker (a whole-image clip with no source rectangles) and share one texture per image
with each other and across rooms.

## Verification record (Milestone 2.5)

Robustness pass: audio control state instead of a command queue, strict WAV decoding, and
overflow-safe texture validation. Same machines as Milestone 2.

| Check | macOS | Debian 13 | Windows 11 |
|---|---|---|---|
| Debug + Release build, zero warnings | ✅ | ✅ GCC and Clang | ✅ |
| `ctest -L unit`: CoreTests (65 cases), PlatformTests (2), FileSystemTests (13), ResourceTests (43), GraphicsTests (39), AudioTests (21) | ✅ Debug and Release | ✅ GCC and Clang, Debug and Release | ✅ Debug and Release |
| `ctest -L integration` (RenderingTests now includes the overflow cases) | ✅ Debug and Release | ✅ under Xvfb (all four builds) | ✅ Debug and Release (`schtasks /it`) |
| `ctest -L audio` on the real default device | ✅ CoreAudio | ✅ PulseAudio on PipeWire (all four builds) | ✅ WASAPI |
| `EngineDemo --self-test` (Release) | ✅ | not run (no change to the platform or demo code) | ✅ |
| AddressSanitizer + UndefinedBehaviorSanitizer (`-fno-sanitize-recover`): all ten test executables | ✅ no reports | not run | not run |
| ThreadSanitizer: AudioTests, including the new cross-thread control storm on the null backend, and AudioDeviceSmoke | ✅ no reports | not run | not run |
| GitHub Actions | ☐ needs a push | ☐ | ☐ |

Notes:

* `AudioDevice_ManyControlCallsBetweenMixesKeepTheLastValue` issues 40,000 control calls in one
  audio period; with the former 1024-entry command queue most of them would have been dropped.
* `AudioDevice_EveryPlayIsHeardExactlyOnceAcrossVoiceReuse` plays 10,000 one-frame sounds across
  reused voices and counts each one in the output exactly once.
* Interactive play was done by the user on macOS after Milestone 2 (all controls worked); it was
  not repeated for 2.5, whose audio changes are covered by the tests above.

## Verification record (Milestone 2)

Same machines as below: macOS 26.6 on Apple M4 Max (Apple Clang 21); Debian 13 GNOME/Xwayland on
Intel UHD 630 (GCC 14.2, Clang 19.1); Windows 11 on NVIDIA RTX 4050 Laptop GPU (MSVC 19.41).

| Check | macOS | Debian 13 | Windows 11 |
|---|---|---|---|
| Debug + Release build, zero warnings (`-Werror` / `/WX`) | ✅ | ✅ GCC and Clang | ✅ |
| `ctest -L unit`: CoreTests (62 cases), PlatformTests (2), FileSystemTests (13), ResourceTests (39), GraphicsTests (34), AudioTests (12) | ✅ Debug and Release | ✅ GCC and Clang, Debug and Release | ✅ Debug and Release |
| `ctest -L integration`: LifecycleTests (4), RenderingTests (9 pixel-checked cases), EngineDemoSmoke | ✅ Debug and Release | ✅ under Xvfb/llvmpipe (all four builds) | ✅ Debug and Release (desktop session via `schtasks /it`) |
| `ctest -L audio`: AudioDeviceSmoke on the real default device | ✅ CoreAudio, 44.1 kHz | ✅ PulseAudio on PipeWire, 48 kHz (all four builds) | ✅ WASAPI, 48 kHz |
| `EngineDemo --self-test` (Release) | ✅ GL 4.1 Metal | ✅ GL 4.6 Mesa on the GNOME session | ✅ GL 3.3 NVIDIA |
| Demo screenshot inspected | ✅ | ✅ | ✅ |
| Pixel transition screenshot inspected | ✅ (with a temporary local build that starts with the transition on, then reverted) | ☐ | ☐ |
| x86_64 build for 10.13 (`LC_VERSION_MIN_MACOSX 10.13`), unit tests and self-test under Rosetta | ✅ | n/a | n/a |
| AddressSanitizer + UndefinedBehaviorSanitizer: unit tests, RenderingTests, 120 demo frames | ✅ no reports | not run | not run |
| ThreadSanitizer: AudioTests (3 runs, incl. the null backend's audio thread) and AudioDeviceSmoke | ✅ no reports | not run | not run |
| GitHub Actions | ☐ not run yet (needs a push) | ☐ | ☐ |

Notes:

* Not tested on real 10.13 or Windows 7 machines (none available). The x86_64 macOS build was
  compiled with availability errors against 10.13 for every source, including the third-party
  libraries, and run under Rosetta on macOS 26.
* GCC's Release build (`-O3 -Wnull-dereference`) found a possible null dereference in the mixer's
  command handling that the other compilers did not report. The code was restructured so a voice
  command always has a valid voice.
* FreeType's basic GPOS kerning gave Noto Sans no kerning at all (see
  [Text.md](Text.md#fonts-fontface)); found by `FontFace_KerningPairs` and fixed by a marked local
  patch.
* Apple's OpenGL rejected draws while sampler units in the texture array had no texture bound
  (driver message in `RenderingTests`); unused slots are now bound to the white texture.
* Interactive play with keyboard and mouse (checklist 3–9 and 15–16) was not done: the machines
  were driven remotely. Movement, camera, zoom, layering, transition, text and audio were verified
  through the automated tests, the self-test and screenshots, but not by a person playing.

## Verification record (Milestone 1.5)

Machines: macOS 26.6 on Apple M4 Max (Apple Clang 21); Debian 13 GNOME/Xwayland on Intel UHD 630
(GCC 14.2, Clang 19.1); Windows 11 on NVIDIA RTX 4050 Laptop GPU (MSVC 19.41, VS 2022 Build
Tools). Each build was configured from an empty build directory.

| Check | macOS | Debian 13 | Windows 11 |
|---|---|---|---|
| Debug + Release build, zero warnings (`-Werror` / `/WX`) | ✅ | ✅ GCC and Clang | ✅ |
| `ctest -L unit`: CoreTests (54 cases), PlatformTests (2), FileSystemTests (13), ResourceTests (26) | ✅ | ✅ GCC and Clang, Debug and Release | ✅ Debug and Release |
| `ctest -L integration`: LifecycleTests (4 cases), EngineDemoSmoke | ✅ Debug and Release | ✅ under Xvfb (all four builds) and on the GNOME session | ✅ Debug and Release (desktop session via `schtasks /it`) |
| `EngineDemo --self-test` (Release) | ✅ GL 4.1 Metal | ✅ GL 4.6 Mesa | ✅ GL 3.3 NVIDIA |
| Clean shutdown, exit code 0 | ✅ also from fullscreen | ✅ | ✅ |
| No per-frame autorelease leak (`OBJC_DEBUG_MISSING_POOLS=YES`, 30 vs 600 frames) | ✅ count constant, none on the main thread | n/a | n/a |
| X protocol error is logged and not fatal (deliberate `XDestroyWindow` of a bogus id) | n/a | ✅ | n/a |
| `.github/scripts/run-tests.sh` | ✅ | ✅ including `xvfb-run` wrapper | ✅ under Git Bash |
| GitHub Actions: build + unit tests | ✅ hosted `macos-15` runner (integration: reported as not run) | ✅ GCC 14 and Clang 19 on `ubuntu-24.04`, Debug and Release, unit + integration under Xvfb | ✅ hosted `windows-2022` runner (integration: reported as not run) |

Notes:

* `LifecycleTests` also re-creates the OpenGL surface on the same window, which re-applies the
  pixel format on Windows. That works with the NVIDIA driver, so the suspected WGL problem was not
  reproduced and that code was left unchanged (see
  [KnownLimitations.md](KnownLimitations.md)).
* First CI run: Windows passed. On macOS the build and unit tests passed, but the hosted VM has
  no hardware-accelerated OpenGL, so the integration tests are now reported as not run there
  (like Windows). On Linux, configuration failed because the Ubuntu image lacks `libopengl-dev`
  (without it CMake creates no `OpenGL::GLX` target); the package was added to the workflow and
  to the documented package list.
* Second CI run: everything passed except the Clang 18 jobs. Ubuntu 24.04's default Clang 18
  cannot use `std::expected` from libstdc++ 14 (it requires `__cpp_concepts >= 202002`), so the
  job now uses Clang 19, which is also the version tested on Debian.
* Third CI run: all Windows and Linux jobs passed, including Clang 19. The macOS jobs were never
  started: GitHub reported that no hosted macOS arm64 runner could be acquired (a capacity
  problem on GitHub's side). After re-running them (macOS Debug needed two attempts to get a
  runner), all eight jobs of that run passed.
* Physical keyboard/mouse checks (checklist 3–7, 10, 11) were not repeated; Milestone 1.5 did not
  change input handling.

## Verification record (Milestone 1)

Machines: macOS 26.6 on Apple M4 Max; Debian 13 (GNOME on Wayland, X11 backend via Xwayland) on
Intel UHD 630; Windows 11 on NVIDIA RTX 4050 Laptop GPU (125 % scaling).

| Check | macOS | Debian 13 | Windows 11 |
|---|---|---|---|
| Debug + Release build, zero warnings | ✅ | ✅ GCC 14.2 and Clang 19 | ✅ MSVC 19.41 |
| `ctest` (51 unit tests, key map tests, smoke test) | ✅ | ✅ (smoke test under Xvfb) | ✅ |
| Window + context creation (logged version) | ✅ 4.1 Metal core | ✅ 4.6 Mesa core (Xvfb: 4.5 llvmpipe) | ✅ 3.3 NVIDIA core |
| Shader compilation, triangle, textured quad, alpha (screenshot) | ✅ | ✅ | ✅ |
| Self-test resize | ✅ | ✅ | ✅ |
| Self-test fullscreen enter/leave | ✅ | ✅ (mutter EWMH) | ✅ |
| Self-test VSync (off vs on FPS) | ✅ 3637 vs 104 | ✅ 2557 vs 61.5 | ✅ 2704 vs 146 |
| Clean shutdown (exit 0, resources released) | ✅ also via AppleEvent quit | ✅ | ✅ |
| Suspension while hidden | ✅ 0 % CPU while the screen was locked | unit-tested | unit-tested |
| Physical keyboard / mouse (checklist 3–6) | ◐ Space, Up, left button seen pressed/released; rest open | ☐ | ☐ |
| Live-resize redraw, minimise/restore, focus (7, 10, 11) | ☐ | ☐ | ☐ |

Notes:

* Physical input could not be exercised remotely: the machines were driven over ssh, and macOS
  desktop control lacked the Accessibility permission. The translation tables and the input state
  machine are unit-tested on every platform, but the checklist items marked ☐ still need a person
  at each machine.
* The macOS self-test was re-run after the occlusion change (hidden windows report as minimised)
  and passes. That change first left the demo stuck suspended at start-up, because AppKit reports a
  new window as occluded until it is on screen; this was found in a manual run and fixed by
  keeping `isMinimized()` and the events on one tracked state.
* Windows 7 and macOS 10.13 were not available; support there is by construction only
  (`_WIN32_WINNT=0x0601` with dynamically loaded newer APIs, `-mmacosx-version-min=10.13` with
  availability errors enabled).

## Running remotely

* **Windows over ssh** runs in a non-interactive session. To test on the visible desktop, launch
  through a scheduled task with `/it`, e.g. `schtasks /create /tn SchuimmDemo /tr C:\path\run-demo.cmd
  /sc once /st 23:59 /it /f` then `schtasks /run /tn SchuimmDemo`.
* **Linux over ssh**: `DISPLAY=:0 XAUTHORITY=/run/user/$UID/.mutter-Xwaylandauth.* EngineDemo --self-test`
  targets the logged-in GNOME session; `xvfb-run -a EngineDemo …` runs headless (no window
  manager, so fullscreen is unavailable and swap control is absent).


## Headless combined interactions

Run `ctest --preset macos-clang-debug -R '^AdventureTests-'` or the equivalent platform
suite. The fixtures send script input on the arrival frame, move a target before dispatch,
overlap two executing handlers, and exercise room destruction during both phases.

## Headless moving-target approaches

Run `ctest --preset macos-clang-debug -R '^(Adventure|Room)Tests$'` or the equivalent
platform suites. The fixtures include a movable artwork-free object, a moving actor,
a perspective scale map and an offset outside navigation. Tests check the latest destination
at arrival and cancellation without affecting a replacement walk.

## Headless interface scenes

`AdventureTests` covers interface resource validation, deterministic startup, room changes
during hidden-scene playback, stale handles, display names, local picking and draw order.
The renderer double exercises virtual-screen positions, lazy texture creation and cursor order.
Fractional placements exercise interface rendering and picking with pixel snapping enabled
and disabled, including layer occlusion, authored hit areas and item hotspots. A roomless
title screen fixture checks that interface initialization sees the configured virtual
resolution and that motion, wheel and button events reach its scripts.

## Headless inventory

`AdventureTests` builds scratch games from their authored resources and runs the resulting
bytecode in a headless session. Its inventory cases exercise item discovery and hotspot
validation, snapshot and replacement isolation, room changes, display names, stale references,
and typed item handler dispatch. The presentation fixture checks shared cursor artwork,
alpha picking, removal and reacquisition, scene relocation and virtual-screen measurements.
The typed interaction fixture changes a selection and mutates a captured array during a walk.

## Headless dynamic entity events

Run `ctest --preset macos-clang-debug -R '^(Adventure|Script)Tests$'` or the equivalent
platform suites. The tests exercise scripted queries, suspended handlers, private instance
state, cancellation in both directions and room replacement.

## Headless adventure input

Run the adventure suites with `ctest --preset macos-clang-debug -R '^AdventureTests-'`
or the corresponding platform preset. The runtime tests exercise native-window geometry
using synthetic events, then run compiled handlers. They cover high DPI, letterboxing,
camera position and zoom, input transitions, focus and pointer exit, concurrent input
handlers and changes beneath a stationary pointer. They also verify that button positions
and targets survive camera changes, interface changes and room replacement, including
after a handler suspends.

## Headless entity picking

Run the room and adventure suites with `ctest --preset macos-clang-debug -R '^(Room|Adventure)Tests$'`
or the corresponding platform preset. The picking fixtures include transparent and partially
transparent sprite pixels, blocking and click-through scenery layers, artwork-free areas, and a mirrored
actor. The unified fixtures cover order changes, scene movement, equal-order declaration order,
modal and non-modal holes, alpha-occlusion boundaries and picking with no active room.
`SceneComposition_*`, `Composition_*` and `RoomDepth_*` cover depth lines: actors on either side
of a diagonal, overlapping lines, contradictions and their one warning, drawing and picking
sharing one order, overlapping entities keeping their depth order beside a line, transparent
entities adding no constraints, and a depth line moved past the supplied-depth limit staying
restorable. `EntityProjection_*`, `RoomHit_RotatedAndFlipped*`, `RoomHit_Parallax*`, `RoomHit_Transparent*`
and `RoomGraphics_DrawsProjectionRotationTintAndOpacity` cover projection and appearance.

## DevKit

Use the [desktop verification checklist](../DevKit/Testing.md) for the native workspace,
project lifecycle, build cancellation, diagnostic navigation, isolated save and reload,
embedded preview and [interface authoring](../DevKit/Testing.md#interface-authoring-checks). Record the graphics driver used.

### Milestone 7 visual authoring

Run the [DevKit definition checks](../DevKit/Testing.md#definition-checks) alongside room, geometry, environment and interface tests. Compare actor placements and item cursor behaviour with the running game.

### Milestone 8 spritesheet editor

Run the [spritesheet checks](../DevKit/Testing.md#spritesheet-checks) on a copy of ActorDemo.

### Milestone 8 rig editor

Run the [rig checks](../DevKit/Testing.md#rig-checks) on a copy of ActorDemo.

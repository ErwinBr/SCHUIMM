# Verification and limitations

Run from the [enabled build](Building.md) with tests and tools enabled.

```sh
cmake --build Build/kit --target EditorTests BarePlayer schuimmc DevKit
ctest --test-dir Build/kit -R '^EditorTests$' --output-on-failure
ctest --test-dir Build/kit -R '^(BareGame|DevKit-.*)$' -V
```

On Debian use the following command for the display-dependent tests.

```sh
GDK_BACKEND=x11 LIBGL_ALWAYS_SOFTWARE=1 xvfb-run -a -s "-screen 0 1280x1024x24 -noreset" ctest --test-dir Build/kit -R '^(BareGame|DevKit-.*)$' -V
```

| Check | Evidence |
| --- | --- |
| DevKit compilation | Validates the wx and engine link on the selected platform. |
| EditorTests | Headless project, inventory, reference, editing, validation, recovery and preferences checks. Includes injected transaction and rollback failures, simulated rename hints, combined external moves and edits, deferred recovery in open tabs, blocked checkpoint writes and strict resource suffixes. |
| DevKit-bundle | Relocates the executable and tools into a Unicode path, starts from another directory, compiles through the GUI and checks player protocol rejection without graphics. |
| DevKit-build | Cancels a build, navigates real script and JSON failures, saves changes, plays a bare game, stops it, relaunches and restores its development save. |
| DevKit-play-actor | Builds and launches ActorDemo, captures player startup, requests a stop and checks the isolated log. |
| BareGame | Generates a fresh project, edits resolution through the property API, saves, runs `schuimmc --compiled-assets … --archive …` and launches the archive with a five-frame limit and audio disabled through the existing game player. No icon or branding step. |
| DevKit-actor | Opens ActorDemo, checks that categories, folders and images stay selected through idle processing and refresh, exercises font preview, audio, static and animated cursors, category commands, cross-tree drop coordinates, invalid inputs, cancellation and undo and visits each JSON family in source and structured modes and each script in the source editor without publishing changes. |
| DevKit-scripts | Opens a bare project script via the explorer, follows a resource link, checks outline, completion, history, folding, indentation, appearance, UTF-8 search and synthetic warning navigation, cancels closing and saves. |
| DevKit-sheet | Edits a spritesheet with several pages through real pointer and key events: selection, rectangles, grids, pivots, dialogs, references, undo, mode switches, missing artwork, saving, reopening and a build. |
| DevKit-animation | Creates an unfinished animation, adds clips and spritesheets through the dialogs, adds, selects, drags, splits, copies and drops exposures, moves the playhead with the buttons, keys and ruler, zooms and scrolls a clip of the greatest length, plays, pauses and repeats a part of a clip at another speed, edits it during playback, shows onion skins, adds, drags, orders, copies and renames events, reads the events that the preview passes, answers what happens to events that lose their frame, drags the rectangle and pivot of an image, edits clips, exposures and events in Properties, renames and replaces a clip that a room uses, also while that room is in conflict, changes and locks the document during a drag, repairs broken values, switches modes, reopens and builds. |
| DevKit-rig | Creates an unfinished rig, builds a hierarchy with the commands, including names that are refused, copies and deletes nodes and branches with each answer, checks that undo and redo restore the selection, assigns artwork, renames and protects a spritesheet, selects on the drawn canvas with clicks, Cmd/Ctrl, Alt and a rectangle, hides and locks nodes on the canvas and with the icons of Project Explorer without changing the document, pans, moves, rotates and scales nodes by dragging with and without Snap and Shift, breaks a drag off in every way, refuses to drag below a scale of 0, drops images and sprites on nodes and empty places, attaches nodes to others with the command and by dropping rows of Project Explorer, changes the draw order around locked nodes, checks the rows of Project Explorer and that open branches follow their node, edits every rest value for one and for several nodes, clears them to their defaults, refuses wrong values and cycles, notices an image that changes on disk, refuses changes while the file has another version, renames and deletes a node that a clip animates, settles shared, unplayed and unreadable clips with every kind of answer in the Keyframe Clips dialog, repairs a broken hierarchy from Problems, switches modes, saves and reopens. |
| DevKit-documents | Checks ID and filename labels, independent filters, cross-navigation, folder and registration menus, mismatched and cancelled drops, confirmed room registration, shared tabs and visibility after registration. Edits a temporary project, checks shared undo and exact selection of a nested decoder error, moves a room and tests an external conflict. Simulates picker input and cancellation of a close with unsaved edits. |
| DevKit-workspace | Starts wx, checks panes, restores saved and corrupt layouts, creates, closes and reopens a temporary project and exits. |
| DevKit-failure and backend | Inject failure before any GL operations. Verify the message and create, close and reopen a project. |
| DevKit-format, native, context, activation, device and loss | Simulate successive failure points on a supported display. Loss requires a successful frame first. Each test checks project operations after failure. |
| DevKit-preview | Read back sky, sun and border pixels. Resize, alternate between two live canvases, hide and show on separate ticks, recreate, replace and close a project with an inactive preview, then quit with a visible preview. |
| DevKit-appearance and macOS DevKit-dark | Keep a preview and gallery open across appearance notifications. Check existing labels, Problems, selection, focus and Canvas swatches, then notify again after close. macOS starts in both Light and Dark. |
| LifecycleTests | Use real independent contexts. Inject binding failure during initialisation, frame acquisition, resource creation and teardown. Intercept deletions on one device while another is current. |

The separate DevKit workflow compiles on Windows, macOS and Linux and runs headless tests on each. Hosted Windows and macOS jobs run the workspace, relocation and simulated failure checks. Hosted macOS and Windows jobs do not require graphical playtests or Design pixel readback. Run those on a suitable desktop. Windows runners without suitable OpenGL cover launch protocol rejection. Use Mesa beside both the DevKit and development player for software-rendered Windows checks. Linux runs wx tests under Xvfb with Mesa software rendering. The existing engine jobs retain their coverage and include EditorTests and, on display-enabled builds, BareGame. A display-less SSH session may lack desktop OpenGL even if the same computer supports it locally.
On Windows, a separate test copy of the executable beside Mesa's x64 opengl32.dll and
libgallium_wgl.dll can exercise software rendering with GALLIUM_DRIVER=llvmpipe.
Keep those DLLs out of normal build and release directories. The smoke test can request
a frame directly on the UI thread when a noninteractive desktop defers paint events.
For repeated platform creation under Xvfb, add -noreset to the X server arguments if
the display resets between clients.

## Native Linux display checks

From a logged-in Wayland session with Xwayland available, run

```sh
GDK_BACKEND=wayland Build/kit/bin/DevKit --test-wayland
GDK_BACKEND=x11 Build/kit/bin/DevKit --test-preview
```

The first command requires the real backend rejection and checks project operations.
The second must report a renderer and pass pixel checks. Record the GPU or software
renderer separately. Xvfb exercises GLX and cannot verify native Wayland rejection.

The appearance tests check at least 4.5 to 1 contrast for the four diagnostic
labels against the gallery background. For a live desktop test, launch DevKit with
`--test-system`, then switch the desktop between light and dark within 25 seconds.
Use an environment where native controls support both appearances. This test waits
for a change in the effective Canvas colour and checks the existing controls.

## Manual checks on each desktop

1. Inspect the gallery, native menus, toolbar, focus order and shortcuts. Switch system appearance and the available preferences. Keep the gallery and a populated Problems pane open. Check contrast and label alignment.
   With System selected, change the desktop appearance and accent colour. Verify the
   selection and focus samples, diagnostic text and preview borders. On macOS repeat
   with a fixed override and verify the selected appearance survives a system change.
   Close the gallery and preview and switch once more.
2. Create a game with spaces and non-ASCII characters, close it and reopen through Recent. Try an existing folder and a damaged descriptor. Check that the open project survives. Introduce a game JSON error in a scratch copy and verify Problems.
3. Open the included ActorDemo descriptor. Test association on a game without a descriptor as described in [Projects](Projects.md). Compare the asset tree before and after. Only the adjacent descriptor should be new.
4. Dock, float, close and reopen each pane, resize splitters, maximise, quit and relaunch. Check normal and maximised bounds and restore the default layout. Repeat after disconnecting an external display.
5. Open Preview. Check the sun, mountains and water at different sizes, hide the tab, minimise, restore and move between displays with different scaling. Close the project with Preview visible. Repeat and exit. Record the OS, GPU and driver separately from software CI.

6. In a disposable project, edit JSON and switch to structured editing. Try invalid text, repair it and undo across both views. Filter a resource picker, cancel it and confirm the field is unchanged. Check the same controls after switching appearance.
7. With the document modified, edit its file externally. Check both versions before choosing how to resolve the conflict. Move a referenced file outside the editor and decline repair, then locate it and confirm repair. Verify the affected paths and undo the repair.
8. With a disposable unsaved edit, wait for a checkpoint and terminate the test instance. Defer recovery on the next launch, reopen the recovery list, restore and save. Verify the original file changed only on explicit save.

9. In a bare project and a disposable copy of ActorDemo, follow a script link with F12. Check the [script commands](Scripts.md), including signature tips, selection indentation, replace and previous match. Repeat under light and dark appearance where available. Check caret and selection contrast after changing font size and tab width.
10. Add the same Unicode phrase to a script and JSON tab. Find both before Save All. Move the dirty script and verify the referring resource and saved script separately. Undo, then test an external rename combined with an external edit. Resolve before repairing references. Repeat the recovery check with unfinished script text and a deferred copy.

The headless `Editor_Script*` cases cover document lifecycle, moves, conflicts, recovery, tolerant analysis, API metadata, search and diagnostic freshness. Additional tests cover saving or discarding after script moves, folder undo with an externally edited sibling, out-of-order build results, JSON pointer navigation and warning-only or informational saves. The build tests combine synthetic protocol events with real compiler diagnostics. The process probe fills both pipes without GUI polling and checks Unicode, punctuation, nonzero exit and forced termination. A second probe loses its parent by force and keeps the lease until it exits. Real builds reject excluded scripts and images, exercise a linked folder on POSIX and check unknown font navigation twice to cover cache reuse.

11. Follow [Build and playtest](Playtesting.md) with a bare project and a disposable copy of ActorDemo. Try invalid text, repair it through Problems and build twice to check reuse. Change a script externally during a build. Confirm a stale build cannot launch.
12. With a build or playtest active, decline closing, then accept it. Open another project and check for late output. Verify the Playtesting directory contains saves and logs after cleaning. Check a released copy of the same game retains its own data.

13. On macOS, launch Starter Adventure with F5. Without switching apps or clicking
    the title bar, check that the game is active (coloured window buttons in the
    default appearance). Click the pier and check that the keeper walks. Click the lantern
    and wait for the keeper to reach it and collect it. Switch away and back with
    Cmd+Tab, then check walking again. Repeat from a fresh Finder launch of an
    exported game. The native `CocoaFocusTests` integration test also simulates a
    stale key-window notification before a click and during an idle event pump.
    On macOS, `DevKit-play-actor` checks the foreground process ID after launch.
    Run it on an interactive desktop without switching to another application.

With SCHUIMM_RUNTIMES configured, build ExportTests and run ExportMatrix.
It uses all four real packages from one installation and exports a configured
bare game, Starter Adventure and ActorDemo. Tests cover damaged packages,
failed build preservation, replacement confirmation, cancellation, extra
files, competing exports, interrupted publication, changed destinations,
platform metadata, permissions and linked destinations on POSIX. The distribution workflow reuses
the driver against assembled applications and runs transferred samples.

On each desktop, test Export Settings from an empty game. Import an icon,
choose it, apply, undo, redo, save and reopen the project. Test the target
list with a damaged runtime. Cancel during preparation, confirm replacement,
verify a backup and simulate an interrupted publication by moving the
destination to its previous name. Follow [recovery](Export.md#recovery).
Run the relocated release without arguments, check its icon, metadata,
window class and ordinary saves and verify playtesting data is unchanged.
Check Mac Gatekeeper on a separately signed and notarized copy. Test the
Linux desktop helper using a temporary XDG_DATA_HOME.

The sample scene is a renderer diagnostic. Artwork and fonts for games remain the designer's choice.

## Distribution verification

The engine workflow owns unit and platform integration testing. The DevKit
workflow tests Editor Core, workspace and document operations, package
compatibility and integrity, assembled host tools and generation separately.
Hosted Windows and Mac tests use the actual release executable with
`--validate-release`. This opens the adjacent archive, checks the index,
entry checksums, compiled definition and identity without creating a graphics
context. A controlled failure is required for a damaged or missing archive.

Tests/Editor/NativeRelease.py reads a minimal export, compares the archive to
the compiler output digest, checks platform metadata and runs the player.
Windows uses the OS loader and version and icon APIs and compares application
manifests. Mac uses lipo, otool, plutil and codesign on a byte-identical
standalone ARM executable. This does not sign the bundle. Linux checks the
desktop helper in temporary XDG storage and runs under Mesa and Xvfb.
Cross-host samples travel in both directions. Restore executable permissions
after transfer. The X11 preview test also samples between a GTK size request
and allocation. Capture must use the X drawable dimensions.

On a GPU-equipped Mac and Windows host run the full DevKit test group,
including preview, build and play-actor. Run the native release script with
the Bare directory, runtime directory, target and `--graphics`. Launch all
three exports interactively after relocation. Check actual native Intel
hardware separately from Rosetta. On a clean Windows VM without developer
tools or VC redistributables launch DevKit, compile, playtest and run a branded
release. Test signed distribution copies on the intended operating systems.
Hosted startup checks cannot establish GPU, signing or clean-machine support.


### Explorer drag and declaration checks

1. Open a copy of ActorDemo. Drag a TTF in File Explorer onto **Fonts**. Verify that the category scrolls into view and the font is preselected. Change the preview text and size, check duplicate IDs, then create a unique ID. Undo and redo the change and check Game Settings.
2. Drag a WAV or OGG onto **Audio** and cancel. Check that the game definition is unchanged. Open **New Audio…** from the category menu and pick a different recording.
3. In **New Cursor…**, switch between a PNG and an animation. Check the image dimensions, hotspot bounds and available clips. Save, reopen and check both kinds of cursor.
4. Duplicate a room and drag the copy onto **Rooms**. Decline once and then confirm. Verify that the source file stays put and undo removes the registration. A drop onto **Interfaces** should have no effect. Verify that dropping a file onto a folder in File Explorer still offers a move.

## Visual authoring checks

Run EditorTests and the two Design checks with the enabled build. On Linux use the Xvfb command above for the GUI suite. The hosted desktop subset includes DevKit-design-failure. The full Linux devkit group also runs DevKit-design with Mesa.

    ctest --test-dir Build/kit -R '^(EditorTests|DevKit-design|DevKit-design-failure)$' --output-on-failure

EditorTests covers coordinate conversion, snapping, transformed picking, locks, partial documents, grouped source edits, cancellation, history, checkpoints, path and document replacement and identity across structural edits. A restricted adapter checks that mixed selections cannot introduce unsupported transforms. DevKit-design creates temporary PNG artwork and reads pixels from two room contexts. It tests explorer selection, mode changes, pan, wheel zoom, transient transforms, Escape, grouped snap, undo, redo, replacement artwork, save and reopen. It also checks editing and undoing a position and tint in the Properties pane, resolved defaults, context menus, the lock column, mixed folder visibility, proportional and single-axis handles, stationary artwork during pivot drags, a restricted tool set, unequal client and framebuffer dimensions, and cancellation on simulated resize and DPI events. DevKit-design-failure injects unavailable graphics and checks access to the other modes. Existing preview and gallery tests cover resizing, project replacement, failure stages and appearance.

On each interactive desktop, use a disposable Starter Adventure and the [control guide](VisualAuthoring.md).

1. Expand a room and filter by child ID. Select overlapping layers from the tree and canvas, cycle and toggle them, then hide and lock one. Scroll the tree and check that eye and lock controls stay aligned to the left of the scrollbar. Compare property labels and values with plain text and check for one blank row between sections, including collapsed sections. Filter out one child and check that folder controls still affect it. Verify the lock disables edits in Properties and that File Explorer points at the room.
2. Drag several sprites with Shift, cancel, then commit. Undo and redo once each. Compare text and icon toggle heights and borders with Fit. Switch tools and toggle Grid, Snap and Overlays independently. Check pressed and released states in light and dark themes and after moving between displays. Hover the red pivot and drag it while white. Resize from each corner and side with and without Shift, including after rotating and flipping. Check the cursor and opposite anchor. Pick and cancel colours, then edit a text colour with an alpha byte. Inspect the JSON diff and reopen after saving. Check that temporary flags never appear.
3. Edit an ID, reorder an array, introduce a missing PNG and break JSON. Repair each in turn. Replace a PNG externally. Check that the selected row cannot move a different element and that valid siblings stay usable.
4. Switch tabs during a drag. Resize panes, move between displays of different density and change appearance. Check pointer alignment, handles, Fit and the colour of the artwork. Close and replace the project with artwork loading. Repeat with build, playtest and export.

### Room composition checks

Run `ctest --test-dir Build/kit -R '^(EditorTests|BareGame|DevKit-composition|DevKit-design|DevKit-design-failure)$' --output-on-failure` on a graphical desktop or under Xvfb on Linux.

- EditorTests exercises absent collections, shared identifiers, limits, atomic grouped commands, overrides, unrelated source spans, conflicts and stale commands. It also covers missing PNGs, independent animation repairs, invalid replacements, locked selections and undoing deletion of malformed entries. It checks actor, rig, text and marker capabilities, changing sprite pages and pivots, equal depth, elapsed time and unsaved dependency changes.
- EditorTests (`Names_*`) compares the names the editor refuses with the compiler, for every keyword, type, native function and enum. It builds a game whose first actor, object and layer have their suggested identifiers, and checks each structured edit that can rename an entity.
- DevKit-design also refuses a reserved identifier in the placement dialog, and DevKit-composition in Properties.
- DevKit-design checks cancelled and successful image drops with a panned viewport at two zooms, project clipboard and undo. DevKit-composition opens ActorDemo's Kitchen and Hall, checking text layout, texture availability and the puppet's multiple draw parts on a real canvas. It resumes Kitchen after a delay in Hall with the child show event suppressed. A reservation test models five 64 MiB images and seventeen font sizes, checking visibility, eviction, spare capacity and recovery without allocating those textures.
- BareGame runs the original empty game and a second composed adventure. The second pass adds a layer, an animated object, a marker and an actor, saves and reopens the room, checks its placements, compiles it with schuimmc and launches the archive in the player.

For a manual pass, open a Starter Adventure. Drag Keeper.png from File Explorer as a layer, then Keeper.anim.json as an object. Place the actor again and compare the two placements. Add a font declaration, a centred multiline label and an artwork-free object. Change the font size in the game declaration. Play, pause, preview another direction, then restart. Verify the preview alone leaves saved text and undo history intact. Change scalar depth and return it to automatic. Check a mixed selection, duplicate it, rename one element, delete the group and undo. Reopen, compile and playtest. On a high-DPI display repeat a drop with Shift held. Confirm missing assets, broken sheets and invalid fonts leave other artwork usable.

### Geometry and environment checks

The same focused command above exercises the following scenarios.

* EditorTests verifies permanent room containers, authored children, point selection across changes, geometry creation and repair, source preservation, grouped deletion, undo, conflicts, actor inheritance, local and projected coordinates, depth references during drags, commits and pastes, identifier-only renames with malformed coordinates, scale map bounds for rooms taller and shorter than the game screen, cyclic composition, camera clamping, navigation policies and map samples.
* DevKit-design selects the Environment branches through Project Explorer, checks selection previews and pinned light previews without modifying the source, creates a linear map from the Perspective toolbar, checks the two-point minimum, undoes creation, changes a temporary camera field, tests empty collection actions and navigation policies, draws and edits a depth line through the contextual controls, checks point selection and undo, draws and cancels local hit rectangles at two zooms, checks the stored coordinates and toggles Camera view. BareGame saves and reopens a composed room with a region, camera, scale map and named light before compiling and launching it.
* On macOS, Windows and Linux, narrow and widen the editor with both side panes open. Check both toolbar rows, the overflow menus, native toggle states and keyboard access. Try enabling individual overlays, turning the master off, drawing a shape, then returning to artwork. Check the original preferences. Switch between empty folders, mixed selections and tabs. Confirm the inspector follows the selected child and contains no command rows. Check F2 and Delete on a named light map, undo the changes and verify that the image is intact. Check that containers survive Delete. Expand a linear map, change a point's percentage, undo and redo. Filter by map name and clear the filter. Test selecting a vertex in either direction. Verify that only supported actions appear and locked selections cannot be modified.
* For an interactive pass, draw a concave walkable area and a disconnected island. Compare Strict and Nearest Reachable. Try a crossing edge and cancel it. Lock and hide each folder. Check a rotated object hit area and an inherited actor area. Move an explicitly lined object, undo and inspect the source. Drag a camera target and toggle Camera view. Change the preview light and sample a single-column grayscale image. Replace the image externally, refresh and check that the old sample disappears. Verify that only authored changes affect Save and Undo.
* Linux CI keeps Xvfb running with `-noreset` between graphics clients. To repeat context creation under the same conditions, run `xvfb-run -a -s "-screen 0 1280x1024x24 -noreset" ctest --preset linux-clang-debug -R '^RenderingTests$' --repeat until-fail:15 --output-on-failure`.

### Interface authoring checks

`Editor_InterfaceComposition` covers scene properties, signed order limits, local transforms, structural transactions, stale edits and invalid source preservation. `Editor_InterfaceContext` checks sample substitution, animation, isolation, resolution and pixel alignment. `Editor_InterfacePicking` checks transformed hit areas, scene ties, alpha rejection, blocking layers and modality. `Editor_InterfaceSpriteCoverage` exercises adjacent frames, mirrored pixel boundaries and transformed sample hotspots. `Editor_MissingInterfaceContext` checks missing resources and clearing temporary warnings. The native composition test injects contextual font, animation, texture and budget failures and checks their severity and location. `DevKit-composition` exercises the ActorDemo interfaces after the room checks. `BareGame` authors, reopens, compiles and launches a project with an interface.

For a manual pass use a disposable ActorDemo copy on each desktop.

1. Open MainMenu. Edit a label and a button rectangle. Move the entire scene and compare child positions in JSON. Undo and redo, cancel a drag, then switch between all three views.
2. In Inventory choose Kitchen as background, include VerbBar and Notice, add Coins and Orb, move a sample and test picking. Hide and restore other scenes. Check the edited scene stays selectable under a higher order modal scene.
3. Try multiline dialogue, an empty label and a Saves thumbnail. Inspect wrapping, outlines and image size. Clear samples and check that the modified marker and undo history are unchanged. Inspect PauseMenu, VerbCoin and Preview as well.
4. Narrow the window, try overflow commands, change display scale and appearance, and check keyboard navigation, colour controls and pointer alignment. Change an included resource in another tab and check refresh.
5. Save an authored edit with samples visible. Reopen, build, play and export. Verify the authored layout persists, samples are absent and scripts still control visibility and behaviour.

## Definition checks

Editor_DefinitionActors, Editor_DefinitionMedia and Editor_DefinitionScripts exercise ActorDemo playback and authored edits, grouped references and explicit behaviour creation. DevKit-composition also drives the actor and item inspector, declaration selection, font layout, pixel inspection and WAV and Ogg play, pause and stop on a silent device. Check audible output separately.

For a manual pass, use a copy of ActorDemo. Compare both Striders while turning, overlap Puppet's gesture and face channels, then inspect a decorative actor. Edit and undo a polygon, a facing override and speech positioning. Drag Coins' hotspot and compare the Orb's frame pivots as a cursor. Inspect both static and busy cursors, a font, voice, effect and music. Switch tabs during playback. Replace a PNG externally, check RGBA, then restore it. Check narrow toolbars, keyboard navigation, light and dark appearance and scaled displays.

Create traditional and rigged actors using existing artwork. Create a script with a designer-chosen function name, then undo and redo. Save All, reopen and build. Play and export. Confirm preview-only text, playback settings and cursor selections leave the sources and exported game unchanged.

## Spritesheet checks

The `Sheets_*` cases in EditorTests cover the projection of broken sheets, every edit, naming, references by alias, conflicts, incremental repair and undo. They also check paths that are written differently, repair every pair of independent defects in both orders, compare the editor's checks with the runtime decoder on over a thousand malformed sheets, and use sheets at the exact limits of the format. DevKit-sheet prints how long the largest sheet takes to open, select, paint and change. One case builds an edited copy of ActorDemo and compares the compiled sheet and rig with the pivots that the editor shows. SpriteSheetTests cover the `pivots` property. A compiled asset test covers its effect on every consumer. DevKit-sheet needs a supported display.

For a manual pass, use a copy of ActorDemo and the [guide](Spritesheets.md).

1. Create a sheet with two images. Add a grid, name its cells, leave one unused and draw a manual sprite beside the grid.
2. Set the default pivot of the grid and an individual pivot for two cells. Change the default and check that the two stay. Reset one. Compare the marker in Isolate at several zoom levels and display scales.
3. Rename and remove a sprite that Puppet uses. Check the grouped undo and the tabs that open.
4. Replace an image with a smaller one, repair the entries one by one, then undo everything.
5. Narrow the window, use the overflow menus and check light and dark appearance.
6. Save All, reopen, playtest and export. Check that the feet of the figure stay on their place.

## Animation checks

The `Animations_*` cases in EditorTests cover the projection, every edit of clips, exposures and aliases, pasting between resources, the exact limits and the references in every resource type. One case repairs a resource with many independent errors, starting with each of them in turn. Another repairs every pair of 18 problems in both orders, and checks that the other value stays as it was written. References are also checked in malformed resources of every kind, in missing and conflicting documents, with paths that are written differently, and through several renames in one change. Undo and redo of a rename have to change every document or none. Another removes or replaces every value of a resource and checks that the editor and the runtime accept the same results. Others check the order of the artwork that the dialog lists, the thumbnails, the dragged rectangle, and the scale, ruler and playhead moves of the timeline, up to the greatest clip length. They compare the preview with the runtime's player at six frame rates, also 13 FPS, with irregular steps, changing speeds, pauses and restarts, and check preview ranges, edits during playback and onion skins. The events that the preview passes are compared with the runtime as well, and checked for repeats, ranges, large steps and the limit on their number. Event operations are checked up to the limits. A randomised case changes exposures and compares where every event ends up with the exposure frame that it was on.

`Animations_BuildPlaysWhatTheEditorShows` makes an animation from nothing with the operations of the editor: two spritesheets, two texture pages, an individual pivot, a cropped image, changed holds, events and a renamed clip that a room uses. It saves and builds the project with the compiler. The compiled clip must have the drawings, pivots, holds, FPS and events that the editor showed, and the runtime's player must report the same frames and events as the preview.

DevKit-animation drives the editor itself and needs a supported display.

For a manual pass, use a copy of ActorDemo and the [guide](Animations.md). Do not edit JSON.

1. Create an animation with one clip. Add drawings from Cook and Walker with different holds, and a lamp PNG.
2. In **Edit Image**, crop the lamp to its head and put the pivot at the bottom centre.
3. Duplicate, drag and split exposures, and drag the end of a block to change its hold.
4. Add two events and drag one. Turn on **Events Follow**, change a hold before it and check that it stays on its exposure.
5. Play, change the speed, play a part of the clip and turn on the onion skin. Change the FPS and the loop setting of the clip.
6. Place the clip in Courtyard with **New Animated Object...**. Rename the clip. Check that the room follows, then undo and redo.
7. Save All, close and reopen the animation. The timeline must fill a useful width.
8. Run the game. Compare the drawings, footing and timing with the preview.
9. With **Events Follow** on, remove an exposure that has an event and try each answer. Turn the loop off, drag an event to the end of the clip and play. Turn the loop on and cancel. Undo until the tab is unmodified.
10. Narrow the window, use the overflow menus and check light and dark appearance.

## Rig checks

The `Rigs_*` cases in EditorTests cover the projection, every edit, names, parents, duplicates, draw order and the exact limits. `Rigs_ShowWhatTheGameShows` compares the canvas with the runtime's own pose for 60 random hierarchies with mirrored, flat and sheared nodes, in any order of declaration. Others drag nodes below turned, uneven, mirrored and flat parents and compare the preview with what is written, repair every defect in any order, and change spritesheets and images behind the rig. The `RigClips_*` cases cover who plays a clip, copies, unplayed clips, deleted nodes, resources that cannot be read, stale decisions and failures while files are written. Undo and redo have to restore every resource.

`Rigs_BuildPlaysWhatTheEditorShows` is the acceptance workflow. It makes a rig from nothing with the operations of the editor: a root without artwork, sprites from two texture pages, an image with a crop and a pivot, moves, a turn, a scaling, draw orders, another parent and a copied branch. It renames a node whose clip another rig plays too, undoes and redoes everything, saves, opens the project again and builds it with the compiler. The compiled rig must draw exactly what the canvas showed, and the copied clip must move the renamed node.

DevKit-rig drives the editor itself and needs a supported display.

For a manual pass, use a copy of ActorDemo and the [guide](Rigs.md). Do not edit JSON.

1. Create a rig with a `root`. Add a torso from Puppet's spritesheet, and a head, eyes and two arms below it. Give one node a PNG image. Puppet's spritesheet has two texture pages: use sprites from both.
2. Move, turn and scale the parts on the canvas, with and without **Snap** and Shift. Press Escape halfway through a drag.
3. Change opacity, tint and a mirrored scale in Properties. Clear a field.
4. Send one arm behind the body. Check that its row stays below the torso.
5. Drag a row onto another parent. Its values in Properties must stay the same. Duplicate an arm with everything below it.
6. Hide and lock nodes with the icons of Project Explorer. The tab must not become modified.
7. Create an actor with the rig and Puppet's `idle` clip. Rename `head` in the rig and accept the copy of the clip. Check that Puppet still plays its own clip. Undo and redo.
8. Save All, close and reopen the rig. Add the actor to a room and run the game. Compare it with the canvas.
9. Delete a node that the clip moves, and try each answer. Undo.
10. Narrow the window, use the overflow menus and check light and dark appearance.

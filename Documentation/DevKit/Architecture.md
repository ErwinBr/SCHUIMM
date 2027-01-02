# SCHUIMM DevKit

The native DevKit provides project setup, [resource and document management](Resources.md), [script editing](Scripts.md), [build and playtesting](Playtesting.md), [visual resource editing](VisualAuthoring.md), a dockable workspace and an embedded rendering example. See [Building](Building.md), [Projects](Projects.md), [Design System](DesignSystem.md), [Controls](UIComponents.md), [Embedded Rendering](EmbeddedRendering.md) and [Testing](Testing.md).

## Ownership

* The wx application owns windows, menus and the event loop. ResourceDesk connects the two explorer views, tabbed editors, Properties and Problems to an Editor Core session. The frame manages project changes and workspace preferences.
* `Source/Editor` builds `Schuimm::Editor` with the DevKit or the headless tests. It uses SCHUIMM filesystem operations, `AssetPath`, the strict JSON decoder and `decodeGameResource`. No wx types, graphics device, compiler or running game are required. The UI converts strings at its boundary and handles `Result` and `Status`.
* The frame prepares a candidate session before asking to close open tabs. A failed candidate leaves the current session intact. On close the controller stops monitoring and releases views before disposing of the session.
* The DevKit links the OpenGL device directly. The separate DevelopmentPlayer and test fixture link the game launcher. The runtime, compiler, standalone player and exported games have no dependency on the DevKit.

## Source documents

`DocumentPage` hosts wxStyledTextCtrl for JSON and script source. `SourceView.cpp`
maps editor events to Session commands and projects byte ranges onto the control.
The shared document owns the UTF-8 buffer, baseline and history through the session.
Script documents bypass the JSON decoder. Only open scripts need cached presentation data.

`Source/Editor/Script.cpp` uses `Schuimm::ScriptLexer` for tokens and indentation.
A tolerant walk over the tokens derives outline and fold levels. The UI debounces
updates and the session reuses analysis for unchanged content. Completion and
signature help read the keyword table and the core and adventure interface
declarations once. No game session, VM initialisation or compiler invocation is needed.
`entityNameProblem` asks the compiler library's `checkExternalName` whether an
identifier can be used, so the reserved names are listed only in the compiler.

Problems carry a severity, origin, asset path and message. JSON pointers identify
resource fields. Source locations use one-based lines and UTF-8 byte columns with
a byte length for the selection. These can differ from displayed columns after
tabs or multibyte characters. Search matches and diagnostics carry a content
fingerprint to reject stale locations. `Session::setCompilerProblems(build, reports)`
replaces the compiler batch and leaves other origins intact. Use increasing build
numbers within a session. A late batch from an older build is ignored.

Reports can identify JSON properties, script ranges, media, missing assets or
the project as a whole (empty path). File navigation requires an exact match
in the project index or open documents. A compiler location needs the fingerprint
of the actual input to select text or mark a range. Reports without it remain
visible as build results. The editor never fills in a revision from a newer buffer.
The compiler supplies actual input revisions for script ranges and converted
JSON decoder failures. The project build number identifies a complete batch.
Editor Core republishes accumulated compiler reports together, preserving
earlier messages from the same process. Local validation remains independent.

Search walks the inventory on the
calling thread and checks cancellation between files.

## Build ownership and lifetime

`ResourceDesk` owns one `editor::Build` per attached session. It maps menu,
toolbar and keyboard actions to the same operations. A private monitor drains
stdout and stderr and watches for exit independently of the GUI. A 50 ms
timer transfers buffered output and applies state changes on the GUI thread.
Modal commands can defer session work without blocking the child. Each
stream buffers up to 2 MiB between transfers. Overflow preserves the opening
and recent output with an omission marker that fails compiler framing. The existing watcher and document timer
continue reconciling the inventory. Build and playtesting operations use no
callbacks into a closed project.

`Build` holds the resolved host tools, output paths, operation, input identities,
build number, [event stream](../Scripting/BuildProtocol.md) and process. It
refreshes the session, checks conflicts and calls the existing Save All before
starting the compiler. An OS file lease protects the generated directory through
the end of the player session. Each child inherits a reference to the same
locked file description (POSIX flock) or exclusive file handle (Windows).
A parent crash leaves surviving tools protected until their handles close.
Cleaning targets only the owned cache, input manifest and archive. Links, reparse points, unexpected cache roots and
multiply linked cache files fail preflight. Use a private, trusted local
filesystem. The checks cannot exclude a second writer racing a checked path.

The state machine runs from saving and preparation through compilation and
archive verification. Verification checks the archive header and index, size and
fingerprint, reading at most 4 MiB of payload per timer turn. Cancellation takes
precedence until verification accepts the result. It terminates the owned
compiler process or abandons verification and never launches a game. Atomic
archive publication and cache recovery belong to the existing game compiler.
Saving, directory inspection, final inventory refresh and archive index decoding
are synchronous and can take time on large projects.

The pre-build inventory captures paths, file identities, modification times and
content fingerprints. The editor publishes Inputs.json with exact relative
paths and fingerprints of eligible files. The compiler checks membership and
each path component before reading and checks the actual bytes against that
fingerprint, including on incremental builds. Script, resource and media
reads use the same restricted asset locator. Resource revisions for cross-file
errors come from the decoder input or the source read before cache reuse.
The final refresh rechecks these before launch. Changes
to any indexed asset conservatively invalidate the result, including edits to
other scripts with global declarations. The player runs from the archive and
continues using it after editor changes. These checks run against a live filesystem. An external edit restored between observations
or a change after the final check can escape detection. Avoid concurrent writers.

`Process` uses explicit arguments and a working directory with POSIX exec or
Windows CreateProcessW. Polling both pipes avoids blocking on a full output
stream. The development launcher accepts `--development-v1 DATA DEFINITION`
followed by `--game ARCHIVE --save-dir DATA/Saves`. It validates the asset path
and uses the shared launcher to read the definition from the archive. The
player reports readiness after game-session initialisation. Until then the UI
is launching, with a 60-second timeout. Stop closes the parent's input pipe.
The game requests ordinary shutdown on its next update. After three seconds
the controller can forcibly terminate that child, including a suspended game.
On close the workspace waits for exit with an option to stay open. The
controller owns the process and discards its stream before releasing the session.

## Local state

`fs::userDataDirectory()` supplies the base directory for `org.schuimm.devkit/Preferences.json`. This is Local AppData on Windows, Application Support on macOS and XDG data home (default `$HOME/.local/share`) on Linux. Keep these paths outside project files and save games.

Preference version 1 stores normal window bounds (screen position and DIP dimensions), maximisation, appearance, optional source editor settings, up to ten recent paths and a separate version 1 wxAUI perspective. The latter is local to this application. A length limit, checksum for accidental corruption, pane names and a central notebook check protect restoration. A missing or unreadable file or unknown preference version starts with defaults. A damaged perspective alone need not discard the other settings. Window and floating pane bounds are constrained to available work areas. Clear recent history from Preferences. Use **View → Restore Default Layout** to reset the panes. For a full reset, move the preferences file aside with the app closed.

## Decisions for later parts

The [visual editor](VisualAuthoring.md#implementation-boundaries) follows the [Editor Core contract](Resources.md#editor-core-contract). The current text, saved baseline, schema references and undo commands belong to the session. Recreate views from that state. Scene composition validates individual entries with the corresponding room or interface decoder so unrelated unfinished entries can remain in the document. Selection, preview players, artwork caches and the project-local scene clipboard belong to the editing workspace. Animation evaluation uses the engine actor library with editor sources. It requires no game or script session.

[InterfacePreview](../../Source/Editor/InterfacePreview.h) composes disposable views of the active interface, optional room, included interfaces and samples. Plane zero owns edits. Other planes and sample items participate in rendering but cannot enter ordinary selection or transform transactions. The shared canvas tracks dependency revisions and serves the whole composition from one artwork cache. Scene translation and pixel alignment are applied for display and picking. Child placements remain local in source. The build pipeline reads documents only.

## Cross-platform export

[Export Game](Export.md) adds package preflight, preparation and publication
to the existing build controller. Editor Core has no wxWidgets dependency.
The last output directory and target selection are local preference fields.
The empty and starter project generators are compiled into the application.

## Inventory monitoring

A session owns at most one scan. The worker receives project paths, a
cancellation flag and a private index cache for lightweight scans. Watcher
notifications invalidate matching cached entries. Periodic full checks
fingerprint files off the UI thread, checking for cancellation between
files and at most one MiB of media hashing at a time. Session closure
requests cancellation. A replacement session cannot receive the old result.

The GUI checks the initiating revision, project guard and a metadata-only
snapshot before applying results through the normal conflict and relocation
logic. Synchronous refresh invalidates outstanding work. The build and export
pipeline still performs mandatory full input checks. Copying cached models,
checking directory membership and stamps, and updating validation and views
remain foreground work. These costs grow with file count and document size.
Closing may wait for an in-progress read or decoder. Avoid concurrent writers
on removable media. Application data initialization checks each parent for
links and non-directory entries independently of preference loading.

## Definition and media previews

Editor Core's DefinitionView projects the current actor, item or game declaration into the shared scene using the editor dependency snapshot. ActorInstance and ArtworkAnimation own disposable playback. Frame bounds and poses come from runtime evaluation. DefinitionEdit patches authored fields only. Session::editTogether checks participating document identities and source snapshots before applying grouped edits. New associated scripts use the existing file transaction journal. Named media live in the game buffer. The editor tracks the selected declaration by group and identifier when array indices change.

VisualPanel owns the temporary sample and playback options. The existing texture and font workers verify input fingerprints. RecordingPreview owns a separate audio device on a worker, streams Vorbis and decodes bounded WAV data. Suspending the panel releases the worker and device. Closing a tab leaves no audio controls attached to the player process.

## Artwork references

[Artwork](../../Source/Editor/Artwork.h) has what sprite animations and rigs share: local names of spritesheets, and artwork that is either a named sprite or an image with a rectangle and pivot. `ArtworkProjector` is the base of the projections. It checks every property on its own with the readers of the runtime and reports what is wrong. `ArtworkEdit` is the base of the edits. It owns the snapshot, the spritesheet names and the changes of one artwork entry. `Trace` and `tolerated` decide which problems an edit may leave. A problem belongs to an entry, and each edit knows where its entries came from.

## Rig editing

[Rigs](../../Source/Editor/Rigs.h) is the Editor Core part of the rig editor. `readRig` projects a document into nodes in declaration order. A node is addressed by its place in the file, because a broken rig may have nodes without a name or with the same name. A name that occurs twice means its first node, as it does for its children. Nodes in a cycle and nodes with an unknown parent have no `above`, so every walk through the hierarchy ends.

`previewRig` turns the projection into a runtime `Rig` for `Pose::evaluate`. For a correct rig it equals the result of the decoder. Otherwise it leaves out the nodes whose place is unknown, with everything below them. The editor has no transformation mathematics of its own.

`RigEdit` holds one authored change. Nodes never change places in the file, because their order decides between equal draw orders. New nodes and copies come at the end. Reparenting writes the parent and nothing else. `bringForward` and `sendBackward` move a node past its neighbour in the drawing order and change as few draw orders as possible. Deleting a node with children needs a decision about them. `renamed()` and `removed()` tell which names keyframe clips may miss.

`rigTree` has the rows of Project Explorer. Nodes are numbered by their place in the file, so `followRig` tells where each row is after the text changed. A node follows its name, or its place when it is the only one with another name. The selection and the open branches use it. Undo and redo bring back the selection that was made in the same text.

[RigPanel](../../Applications/DevKit/RigPanel.h) is the design view, with its canvas in [RigCanvas.cpp](../../Applications/DevKit/RigCanvas.cpp). `RigScene` is what the canvas shows: `previewRig` evaluated by the runtime's `Pose`, with drawing order, transforms, opacity and tint taken from it. It also measures and picks. Picking maps the point back with the checked inverse of each transform, so artwork without a size is never hit, and asks the canvas whether a pixel is solid. Without a working canvas the nodes can still be edited.

`RigGesture` is a drag: it starts from the written rest values, maps the pointer into the space of the parent with a checked inverse, and never takes an evaluated transform apart. It refuses a parent without a usable inverse. `RigScene::place` shows its values during the drag, and `RigGesture::write` puts only what changed in one `RigEdit`. The panel drops the gesture when the document, the selection or the right to edit changes, so a drag never reaches another revision.

A row of Project Explorer can be dropped on another row of the same resource when its view says so (`DesignView::carries` and `carry`). The rig panel uses it for another parent, which changes only the parent reference. `RigEdit::bringForward` and `sendBackward` never reorder the `nodes` array. They take the locked nodes, leave those alone when there is another way, and refuse otherwise. `RoomNode::note` is text behind the label of a row that is not part of its name.

The eye and padlock are marks on node numbers in the panel (`markOf`, `toggleMark`). They follow their nodes with `followRig`, and never reach the document. A locked node refuses commands and Properties through `canModifyEntries`.

The panel publishes every change with `commitRig` ([RigDialogs](../../Applications/DevKit/RigDialogs.h)). It first lets `RigEdit::check` look at the rig itself, so nobody answers questions for a change that is refused anyway. Then it asks for the decisions that `affected()` shows are needed, in one dialog, and commits with that `ClipResolution`. When the commit refuses an answer, the clips are looked up again and the dialog returns with the earlier answers. An unfinished rig is reported in Problems as information, next to the error of the runtime decoder. The questions about spritesheets are shared with the animation editor ([ArtworkDialog](../../Applications/DevKit/ArtworkDialog.h)).

### Keyframe clips of a rig

A clip names nodes but no rig, so the same name in a clip proves nothing. Only actors connect clips to rigs. [RigClips](../../Source/Editor/RigClips.h) looks for the clips with tracks for a renamed or deleted node, and for the actors that play them. Unsaved documents count. Paths are compared as the project index writes them.

| Clip | Played by | When a node is renamed or deleted |
|---|---|---|
| Own | Only actors with this rig | Changes in place |
| Shared | Also actors with another rig, or without one | Needs a path for a changed copy. Every mapping of this rig's actors moves to the copy. The clip itself and its other actors stay as they are |
| Unbound | No actor | Needs a decision: change it too, or leave it |
| Not reported | Only actors with another rig | Stays as it is |

Tracks of a deleted node need another node or an explicit deletion. `ClipResolution` has these decisions. `RigEdit::commit` finds the clips again, and refuses when a decision is missing or was made for another situation. It also refuses a second track for the same property of a node, a clip without tracks, and clips or actors that it cannot read when they may be involved. What the runtime could read and bind before, it must be able to read and bind afterwards.

The rig, the clips, the copies and the actors are one undo step. A copy is written to disk at once, like a new script, and Undo removes it. The other resources are changed as open documents and still have to be saved. Names of events and text in scripts never change.

## Sprite animation editing

[Animations](../../Source/Editor/Animations.h) is the Editor Core part of the sprite animation editor. `readAnimation` projects a document into spritesheet aliases, clips, exposures and events, including documents that are unfinished or broken. Each exposure has the drawing that the game shows, or none when its artwork is missing. `SheetStore` (in Artwork) keeps the projected spritesheets until their text or images change.

`AnimationEdit` holds one authored change on a snapshot, like `SheetEdit`. Its commit compares the problems before and after the change. Exposures move, so the edit keeps the origin of each one. A problem may stay with its own exposure and with the copies that the designer makes of it (duplicate, split, or paste in the same clip), and never comes to another one. A problem of an event is recognised by its frame and name instead. That is enough, because every edit of an event checks the values that it writes. A repair may make other problems visible, such as an unknown sprite once its spritesheet is found. The runtime decoder checks every finished resource before it is published.

Copied exposures carry the path of their spritesheet. Pasting looks up the alias of that path and adds one when there is none. An alias with the same name but another spritesheet is never used.

`clipUses` finds references to clips in actors, rooms, interfaces, inventory items and cursors. Renaming or replacing a clip publishes all of them as one undo step. References are compared by the path that the runtime would load (`values::assetPath`), and are written back as they were. Renaming, removing or reassigning a spritesheet alias refuses when a part of the animation that cannot be read may use it. Only an alias whose spritesheet does not exist can always get another one, because that is a repair. The dialogs that settle such references are shared with sprites ([ReferenceDialogs](../../Applications/DevKit/ReferenceDialogs.h)). [Values](../../Source/Editor/Values.h) has the readers and repairs of single values that the spritesheet and animation editors share.

[AnimationPanel](../../Applications/DevKit/AnimationPanel.h) is the design view. It shows one clip and implements [DesignView](../../Applications/DevKit/DesignView.h). Clips and spritesheet aliases are rows in Project Explorer. Exposures and events have keys for selection, but no rows.

The timeline has a part that knows no resource, for exposures now and keyframes in Part IV. [Timeline](../../Source/Editor/Timeline.h) in Editor Core holds its calculations: the scale with zoom and scrolling, the steps of the ruler and the moves of the playhead. A clip only supplies its length and its boundaries, which are the starts of exposures or the keyframes. [TimelineView](../../Applications/DevKit/TimelineView.h) is the native window with the ruler, playhead, gestures and keys, and `TimelineBar` has its buttons and readout. A derived view paints the contents of one kind of clip and handles the mouse there.

[ExposureLane](../../Applications/DevKit/ExposureLane.h) derives from it for exposures. It paints only the blocks in view and finds them by binary search. It reports finished gestures to the panel and edits nothing. The playhead is no part of the document, undo or the selection.

[ClipEvents](../../Source/Editor/ClipEvents.h) in Editor Core edits the `events` of any clip. It knows a clip only by its length and whether it loops, so keyframe clips can use it too. Events stay where they are in the file unless the order on one frame changes. [EventStrip](../../Applications/DevKit/EventStrip.h) draws and drags them as part of every TimelineView.

Every change of the exposure sequence goes through `AnimationEdit::rearranged`. It knows where each old exposure went and keeps the events on their frames or, with `eventsFollow`, on their exposures. Events without a place are listed in `displaced()`, and a commit refuses the edit until `settleEvents` moves or removes them. The same holds for an event on the end of a clip that becomes a loop.

[PreviewPlayback](../../Source/Editor/Playback.h) in Editor Core owns the playhead and plays any timeline from its length, FPS and loop setting. It has no clock of its own. It gives the preview range to the runtime's `AnimationPlayer` as a clip, so positions, speed and the end of a clip are the game's own integer arithmetic. The range includes its start and excludes its end, and a repeating preview never passes what lies outside it. Moving the playhead restores a paused player state, so it passes nothing either. The controller remembers that the playhead was put there: playing from the last frame then starts again, while playing after a pause on that frame goes on. A keyframe clip may also need the pose at its very end. The playhead cannot stop there yet: `seek` ends at the last timeline frame. Part IV has to add that. An edit rebuilds the clip at the same position. Events in the range belong to that clip, and the runtime's `forEachCrossedEvent` reports them with its own limit. A repeating preview of a clip that plays once passes the events on its end just before those on its first frame. The last eight are kept for display. No handler is run. The panel's timer measures real time and limits a step to 0.25 seconds, as the game does.

`onionSkins()` chooses the neighbouring exposures. The panel asks the artwork cache for the image on the canvas first, then the onion skins, then the other images of the clip, as far as the 256 MiB budget allows. [Thumbnails](../../Applications/DevKit/Thumbnails.h) makes its pictures, and those of the [artwork dialog](../../Applications/DevKit/ArtworkDialog.h), on one worker. It reads files through the same checks as the canvas, keeps at most 512 pictures and never keeps a decoded page. Copied exposures are shared by the animations of a project and name the file of their spritesheet, not its alias.

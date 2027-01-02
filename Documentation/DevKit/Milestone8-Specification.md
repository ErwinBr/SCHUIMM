# SCHUIMM — Milestone 8: Animation Studio

**Status:** Agreed scope; implementation planned in five parts.  
**Dependency:** Milestone 7 — Visual Authoring.  
**Purpose:** This document is the authoritative scope for Milestone 8 and should be retained in the repository throughout all five parts. It records the decisions agreed with the designer, not an assertion that the features have already been implemented.

## 1. Goal and completion criterion

Extend the existing native wxWidgets DevKit so designers can create and edit the animation resources already supported by SCHUIMM's runtime, without needing to hand-edit JSON for ordinary animation authoring.

Starting with PNG artwork, a designer must be able to create a multi-page spritesheet, define its sprites and pivots, create traditional sprite animations, create a hierarchical rig, animate its properties using keyframes, create animation events, preview individual and combined animations, associate them with gameplay resources and build, playtest and export the game.

This is primarily a visual authoring milestone, not a redesign of the runtime animation system. Reuse the implementation introduced in Milestone 4.10. Preserve the resource model and playback semantics unless this document explicitly specifies an extension (individual grid sprite pivot overrides).

## 2. Shared design and architectural requirements

- Integrate the editors into the existing DevKit. No separate application, parallel GUI framework or independent Animation Studio workspace.
- Retain Design, Properties and JSON editing modes. The same authoritative document backs every mode.
- Reuse the GUI-independent Editor Core, shared engine renderer, resource decoders, animation time, playback and pose evaluation, as applicable. Keep DevKit dependencies out of the game player and runtime libraries.
- Reuse the existing native appearance, shared colours, fonts, margins, padding, toolbar conventions, icons, dialogs, docking, zoom, panning, snapping, selection and transformation behaviour.
- Represent texture pages, grids, sprites, animation clips and rig nodes under their owning resources in Project Explorer. Do not introduce a separate Scene hierarchy panel. Rig nodes use actual parent-child relationships. A timeline may have track labels as necessary for timeline editing.
- Put the reusable, resizable timeline within the relevant document's Design view. Do not make it an unrelated global timeline panel.
- Maintain document isolation and use the same undo/redo history, grouped transactions, explicit saves, recovery copies, external-change monitoring, conflict handling and Problems integration introduced in Milestones 6 and 7.
- Editor documents may be incomplete or temporarily invalid. They are separate from immutable, strictly validated runtime resources. Valid field-level repairs must remain possible when another section is broken; do not rely on comparing only the first decoder error.
- Do not silently normalize, replace or discard invalid authored fields or unrelated JSON content. Keep malformed or unsupported states diagnosable and recoverable through the existing editors.
- Preview state is not authored gameplay state: selection, zoom, playheads, sample speed, preview rig, preview playback range, reference clips, editor-only hide/lock states and onion skin settings must not affect game documents, builds or saved games. Persist editor preferences only through the appropriate editor state mechanism, when useful.
- Bound work and memory when inspecting large image pages, grids, long timelines and large rigs. Preserve native platform support and the existing export/build architecture.
- All new structured operations must be validated, transactional and undoable; protect against stale gestures, concurrent external updates and read-only/build-locked documents.
- Do not add designer-facing runtime animation seeking functions for editor scrubbing. Use shared engine time, direct sampling and, where needed, a narrowly scoped internal preview API. Do not dispatch gameplay lifecycle or animation event handlers in the editor.

## 3. Resource model and terminology

| Authored resource | Visual editor |
|---|---|
| `*.sprites.json` | Spritesheet editor |
| `*.anim.json` | Traditional sprite animation editor |
| `*.rig.json` | Rig editor |
| `*.clip.json` | Keyframe animation editor |
| `*.actor.json` | Existing actor editor (integration) |

- A **sprite** is an image reference, source rectangle and pivot; it is not a timeline frame. Spritesheet sprite names are unique throughout the sheet, independent of texture page.
- A **texture page** is an existing PNG image, not generated atlas output.
- A **grid** defines regular cells, row-major, with a name or null for each cell.
- An **exposure** is one drawing shown for a specified number of timeline frames (hold).
- A **rig** is a reusable hierarchy of nodes; a **node** may have artwork or simply provide an attachment/transform.
- A **keyframe clip** is a reusable set of tracks targeting named node properties. Clips are not authored with a mandatory rig reference.
- A **pose** is the result of runtime rest values and clip contributions at a given moment.
- A **playback channel** is an independent playback contribution managed by the existing runtime. Latest-started contribution wins per animated property, base included.

See the repository's existing Architecture documentation: Sprites.md, Animation.md, Rigs.md, Actors.md, ResourceFormats.md and the DevKit architecture and visual authoring documentation. Preserve its conventions and limits unless explicitly changed below.

## 4. Part I — Animation foundations and spritesheet editor

### 4.1 Foundations

- Extend document dispatch, editor workspace and nested Project Explorer support for animation-related resources.
- Provide reusable GUI-independent editing/selection/preview infrastructure where it is genuinely shared. Reuse the existing visual canvas and engine renderer rather than constructing an independent rendering stack.
- Introduce resource-specific spritesheet creation and editing. Keep the existing JSON and Properties modes available, and allow creation of an unfinished sheet before media exists.
- Establish project reference inspection and transaction primitives needed to support safe sprite and page edits now and future animation editors later. Complete the cross-resource workflow integration in Part V.

### 4.2 Spritesheet authoring

- Add, rename, replace and remove texture pages. Choose an active page for editing, and preview actual source artwork with transparency, zoom, pan, fit and 100% inspection.
- Support multiple pages, several grids per page, manually defined sprites and a mixture of both on the same page. Respect existing runtime limits and permit legal overlapping sprite rectangles.
- Create, inspect, edit and remove grids with numeric origin, cell dimensions, columns, rows, spacing, default pivot and cell names. Show their coverage and validation, including unused cells. Preserve row-major identity and avoid silently discarding names or overrides when dimensions change.
- Provide automatic sequential naming using prefix, starting number and digit count; preview and validate the resulting names before committing. Individual cell names remain editable; null denotes an unused cell.
- Create and edit manual sprite rectangles by direct canvas manipulation and numeric properties. Allow moving a manual sprite between pages without changing its name or breaking references, when the destination rectangle is valid.
- Display and select individual sprites through both the canvas and Project Explorer, with a clear distinction between grid cells and manual sprites. Provide an isolated sprite preview showing its origin/pivot. Support multi-selection where appropriate, including multi-sprite pivot operations.
- Keep source images read-only. No automatic atlas generation, packing, splitting, trimming or alpha-region detection.

### 4.3 Agreed extension: per-grid-sprite pivot overrides

A grid retains its shared default pivot and gains an optional sparse object, `pivots`, keyed by the names of its own named cells.

```json
{
    "page": "hero",
    "origin": [0, 0],
    "cell_size": [64, 128],
    "columns": 4,
    "rows": 1,
    "pivot": [32, 128],
    "names": ["walk_01", "walk_02", "walk_03", "walk_04"],
    "pivots": {
        "walk_02": [30, 128],
        "walk_04": [35, 126]
    }
}
```

The example resolves to four ordinary sprites, each with its own pivot. An omitted `pivots` object or omitted entry means inheritance from the grid default (itself subject to the existing default). Validate the override object, identifiers, membership in this grid's named cells, and finite coordinate values using the same pivot conventions and limits as existing sprites. An override may lie outside its source rectangle. Reject orphan overrides or invalid values in runtime resources. Existing grids without overrides remain valid; no special legacy migration subsystem is required.

The editor must distinguish inherited and overridden pivots. Support numeric editing, direct dragging, presets (such as top-left, centre and bottom-centre), applying a pivot to multiple selected cells, editing the grid default and resetting overrides to inheritance. An explicit override remains independent when the default changes. Rename a cell and its override atomically. Remove an override when its cell is deliberately removed, subject to reference protection. Preserve overrides by sprite identity during other grid edits.

Do not convert cells into manual sprites to customize pivots. The resolved `SpriteDefinition` already contains an individual pivot; keep the downstream animation and rendering model unchanged. Ensure compiler/resource dependency tracking, compiled output, save compatibility and previews consume the same resolved pivots. Follow the repository's documented resource version policy.

### 4.4 Reference safety and acceptance

- Page name changes update all local grid/manual references atomically. Sprite renames update all known structured users in animation resources, rig rest sprites and keyframe clip sprite values, including aliases and unused/open documents, in a single undoable grouped transaction. References by opaque script strings are not rewritten.
- Do not silently delete referenced sprites/pages or drop named cells through grid resizing. Require dependencies to be resolved or an explicit safe operation; unknown or malformed related data must not be overwritten speculatively.
- Test decoder validation and per-cell/default resolution, page/grid/sprite operations, progressive repair, reference repair and undo/redo, change propagation and preview correctness, including out-of-rectangle pivots and images spanning multiple texture pages.
- Extend DevKit automated smoke tests and manual authoring procedures. Build/playtest/export an existing project with the new pivot format, verifying the compiled animation and rig consumers agree with the editor.
- Update the architecture documentation for the pivot extension and the DevKit documentation for Part I. Preserve this complete roadmap for Parts II–V.

## 5. Part II — Traditional sprite animation editor

- Visually manage `*.anim.json` resources, named clips, spritesheet aliases and mixed artwork sources (sprites from multiple sheets/pages and direct PNG references). Create unfinished resources and clips; ordinary workflows require no raw JSON editing.
- Support drag/drop or selection of one or more sprites/images, sequential insertion, standalone image crops and custom pivots. Generate aliases conveniently and expose alias management.
- Implement a thumbnail exposure timeline. Width corresponds to hold duration at the clip's FPS; the ordered list of exposures determines length. Support insert, replace artwork without changing hold, reorder, change hold, split exposure at the playhead, duplicate, delete, multi-selection and copy/paste.
- Changing FPS preserves frame numbers and holds, changing the duration. Do not implicitly rescale authored times.
- Exposure edits naturally shift subsequent drawings. Events retain their absolute authored timeline frame by default; offer optional event rippling for the shifted portion, disabled by default. Explicitly resolve events that would fall outside a shortened timeline, rather than silently deleting or moving them.
- Create reusable timeline controls for both animation editors: play, pause, stop, restart, step frames, previous/next exposure or key boundary, start/end, scrub, playback speed, zoom, scroll, fit, frame and seconds readouts. Use frame 0 as the first frame.
- Playback range and preview looping are temporary and distinct from authored length, FPS and loop state. Support preview-only start/end range and looping while retaining exact runtime timing semantics.
- Provide onion skinning based on adjacent exposures (not repeated copies of a drawing held across several timeline frames). Configurable number of surrounding drawings and opacity, with bounded preview cost.
- Shared event lane: create, rename, duplicate, move, remove, display and order events. Support arbitrary valid handler names, repetitions and several events on the same frame; preserve authored same-frame order. Respect existing event endpoint rules for looping/non-looping clips. During playback report crossed events with runtime traversal semantics, but execute no handlers or automatic preview audio. Scrubbing does not dispatch events.
- Repair known references when clips/aliases are renamed or removed, and protect dependent actors, objects, layers, items and cursors. Test playback and document/undo integrity, including mixed sources, page transitions, holds and event boundaries.

## 6. Part III — Rig editor

- Visually create and edit `*.rig.json` resources, including unfinished rigs. Use existing runtime rig and pose evaluation for preview, including multiple roots, parent transforms, draw order, inherited visibility/opacity/tint, full affine composition and valid singular transforms.
- Represent the actual hierarchy under the rig in Project Explorer. Create root or child nodes, rename, duplicate nodes or branches, reparent, delete, assign or remove artwork, select visually or in the hierarchy. Show origins and parent connections. Support non-artwork nodes, editor-only hide and lock, and existing pan/zoom/snap tools.
- Edit all node properties: position, rotation, independent X/Y scale, sprite, visibility, opacity, tint, flip X/Y and draw order. Direct manipulation for geometric transforms plus numeric properties, using parent-local coordinates and safe handling of singular or invalid transforms.
- **Reparenting preserves local transforms only.** Keep authored local values and all animation tracks unchanged. Do not implement keep-world-transform or automatic retargeting. Prevent cycles, invalid parents and runtime depth/size limit violations.
- **Manage hierarchy and draw order in the same workspace.** Display draw-order values alongside hierarchy nodes where practical, and edit through Properties and contextual controls such as Bring Forward/Send Backward. No dedicated draw-order view. Do not silently change hierarchy when editing draw order or draw order when reparenting. Preserve existing stable declaration-order tie breaking.
- Retain the existing attachment model: node origin is the attachment point and sprite pivot is placed on that origin. No node-specific pivot override. Edit direct-image artwork pivots at the node; for a sheet sprite, navigate to the shared sprite to edit its pivot explicitly. Never silently change shared sprites.
- Protect references during node renaming/deletion and hierarchy edits. A shared keyframe clip may be bound to several compatible rigs: avoid breaking other users, identify affected rigs/clips and require explicit conflict resolution (e.g. duplicate a shared clip when needed). Do not rewrite arbitrary script strings.
- Test hierarchy and draw-order independence, transform correctness, missing artwork and incomplete states, grouped undo/redo, reference safety and integrated rendering.

## 7. Part IV — Keyframe animation editor

- Visually create and edit `*.clip.json` resources independently of rigs. Select a temporary preview rig from associated actors or compatible available rigs, including explicit selection for unused clips. Report incompatible/missing target nodes; do not write a mandatory rig reference to the clip.
- Extend the shared timeline from Part II to display node/property tracks, keyframe selection and editing, interpolation and the shared events lane. Author FPS, clip length and loop flag; changing FPS preserves authored frame numbers.
- Support the ten runtime properties: position, rotation, scale, opacity, tint, sprite, visible, flip_x, flip_y and draw_order. Position and scale remain vector tracks with individually editable X/Y values, not independently timed X/Y tracks.
- Create, edit, move, duplicate, copy, paste and remove tracks/keyframes. Support multi-selection and explicit track/property choice, valid integer frame times, sorted unique keys per track, and valid range/endpoint rules. Do not silently discard keys/events when shortening a clip.
- Explicit Add Keyframe commands and shortcuts; optional Auto Key toggle disabled by default. Clearly indicate keyed properties at the playhead. If Auto Key is off, allow a temporary pose edit with explicit Key/Discard actions; editing a clip must never mutate the rig rest pose.
- Preserve the existing runtime rule that a track's first value holds before its first keyframe and the last value holds after the last. Visualize these holds. Offer an explicit starting keyframe at frame 0 when creating a track later in time; never create hidden keys or tracks. A property with no track must remain uncontrolled by this clip.
- Support Step, Linear, Ease In, Ease Out and Ease In-Out, using the existing outgoing-segment interpolation semantics and exact runtime easing functions. Discrete properties allow Step only. Provide visual curve previews, no arbitrary Bezier handles or new curve format. Rotation is unwrapped and may represent multiple or negative turns.
- Reuse exact fractional pose sampling for playback; author keyframes at integer frames. Allow inspection of the end pose within runtime format rules. **Leave loop construction to the designer: no automatic closing pose, automatic loop generation or implicit wrap interpolation.**
- Onion skins show rig poses at configurable frame intervals and opacity; use bounded work/memory. Share preview-only playback range, speed and loop settings. Event previews execute no scripts.
- Preserve all valid rig/clip binding relationships and reference safety. Test actual pose parity, interpolation, event timing, endpoint behaviour, rest-pose isolation, Auto Key and grouped undo/redo.

## 8. Part V — Integration and advanced workflows

- Extend existing actor channel previews to support combined clip previews while editing one keyframe clip. Reference clips are temporary, read-only and do not become part of the authored clip. Compose using existing runtime latest-started per-property precedence, including base. Preserve rest defaults, hold/release and actor-wide mirroring semantics where applicable. Do not implement a state machine, new runtime channel ordering or blending.
- Finish coherent contextual resource navigation: actors to rigs/clips/sheets, animation exposures and keyframe sprites to their source sprites, and dependent resources back to the editor. Support ordinary workflows for creating, previewing and associating all four animation resource types without JSON.
- Complete and audit all structured reference repair: file paths, texture pages, sprites, local aliases, sprite clip names, rig node names, shared clip relationships, all affected actors/objects/layers/items/cursors. Use safe grouped undo/redo; protect unresolved dependencies; no speculative script rewriting.
- End-to-end authoring, build, playtest and export of traditional and rigged animations, including mixed multi-page spritesheets, individual grid pivots, onion skins, events and overlapping channel previews.
- Verify document saves, recovery, conflict handling, external media/resource changes, cache invalidation, preview isolation, large-resource limits, UI consistency, keyboard access, light/dark mode and HiDPI. Maintain existing macOS, Windows and Linux platform requirements and documented runner limitations.
- Finalize designer documentation, architecture documentation, tests, demo fixtures and CI verification. Review every part of this document against the delivered functionality before declaring Milestone 8 complete.

## 9. Explicitly out of scope

- Separate Animation Studio application, replacement GUI framework or separate Scene panel.
- Atlas generation/packing, automatic page splitting, artwork trimming/detection or drawing/painting tools.
- Skeletal mesh deformation, inverse kinematics, constraints, state machines, animation blending or crossfades.
- Arbitrary interpolation curves or independently timed vector-component tracks.
- Keep-world-transform reparenting, separate draw-order view, node-specific pivot overrides, conversion of grid cells to manual sprites merely for pivot changes.
- Automatic closing poses or automatic loop construction.
- External animation format importers, audio waveform/reference tracks or automatic audio-event preview associations.
- Designer-facing runtime seeking and visual cutscene sequencing.

## 10. Implementation and review discipline

Implement one part at a time. At each part's end, commit only that part and its necessary shared foundations/corrections. Update status and implementation documentation without deleting future requirements. Verify tests on available platforms and report actual results, skipped checks and known limitations honestly. Do not move requirements between parts or introduce new runtime features without explicit designer alignment.

The final acceptance criterion is a designer completing normal traditional and rigged animation authoring, then building and testing the game, entirely through the DevKit with the above features. Raw JSON remains an optional fallback, not a compulsory step.

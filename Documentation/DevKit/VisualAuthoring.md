# Visual authoring in the DevKit

Milestone 7 Part II adds room composition. Open a room under **Rooms** in Project Explorer. A bare project gives you an empty room. A Starter Adventure includes artwork, animation and an actor you can place immediately.

## Compose a room

1. Import artwork with **Import Files** in File Explorer. Keep animation, sheet, rig and actor dependencies at the paths used by their definitions. To use text, declare a font under **Fonts** in Project Explorer.
2. Right-click a room and choose **Add Room Element**, right-click **Layers**, **Objects** or **Actors**, or open **Elements** in Design. Choose a type and the corresponding asset. A background is an ordinary layer. For an animation choose a clip. The editor creates a logical animation called `idle` and uses it as the initial animation.
3. Enter a unique identifier and an anchor position. Layers and objects share IDs. Actors use a separate namespace and can share an actor resource. Position, facing and initial animation belong to the placement. Editing them leaves the actor resource unchanged.
4. In the workspace **Properties** pane, expand **Transform** for position, scale, rotation and static pivot. Edit tint and opacity under **Appearance**. Set **Depth** or remove the override to return to automatic ordering. **Block picking** on a layer affects gameplay. Layers have no interaction handlers.
5. Save, reopen and playtest to check the composed room in the game camera.

### Drop onto Design

Drag an existing asset from File Explorer or a compatible resource row from Project Explorer. A PNG or sprite animation prompts for scenery layer or room object. A spritesheet first prompts for an animation that references it. A sheet alone has no placement in the room format. An actor creates a placement. Add other dependencies, such as rig clips, through their owning resources.

The position is the drop point in room coordinates. Snap uses the current grid spacing. Hold Shift to invert it. A new static PNG starts at its top left, an animation uses each frame's pivot, and an actor uses its ground point. Cancel before confirming to leave the room unchanged. Dragging existing canvas artwork moves the selection.

### Edit room entries

Right-click an element to act on the selection. Right-click a collection to add elements of its type or paste compatible entries. Use **Elements** or right-click empty canvas space for room-wide creation commands. Rename with F2, duplicate with Cmd/Ctrl+D, copy or paste with Cmd/Ctrl+C or V, and delete with Delete or Backspace on the canvas. Check scripts when renaming or deleting. The editor cannot safely infer dynamic references and leaves script text alone.

The room clipboard stays in the current project. Paste and duplicate generate unique IDs and offset positions by 16 pixels on each axis. A group counts as one undo step. The **Properties** pane shows the fields shared by a selection. Leave mixed fields untouched to preserve differences. To clear mixed depth values choose **Remove for all**. Use the **Properties** view inside the document tab for detailed animation mappings, channel configuration and other existing fields.

| Appearance | Transform controls | Anchor |
| --- | --- | --- |
| Static layer or object | Move, scale, rotate, flip X/Y, pivot | Authored pivot |
| Animated layer or object | Move, scale, rotate, flip X/Y | Current frame pivot |
| Actor, including rigs | Move, scale, rotate | Ground point, independent of facing |
| Text object | Move, scale, rotate | Horizontal and vertical alignment |
| Object without artwork | Move | Editor marker at position |

For text, choose the game font by declaration and pixel size. Change the size in the game's font declaration or create another declaration for a different size. The **Text** section edits the text, colour, outline, wrapping, spacing and alignment. Objects have no authored visibility switch in the room schema. Hide them temporarily with the eye in Project Explorer.

## Work with a room

Open a supported room to start in **Design**. The frame marks the authored room size. You can pan beyond it to find artwork. **Properties** exposes the structured resource and **JSON** exposes the text. Switching views keeps the same document, saved baseline, modified marker and history. The DevKit never saves or reformats a room just because you switch views. Other resource types keep their existing editors.

Expand the room in **Project Explorer** to see Layers, Objects, Actors, Walkable Areas and Regions. The lists follow the authored arrays. The canvas draws supported artwork in ascending scalar depth, falling back to position Y, with stable order for ties. Hierarchy position does not change depth. Filter by element name or room. File Explorer continues to show files, including the owning room and the actual image assets.

Select an element to activate its room tab and inspect it in the workspace Properties pane. Use the context menu to visit the structured property or locate the owning file. A missing ID gets a temporary label. Selecting a child never creates a file or a separate document. File operations apply to files. Use the element commands for room contents and File Explorer for the file itself.

| Task | Control |
| --- | --- |
| Select | Click artwork in Move. Hit testing uses the transformed rectangle, including transparent pixels. Alt/Option-click cycles overlaps. Cmd-click on Mac or Ctrl-click elsewhere toggles membership on the canvas or in the active room tree. Selected rows are bold when visible. |
| Select an area | Drag from empty space or choose Marquee to start over artwork. Hold Cmd or Ctrl to add. Escape clears an idle selection. |
| Navigate | Middle-drag or choose Pan. Wheel zooms around the pointer. − and + zoom around the centre. Fit follows the room bounds. 100% sets one document pixel per rendering pixel. The status line reports size, zoom and selection count. |
| Align | Grid and Snap are independent. Spacing accepts 1–4096 document pixels. At low zoom the display skips grid lines. Shift inverts snapping for a move or arrow nudge. |
| Move | Drag in Move or nudge with arrows by one pixel or a grid step. A snapped drag aligns the first selected JSON pointer in lexical order. The same delta applies to every selected position. Free drags retain fractional positions. |
| Choose a tool | The five icons are Move, Marquee, Pan, Scale and Rotate. The selected tool stays pressed. **Overlays** controls the visibility and hit testing of selection handles. |
| Resize | In Move or Scale, drag a corner to keep the aspect ratio. Side handles resize along the local X or Y axis. Hold Shift to keep proportions while dragging a side or using Scale. The opposite handle stays fixed. The cursor indicates the resize direction. |
| Set a pivot | With one static sprite selected in Move or Scale, drag the red cross. It turns white under the pointer. The editor updates both position and pivot so the artwork stays in place. If a handle coincides with the pivot it appears slightly farther out. Editing Pivot X or Y numerically keeps position fixed instead. |
| Rotate or mirror | Drag in Rotate to turn around the anchor. Positive angles are clockwise. Flip X and Flip Y mirror around the anchor. |
| Enter values | Edit a field in the **Properties** pane and press Return. Each change is undoable. Choices show inherited values such as **Default (True)**. The button in a tint or text colour field opens the system colour picker. You can also type a hex code. The picker preserves an existing text alpha byte. |
| Protect a selection | In Project Explorer, click the eye to hide or show artwork, or the padlock to prevent editing. The same icons on Layers, Objects and Actors affect all current children, including filtered rows. A dash means some children are hidden or locked. Click once to apply to all and again to clear. These controls affect only Design. |
| Cancel or undo | Escape during a drag discards its preview. A resize, DPI change or replacement of the presentation target also cancels the drag. Release commits one edit. Use normal Undo and Redo, Save and Save All. |

The viewport is independent of the game camera. Grid, snap and spacing live in local DevKit preferences. Each tab owns its viewport, overlays, selection, hidden and locked sets. Closing the tab forgets these temporary values. None are compiled, exported or included in gameplay saves.

## What the preview shows

Design uses the engine renderer for PNGs, animation frames, single-sprite and rigged actors, and text. It shows manual scale, rotation, supported flips, opacity and tint. The engine lays out text using the declared face and size. An outlined square with a centre dot marks objects without artwork and empty text. The marker stays usable as you zoom and appears only in Design. A rig has a single selection rectangle around its evaluated nodes. Frame changes can change bounds while the anchor stays fixed.

**Play** starts elapsed-time playback and changes to **Pause**. **Preview** temporarily selects an animation or actor facing for one element. **Restart** restores authored playback from the beginning. Pausing lets you inspect a pose. Switching tabs pauses the animation clock. Returning to an unchanged room continues from the previous pose, excluding time spent in other tabs. Room or dependency edits may restart playback. Preview controls create no history and dispatch no scripts, lifecycle callbacks or animation events.

The preview shows scalar depth, manual scale and unlit artwork. It preserves depth lines, parallax, zoom factors and environment flags. Use playtesting for camera motion, position-dependent ordering, lighting, perspective and gameplay picking. Geometry and environment tools belong to Part III.

A crossed rectangle marks pending or unavailable artwork. Check **Problems** and the selected element's properties. Missing images have a provisional 32 × 32 footprint. You can still rename the object, adjust depth and opacity, or replace its image. If several animation files are missing, repair them one at a time. A replacement must provide the clips you assign to it. An invalid transform disables transform tools. You can still select the entry in Project Explorer, repair independent fields or delete it. Undo restores a deleted entry, including malformed data. New entries, duplicates and pasted entries require valid artwork and settings. Resolve outstanding errors before building.

If a room exceeds the preview budget, hide some artwork with the eye in Project Explorer. Visible artwork gets priority and the preview retries budget-limited entries automatically. Editor visibility does not change the compiled room.

Invalid room size is flagged. Syntactically invalid or unsupported source opens in JSON and blocks visual writes. Resolve missing documents and external conflicts before transforming. If graphics fail, switch to Properties or JSON, correct the graphics issue and reopen the tab.

## Implementation boundaries

* [Editor Core](../../Source/Editor/Visual.h) provides viewport math, transformed selection geometry, overlap and marquee picking, selection reconciliation and a transient gesture. The room reader projects the current text and inventory into a disposable scene. The collection descriptors also drive the explorer. No runtime session or additional authored format is involved.
* A pointer belongs to one source revision and one document. Reconciliation matches unique IDs within each collection and unique unchanged element bodies for renames. Ambiguous matches can lose selection. After an invalid intermediate edit, reselect if needed. The explorer checks its snapshot before applying a row selection. Open tabs follow the document object across path changes.
* Gestures retain the original placements, document identity, path and source fingerprint. Mouse motion updates a preview. On completion the core verifies the open document, validates all changes, replaces only changed value spans and inserts absent changed fields. A single session edit records the result. Unrelated text and unknown fields survive. Capture loss, focus changes, mode switches and build entry discard pending drags. Existing recovery, validation and external reconciliation operate on committed text.
* [VisualPanel](../../Applications/DevKit/VisualPanel.h) owns wx input, controls, presentation and overlays. The room adapter supplies bounds, elements, geometry and editable placements. Each element declares move, scale, rotation, flip and pivot capabilities and supplies a writer for its changed properties. Editor Core captures the intersection at gesture start and checks the final values before any patch reaches the document. [Preview evaluation](../../Source/Editor/Preview.cpp) resolves current editor inputs with engine resource decoders and animation players. [Collection edits](../../Source/Editor/Composition.cpp) validate additions and changes before publishing a single session edit. The [canvas](EmbeddedRendering.md) owns the private device and handles resize, display scale and context teardown.
* The editor camera maps document units to render-target pixels. Pointer conversion uses the logical client size, actual framebuffer dimensions, target resolution and scaling policy for the rendered frame. If those no longer match, the canvas waits for a fresh frame before accepting input. Zoom limits belong to the viewport. The render target follows the drawable up to 4096 pixels on its longest side. Above this, presentation scales the target to fit.

See [verification](Testing.md#visual-authoring-checks) for the automated and manual checks.

## Complete Milestone 7 roadmap

Parts I and II are implemented. Parts III–V remain planned.

### Part I — Visual Editing Foundations
- Shared visual editing canvas.
- Embedded engine rendering integration.
- Design, Properties and JSON document modes.
- Nested Project Explorer hierarchy.
- Selection and transformation tools.
- Viewport navigation, grid and snapping.
- Visual editing transactions and undo/redo.
- Shared design system extensions.

### Part II — Room Composition
- Complete visual room composition.
- Creation and placement of scenery layers, room objects and actors.
- Static, animated, text and artwork-free room objects.
- Drag-and-drop resource placement.
- Room hierarchy operations.
- Appearance properties, scalar depth and entity transformations.
- Resource-specific duplication, deletion and editing operations.

### Part III — Geometry and Environment
- Walkable area editing.
- Rectangle and polygon region editing.
- Custom hit area editing.
- X-monotonic depth polyline editing.
- Interaction positions and facing indicators.
- Speech offset markers.
- Navigation testing and path visualization.
- Camera view toggle and camera bounds.
- Camera, parallax and zoom factor previews.
- Linear scale map editing.
- Texture scale map inspection.
- Named light map management and visualization.

### Part IV — Interface Authoring
- Reuse the shared scene editing infrastructure.
- Virtual-screen coordinate editing.
- Interface layer, object and text authoring.
- Interface geometry editing.
- Preview interfaces over selected rooms.
- Preview multiple interface scenes together.
- Limited preview-only sample dynamic content.

### Part V — Actor, Item and Media Editors
- Visual configuration of actors using existing animation resources and rigs.
- Logical animations, direction mappings, mirroring and fallback directions.
- Animation channels and playback previews.
- Actor hit areas, interaction positions, speech and movement configuration.
- Inventory item appearance, hotspots, scaling and cursor previews.
- Font declaration editing and previews.
- Audio inspection and playback.
- Static and animated cursor declaration editing.
- Image inspection.
- Resource-specific creation dialogs.
- Explicit script navigation and optional declaration creation.
- Final integration, documentation and verification.

Milestone 8 remains dedicated to Animation Studio, including spritesheet authoring, sprite animation timelines, rig construction, keyframe clip editing and animation event authoring.

# Visual authoring in the DevKit

Milestone 7 Part I lets you arrange existing static PNG layers and sprite objects in a room. To try it, make a Starter Adventure and open a room under **Rooms**. A bare project starts with an empty room. Use **Properties** or **JSON** to add content in this release.

## Work with a room

Open a supported room to start in **Design**. The frame marks the authored room size. You can pan beyond it to find artwork. **Properties** exposes the structured resource and **JSON** exposes the text. Switching views keeps the same document, saved baseline, modified marker and history. The DevKit never saves or reformats a room just because you switch views. Other resource types keep their existing editors.

Expand the room in **Project Explorer** to see Layers, Objects, Actors, Walkable Areas and Regions. The lists follow the authored arrays. The canvas draws supported artwork in ascending scalar depth, falling back to position Y, with stable order for ties. Hierarchy position does not change depth. Filter by element name or room. File Explorer continues to show files, including the owning room and the actual image assets.

Select an element to activate its room tab and inspect it in the workspace Properties pane. Use the context menu to visit the structured property or locate the owning file. A missing ID gets a temporary label. Selecting a child never creates a file or a separate document. File operations apply to files. Resource-specific clipboard, duplication and removal commands for children remain deferred.

| Task | Control |
| --- | --- |
| Select | Click artwork in Move. Hit testing uses the transformed rectangle, including transparent pixels. Alt/Option-click cycles overlaps. Cmd-click on Mac or Ctrl-click elsewhere toggles membership on the canvas or in the active room tree. Selected rows are bold when visible. |
| Select an area | Drag from empty space or choose Marquee to start over artwork. Hold Cmd or Ctrl to add. Escape clears an idle selection. |
| Navigate | Middle-drag or choose Pan. Wheel zooms around the pointer. − and + zoom around the centre. Fit follows the room bounds. 100% sets one document pixel per rendering pixel. The status line reports size, zoom and selection count. |
| Align | Grid and Snap are independent. Spacing accepts 1–4096 document pixels. At low zoom the display skips grid lines. Shift inverts snapping for a move or arrow nudge. |
| Move | Drag in Move or nudge with arrows by one pixel or a grid step. A snapped drag aligns the first selected JSON pointer in lexical order. The same delta applies to every selected position. Free drags retain fractional positions. |
| Transform one sprite | Select it and drag a corner away from its pivot, or choose Scale, Rotate or Pivot and drag. Scale changes each axis independently. Rotation is clockwise in degrees. Pivot changes the local anchor while leaving the entity position fixed. Flip X and Flip Y mirror around that anchor. |
| Enter values | Use Transform, Return on the canvas or double-click the contextual properties. Mixed fields are blank. Leave them blank to keep their individual values. Only operations supported by every selected element are available. Shared values apply to each element separately. There is no common group pivot. |
| Protect a selection | Hide here and Lock here affect only Design. Select the row in the tree to show or unlock it. The authored visible flag remains separate. Overlays toggles selection markers. |
| Cancel or undo | Escape during a drag discards its preview. A resize, DPI change or replacement of the presentation target also cancels the drag. Release commits one edit. Use normal Undo and Redo, Save and Save All. |

The viewport is independent of the game camera. Grid, snap and spacing live in local DevKit preferences. Each tab owns its viewport, overlays, selection, hidden and locked sets. Closing the tab forgets these temporary values. None are compiled, exported or included in gameplay saves.

## What the preview shows

Design uses the engine renderer with full-image sprites, manual X/Y scale, pivot, rotation, flipping, opacity and tint. Preview does not evaluate depth lines, parallax, camera zoom factors, lighting or perspective. It never writes effective scale into manual scale. Animated, text, artwork-free and actor elements remain available through the hierarchy and source views. Use playtesting for the final presentation. No gameplay, script, animation event or lifecycle callback runs in Design.

A crossed rectangle marks pending or unavailable artwork. Check **Problems** and the selected element's properties. Missing images have a provisional 32 × 32 footprint. Other valid artwork stays editable. Invalid transform fields disable that element until repaired. Invalid room size is flagged. Syntactically invalid or unsupported source opens in JSON and blocks visual writes. Resolve missing documents and external conflicts before transforming. If graphics fail, switch to Properties or JSON, correct the graphics issue and reopen the tab.

## Implementation boundaries

* [Editor Core](../../Source/Editor/Visual.h) provides viewport math, transformed selection geometry, overlap and marquee picking, selection reconciliation and a transient gesture. The room reader projects the current text and inventory into a disposable scene. The collection descriptors also drive the explorer. No runtime session or additional authored format is involved.
* A pointer belongs to one source revision and one document. Reconciliation matches unique IDs within each collection and unique unchanged element bodies for renames. Ambiguous matches can lose selection. After an invalid intermediate edit, reselect if needed. The explorer checks its snapshot before applying a row selection. Open tabs follow the document object across path changes.
* Gestures retain the original placements, document identity, path and source fingerprint. Mouse motion updates a preview. On completion the core verifies the open document, validates all changes, replaces only changed value spans and inserts absent changed fields. A single session edit records the result. Unrelated text and unknown fields survive. Capture loss, focus changes, mode switches and build entry discard pending drags. Existing recovery, validation and external reconciliation operate on committed text.
* [VisualPanel](../../Applications/DevKit/VisualPanel.h) owns wx input, controls, presentation and overlays. The room adapter supplies bounds, elements, geometry and editable placements. Each element declares move, scale, rotation, flip and pivot capabilities and supplies a writer for its changed properties. Editor Core captures the intersection at gesture start and checks the final values before any patch reaches the document. The current room adapter opts in only for static artwork. Future adapters can supply different permissions and property encodings. The [canvas](EmbeddedRendering.md) owns the private device and handles resize, display scale and context teardown.
* The editor camera maps document units to render-target pixels. Pointer conversion uses the logical client size, actual framebuffer dimensions, target resolution and scaling policy for the rendered frame. If those no longer match, the canvas waits for a fresh frame before accepting input. Zoom limits belong to the viewport. The render target follows the drawable up to 4096 pixels on its longest side. Above this, presentation scales the target to fit.

See [verification](Testing.md#visual-authoring-checks) for the automated and manual checks.

## Complete Milestone 7 roadmap

Part I is the current implementation. Parts II–V are planned.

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

# Visual authoring in the DevKit

Design supports [rooms](#compose-a-room), [interfaces](#compose-an-interface), [actors and items](#configure-actors-and-inventory-items) [media](#inspect-media), [spritesheets](Spritesheets.md), [animations](Animations.md) and [rigs](Rigs.md). Open a room under **Rooms** in Project Explorer. A bare project gives you an empty room. A Starter Adventure includes artwork, animation and an actor you can place immediately.

## Compose a room

1. Import artwork with **Import Files** in File Explorer. Keep animation, sheet, rig and actor dependencies at the paths used by their definitions. To use text, declare a font under **Fonts** in Project Explorer.
2. Right-click a room and choose **Add Room Element**, right-click **Layers**, **Objects** or **Actors**, or select one of those folders and use the second toolbar row in Design. Choose a type and the corresponding asset. A background is an ordinary layer. For an animation choose a clip. The editor creates a logical animation called `idle` and uses it as the initial animation.
3. Check the [identifier](#identifiers) and the anchor position. Several actors can share an actor resource. Position, facing and initial animation belong to the placement. Editing them leaves the actor resource unchanged.
4. In the workspace **Properties** pane, expand **Transform** for position, scale, rotation and static pivot. Edit tint and opacity under **Appearance**. Set **Depth** or remove the override to return to automatic ordering. **Block picking** on a layer affects gameplay. Layers have no interaction handlers.
5. Save, reopen and playtest to check the composed room in the game camera.

### Identifiers

Scripts name rooms, items, interfaces and every placed actor, object and layer directly, so each needs an identifier of its own in the whole game. The editor suggests the file name of the actor or artwork: `dummy.actor.json` gives `dummy`. Without artwork it suggests `text`, `new_object` or `new_layer`. A suggestion gets a number if the name is in use in another room, interface, item or global script, or if the script language needs it: `dummy_2`.

An actor that visits several rooms, such as the player's character, keeps one identity by having the same identifier and actor resource in each room. Enter its existing identifier instead of the suggested one. See [authored identifiers](../Scripting/Language.md#38-authored-identifiers).

The editor refuses reserved words such as `actor`, `object` or `image`, and the names of built-in functions and enums. The dialog stays open with an explanation, and Properties keeps the old identifier. The same applies to new and duplicated rooms, items and interfaces. Areas, actor resources, fonts, sounds and cursors can have any identifier, because scripts do not use those as names. The JSON view accepts what you type, and the next build reports a reserved name.

### Drop onto Design

Drag an existing asset from File Explorer or a compatible resource row from Project Explorer. A PNG or sprite animation prompts for scenery layer or room object. A spritesheet first prompts for an animation that references it. A sheet alone has no placement in the room format. An actor creates a placement. Add other dependencies, such as rig clips, through their owning resources.

The position is the drop point in room coordinates. Snap uses the current grid spacing. Hold Shift to invert it. A new static PNG starts at its top left, an animation uses each frame's pivot, and an actor uses its ground point. Cancel before confirming to leave the room unchanged. Dragging existing canvas artwork moves the selection.

### Edit room entries

Right-click an element to act on the selection. Right-click a collection to add elements of its type or paste compatible entries. Right-click empty canvas space for room-wide creation commands. Rename with F2, duplicate with Cmd/Ctrl+D, copy or paste with Cmd/Ctrl+C or V, and delete with Delete or Backspace on the canvas. Check scripts when renaming or deleting. The editor cannot safely infer dynamic references and leaves script text alone.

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

Open a supported room to start in **Design**. The frame marks the authored room size. You can pan beyond it to find artwork. **Properties** exposes the structured resource and **JSON** exposes the text. Switching views keeps the same document, saved baseline, modified marker and history. The DevKit never saves or reformats a room just because you switch views. Interfaces share these three views.

Expand the room in **Project Explorer** to see Layers, Objects, Actors, Walkable Areas, Regions and Environment. The lists follow the authored arrays. The runtime scene composer combines stable scalar depth ordering with position-dependent depth lines. Hierarchy position does not change depth. Filter by element name or room. File Explorer continues to show files, including the owning room and the actual image assets.

Select an element to activate its room tab and inspect it in the workspace Properties pane. Use the context menu to visit the structured property or locate the owning file. A missing ID gets a temporary label. Selecting a child never creates a file or a separate document. File operations apply to files. Use the element commands for room contents and File Explorer for the file itself.

| Task | Control |
| --- | --- |
| Select | Click artwork in Move. Hit testing uses the transformed rectangle, including transparent pixels. Alt/Option-click cycles overlaps. Cmd-click on Mac or Ctrl-click elsewhere toggles membership on the canvas or in the active room tree. Selected rows are bold when visible. |
| Select an area | Drag from empty space or choose Marquee to start over artwork. Hold Cmd or Ctrl to add. Escape clears an idle selection. |
| Navigate | Middle-drag or choose Pan. The mouse wheel zooms around the pointer and a horizontal wheel pans. On a Mac trackpad, scroll with two fingers to pan and pinch or hold Cmd while scrolling to zoom. − and + zoom around the centre. Fit follows the room bounds. 100% sets one document pixel per rendering pixel. The status line reports size, zoom and selection count. |
| Align | Grid and Snap are independent. Spacing accepts 1–4096 document pixels. At low zoom the display skips grid lines. Shift inverts snapping for a move or arrow nudge. |
| Move | Drag in Move or nudge with arrows by one pixel or a grid step. A snapped drag aligns the first selected JSON pointer in lexical order. The same delta applies to every selected position. Free drags retain fractional positions. |
| Choose a tool | The five icons are Move, Scale, Rotate, Marquee and Pan. The selected tool stays pressed. **Overlays** controls the visibility and hit testing of selection handles. |
| Resize | In Move or Scale, drag a corner to keep the aspect ratio. Side handles resize along the local X or Y axis. Hold Shift to keep proportions while dragging a side or using Scale. The opposite handle stays fixed. The cursor indicates the resize direction. |
| Set a pivot | With one static sprite selected in Move or Scale, drag the red cross. It turns white under the pointer. The editor updates both position and pivot so the artwork stays in place. If a handle coincides with the pivot it appears slightly farther out. Editing Pivot X or Y numerically keeps position fixed instead. |
| Rotate or mirror | Drag in Rotate to turn around the anchor. Positive angles are clockwise. Flip X and Flip Y mirror around the anchor. |
| Enter values | Edit a field in the **Properties** pane and press Return. Each change is undoable. Choices show inherited values such as **Default (True)**. The button in a tint or text colour field opens the system colour picker. You can also type a hex code. The picker preserves an existing text alpha byte. |
| Protect a selection | In Project Explorer, click the eye to hide or show artwork, or the padlock to prevent editing. The same icons on Layers, Objects and Actors affect all current children, including filtered rows. A dash means some children are hidden or locked. Click once to apply to all and again to clear. These controls affect only Design. |
| Cancel or undo | Escape during a drag discards its preview. A resize, DPI change or replacement of the presentation target also cancels the drag. Release commits one edit. Use normal Undo and Redo, Save and Save All. While you draw a shape, Undo removes its last point and Redo has no effect. Saving, building, resizing and right-clicking keep the unfinished shape. A rejected or dismissed area name also returns you to it. |

The viewport is independent of the game camera. Grid, snap and spacing live in local DevKit preferences. Each tab owns its viewport, overlays, selection, hidden and locked sets. Closing the tab forgets these temporary values. None are compiled, exported or included in gameplay saves.

## What the preview shows

Design uses the engine renderer for PNGs, animation frames, single-sprite and rigged actors, and text. It shows manual scale, rotation, supported flips, opacity and tint. The engine lays out text using the declared face and size. An outlined square with a centre dot marks objects without artwork and empty text. The marker stays usable as you zoom and appears only in Design. A rig has a single selection rectangle around its evaluated nodes. Frame changes can change bounds while the anchor stays fixed.

**Play** starts elapsed-time playback and changes to **Pause**. **Preview** temporarily selects an animation or actor facing for one element. **Restart** restores authored playback from the beginning. Pausing lets you inspect a pose. Switching tabs pauses the animation clock. Returning to an unchanged room continues from the previous pose, excluding time spent in other tabs. Room or dependency edits may restart playback. Preview controls create no history and dispatch no scripts, lifecycle callbacks or animation events.

Design evaluates camera projection in Camera view and uses room coordinates otherwise. Both views use the same depth composer as the game. If boundaries contradict each other, Problems identifies the conflict and the engine applies its deterministic fallback. Edit the lines or split the scenery. Playtest to check gameplay picking, walking, speech and script behaviour.

A crossed rectangle marks pending or unavailable artwork. Check **Problems** and the selected element's properties. Missing images have a provisional 32 × 32 footprint. You can still rename the object, adjust depth and opacity, or replace its image. If several animation files are missing, repair them one at a time. A replacement must provide the clips you assign to it. An invalid transform disables transform tools. You can still select the entry in Project Explorer, repair independent fields or delete it. Undo restores a deleted entry, including malformed data. New entries, duplicates and pasted entries require valid artwork and settings. Resolve outstanding errors before building.

If a room exceeds the preview budget, hide some artwork with the eye in Project Explorer. Visible artwork gets priority and the preview retries budget-limited entries automatically. Editor visibility does not change the compiled room.

Invalid room size is flagged. Syntactically invalid or unsupported source opens in JSON and blocks visual writes. Resolve missing documents and external conflicts before transforming. If graphics fail, switch to Properties or JSON, correct the graphics issue and reopen the tab.

## Draw and edit geometry

Select **Walkable Areas** or **Regions** in Project Explorer, even when the folder is empty. The second toolbar row offers drawing commands for that collection. Select an existing area to see its coordinates and choose **Edit Shape** to work on its handles. Return to the collection to draw another area.

The first row groups transform tools, selection and panning, zoom, grid settings and Camera view. The second starts with **Overlays** and nine visibility buttons for walkable areas, regions, hit areas, depth lines, interaction points, speech points, camera bounds, the scale map and the light map. Hover for names. Turning off Overlays preserves individual preferences. Editing temporarily reveals the geometry required for that operation. The eye and lock beside an area or folder affect only this editor tab.

Actions to the right follow the selection or current operation. Use **…** for controls that do not fit. The toolbar stays two rows high. Properties shows values for the selected item. Use the toolbar to create or edit shapes and the Project Explorer context menu to manage them. F2 renames supported items. Delete removes an authored item from the open room. Containers stay in place, even when empty. Save writes the change to the room file. Undo reverses it.

* **Polygons** — Click each vertex in order. Click the first vertex again, choose **Finish** or press Return. Backspace removes the last point while drawing. Give the area a unique identifier. The engine closes polygons automatically.
* **Rectangles** — Drag between opposite corners. Drag a corner handle to change two dimensions or a midpoint handle to change one. Width and height must stay positive.
* **Existing shapes** — Drag a handle to move a vertex. Drag the interior or an edge to move the shape. Double-click or Alt-click an edge to insert a vertex. Click a vertex and press Delete to remove it. Enter precise coordinates in Properties. Snap uses room pixels and Shift reverses it for a drag.
* **Corrections** — Invalid points are highlighted. Correct the draft or press Escape to discard it. Escape also cancels a drag. A completed valid change creates one undo step. Choose **Done** or a transform tool to leave geometry mode.
* **Malformed coordinates** — Project Explorer marks affected geometry with **(invalid coordinates)**. You can rename an area without changing the broken coordinates. Repair them in JSON to restore canvas editing. A valid point at [0, 0] remains editable.
* **Manage areas** — Use the area context menu to rename, duplicate or delete. A duplicate starts in the same position. Move it after naming it. Check script references after renaming or deleting.

Walkable polygons must be simple and inside the room. They may touch or overlap. Their union defines the walking domain. Arrange several polygons around a gap to leave an island inaccessible. Rectangular and polygonal regions can extend outside the room and have no built-in behaviour. The editor creates no script handlers.

### Test a route

Select **Walkable Areas** and choose **Test Navigation** and click a start and a destination. To start at an actor's authored ground point, select the actor and choose **Test Route From Actor**. The next click supplies the destination. The policy button shows the current policy. Click it to switch between **Strict** and **Nearest Reachable**. **Reset** clears the route and **Done** exits the test. Strict reports a destination outside the connected walking area as unreachable. Nearest Reachable finds a point in the start component. A start outside the domain is always invalid.

The start uses the selection colour. The requested destination uses the warning colour. A larger success marker identifies the resolved destination, with smaller points along the path. The status line gives the result and length in room pixels. A new pair replaces the previous test. No actor moves. The path disappears while changed geometry is being processed.

### Edit geometry attached to an element

Select an object, layer or actor to inspect its transform, appearance and geometry summary. The toolbar offers additions supported by that placement. Expand the owner to select existing geometry. Choose **Edit on Canvas** to drag it. Polygon and depth line branches reveal numbered points when expanded. Select a point to highlight its handle and edit its coordinates in Properties. Picking a handle also selects its point in the tree. Rectangles use position and size. **Insert Point** splits an adjacent segment. **Delete Point** leaves at least three polygon vertices or two depth points. The following positions are stored relative to their owner.

| Command | Coordinates and behaviour |
|---|---|
| Add Hit Area or Create Hit Area Override | Points are local to the object position or actor ground point. The editor reverses the displayed scale and rotation for you. Object flips affect the area. An actor changing facing does not mirror it. Remove the override to restore inherited or automatic picking. The editor still selects artwork independently of gameplay picking. |
| Add Depth Line | Place two or more points from left to right and press Return. X is relative to the anchor. Y is relative to the reference depth. Artwork rotation, mirroring and scale leave this boundary unchanged. Edit the reference in Properties, or clear it for automatic position Y. Dragging, duplicating or pasting an element with a depth line moves its explicit reference by the same vertical distance. The preview shows the new boundary during the drag. A scalar override without a line stays absolute. |
| Add Interaction | Click or drag the approach marker. Set the approaching actor's final facing in Properties. Clear the offset or choose the default direction to remove just that setting. An object uses room-pixel offsets. Actors inherit facing-specific approaches from the actor resource. |
| Add Speech Offset | Click or drag the speech marker or enter an offset. Removing it restores automatic positioning above the current artwork. Speech offsets follow effective scale and projection independently of flips and rotation. Text size is independent of perspective. |

An inherited actor hit area, interaction or speech setting is labelled in Properties. Create a placement hit override to customize just one actor. Reusable actor settings belong to the actor resource. An approach outside the walking domain remains where you placed it. Use a route test to check reachability.

## Camera and environment

Select **Environment** beneath a room for an overview, the effect toggles and **Sample Under Pointer**. Expand it to see **Camera**, **Perspective** and **Lighting**. These branches are always available. Opening or expanding them creates no room settings. Their children represent authored data inside the room. File Explorer continues to show the room and its image files.

### Camera

Select **Camera**. The initial position is a requested centre in room pixels. The effective centre reflects room bounds and the game's virtual resolution. Zoom changes the visible rectangle. Dead zone X and Y are half extents in virtual-screen pixels. Smoothing zero follows immediately.

1. Choose **Move Camera**. Drag the frame, click outside it to centre it there, or edit the Preview Camera fields. The ordinary viewport can still pan with the middle button.
2. Toggle **Camera view** to see the virtual screen. The editor preserves the ordinary viewport and disables projected canvas drags. Change the preview position or zoom in Properties to compare foreground and background motion. The renderer uses the game pixel-snap policy, both parallax axes and the exponential zoom factor of each entity.
3. For a following preview, turn Camera view off, choose **Follow Target**, then drag a target. Inspect the dead zone and response. No authored actor moves.
4. **Reset Preview** restores the initial camera. **Apply to Room** writes the requested centre and zoom together. The initial smoothing and dead zone are retained. The change is undoable. Use **Restore Defaults** in the Camera context menu to remove the saved camera settings.

### Perspective and lighting

Select **Perspective** to create a scale map. A room can have one. Select the map to **Replace Scale Map** or press Delete to restore 100% scale.

* **New Linear Scale Map** creates two guides. Select **Linear Scale Map** to **Add Scale Point**. Expand it and select a point to edit Y and Scale (%) in Properties. Delete leaves at least two points. Y must strictly increase and stay between zero and the room height, inclusive. The game’s screen resolution does not limit the map. Scale may rise or fall. **Show Scale Map** displays guides and a graph whose horizontal extent represents the largest authored scale. Values clamp at the ends.
* **New Texture Scale Map** checks an existing PNG for grayscale. Select the map to change the image or minimum and maximum scales. Black gives the minimum and white gives the maximum. Check the effective size as you drag participating artwork. An actor's resource controls its participation. Objects and layers opt in individually.

Select **Lighting** to **Add Light Map**. Expand Lighting to see each named map. Use F2 to rename a map, change its image in Properties or press Delete to remove it. The image file is kept. Renaming updates the room's entry setting. Confirming deletion of the entry map clears that setting. Check script references separately.

Selecting a map previews it until you leave that node. **Preview Map** keeps that preview active in the tab. To return to the room setting, select **Lighting** and reset **Preview Light Map** in Properties. **Set as Entry Map** changes the authored **Light Map on Entry**. Scripts can change the active map during play. **Lighting Effect** controls preview lighting and **Perspective Effect** controls preview scaling. **Show Light Map** displays the map independently of the effect.

Use **Sample Under Pointer** to see the room position, scale and RGB channels. The map dimensions appear in the status line. Each map spans the room regardless of its aspect ratio or resolution. The inspection overlay samples a bounded grid. The effect uses runtime bilinear sampling at each participating anchor, including single-texel axes. Lighting multiplies the authored tint and rig node tint. Neither lighting nor perspective changes the stored colour or manual scale.

## Compose an interface

Open a registered `.interface.json` under **Interfaces** in Project Explorer, or open the file in File Explorer. To start from scratch, choose **New Resource**, select Interface, supply a unique identifier and register it with the game. Use **Design** for layout, **Properties** for structured data and **JSON** for source. All three views edit one document. You can use the latter two even if rendering is unavailable.

### Position the scene

**Fit** frames the game's virtual screen. Its top left is (0, 0), X grows right and Y grows down. Panning or zooming changes only the editor view. Select **Interface** to inspect the script, ID, **Scene X**, **Scene Y**, stacking order, initial visibility, modality, persistence and pauseability. Opening a hidden menu shows it in Design without changing **Initially visible**. The eye and lock in the explorer are local editing aids.

Choose **Move Interface** and drag to translate the whole scene. Escape cancels. Children keep their local positions. For example, an interface at (100, 40) with a label at (12, 8) places the label's anchor at (112, 48). Moving just the label edits (12, 8). Negative, off-screen and fractional values are useful for sliding panels. Grid snapping uses screen coordinates. Pixel-perfect presentation rounds the displayed placement without rewriting authored fractions.

### Build a menu

1. Expand **Layers** or **Objects**. Use the collection's creation commands or drop an image, sprite sheet or animation from the project. Layers can use static or animated artwork. Objects can also hold text or have no artwork. Use distinct IDs across the game.
2. Select a child and edit the applicable transform, appearance and picking fields in the Properties pane. Use the same [selection and transform controls](#work-with-a-room) as in rooms, including Alt/Option-click to cycle, Cmd/Ctrl-click to extend, arrows to nudge and Shift to invert snapping. Copy, paste, duplicate, rename and delete work on the owning document. Use Undo and Redo for authored edits.
3. For a label, select a game font and set text, alignment, maximum width, spacing, colour and outline. Check the actual wrapping at 100%. Select an empty label or invisible hotspot through the explorer. For animated artwork, configure the resource, logical animations, channels and default animation. Preview playback, pause and restart do not advance a game.
4. To give a button a larger target, select the object and [draw a rectangular or polygonal hit area](#edit-geometry-attached-to-an-element). The coordinates are local to the object. Moving, scaling or rotating the object carries the target with it. Select its hit area or a point to refine it. Room navigation, depth lines, lighting and perspective controls do not apply to interfaces.

### Compare scenes and test picking

Select **Interface** for the preview commands. **Background...** switches between **Neutral** and a project room seen through its initial camera. The room stays behind the screen-space artwork. Its zoom, perspective and lighting affect only the room. **Include Interface...** adds another scene even if it starts hidden. **Hide Others** and **Show Others** temporarily isolate and restore the active scene. **Exclude Interface...** removes one scene. Edit a contextual resource by opening its own document.

Larger signed 64-bit stacking orders draw in front. For ties, Design loads the edited scene first, followed by the other interfaces in inclusion order. A game can load them in a different sequence. Within each interface the runtime sorts layers and objects together by Y, preserving the runtime tie order. A layer can cover an object. The active interface keeps its place even while editing.

Use **Test Picking** and click to inspect the frontmost eligible target, blocking layer or modal interface. Custom hit areas and artwork coverage matter here. Sprite picking follows the player's source pixels, including flips, and excludes the right and bottom edges. If a necessary mask is still loading or unavailable, retry after loading or check Problems. Preview warnings identify missing contextual scenes, unavailable artwork, font failures and resource limits. They do not block builds. The compiler still validates actual game resources. **Stop Picking Test** or Escape returns to editing. Ordinary selection can reach noninteractive or obstructed content in the active document. Neither mode dispatches scripts.

### Supply temporary content

* Select a text object and choose **Sample Text...** for a multiline conversation or save description. **Sample Image...** shows an existing project image at the requested display size, including on an object without art. **Reset Sample** restores the authored view.
* Select **Interface** and choose **Sample Item...** to place an existing inventory item. Enter local X and Y and, for animated items, choose a logical animation. Pick the same resource again to reposition it. Use **Remove Sample Item...** to remove it.
* Check **Preview only** in the inspector and the sample indicator on the canvas. **Clear Samples** removes all substitutions and sample items. Object samples follow IDs, so clear them before reusing identifiers.

Preview choices belong to the tab. They never enter undo history, recovery, saved JSON, compiled games or exports. The preview shows a layout at rest. Use [playtesting](Playtesting.md) for script-driven changes, real inventory, fades, save slots and interaction.

## Implementation boundaries

* [Editor Core](../../Source/Editor/Visual.h) provides viewport math, transformed selection geometry, overlap and marquee picking, selection reconciliation and a transient gesture. The shared scene reader projects the current text and inventory into a disposable scene. The collection descriptors also drive the explorer. No runtime session or additional authored format is involved.
* A pointer belongs to one source revision and one document. Reconciliation matches unique IDs within each collection and unique unchanged element bodies for renames. Ambiguous matches can lose selection. After an invalid intermediate edit, reselect if needed. The explorer checks its snapshot before applying a row selection. Open tabs follow the document object across path changes.
* Gestures retain the original placements, document identity, path and source fingerprint. Mouse motion updates a preview. On completion the core verifies the open document, validates all changes, replaces only changed value spans and inserts absent changed fields. A single session edit records the result. Unrelated text and unknown fields survive. Capture loss, focus changes, mode switches and build entry discard pending drags. Existing recovery, validation and external reconciliation operate on committed text.
* [VisualPanel](../../Applications/DevKit/VisualPanel.h) owns wx input, controls, presentation and overlays. The room and interface adapters supply bounds, elements, geometry and editable placements. Each element declares move, scale, rotation, flip and pivot capabilities and supplies a writer for its changed properties. Editor Core captures the intersection at gesture start and checks the final values before any patch reaches the document. [Preview evaluation](../../Source/Editor/Preview.cpp) resolves current editor inputs with engine resource decoders and animation players. [Collection edits](../../Source/Editor/Composition.cpp) validate additions and changes before publishing a single session edit. The [canvas](EmbeddedRendering.md) owns the private device and handles resize, display scale and context teardown.
* The editor camera maps document units to render-target pixels. Pointer conversion uses the logical client size, actual framebuffer dimensions, target resolution and scaling policy for the rendered frame. If those no longer match, the canvas waits for a fresh frame before accepting input. Zoom limits belong to the viewport. The render target follows the drawable up to 4096 pixels on its longest side. Above this, presentation scales the target to fit.

See [verification](Testing.md#visual-authoring-checks) for the automated and manual checks.

## Configure actors and inventory items

Open an actor file to edit the reusable definition. All placements using it share these settings unless the room supplies an override. To change one placement, select it under **Actors** in its room. To work on an unplaced actor, open it in File Explorer. Its editing nodes appear in Project Explorer while the file is open. Creating an actor never places it.

**Definition** returns to general settings. Use the Properties panel for the name, script, manual X and Y scale and pauseability. Actors also have default facing, interaction, perspective and lighting switches. Clear an optional input or choose its displayed default to restore inheritance. Clearing a coordinate removes the pair. Use **Fit**, **100%**, the zoom buttons or wheel, and Pan or middle-drag. **Native Scale** temporarily removes the manual scale. **Use Default Scale** restores it. The origin belongs to the resource, even when the displayed frame changes.

### Set up animation

If the artwork is missing when you create a resource, you can finish it later. Import the files, assign the rig or animation reference, then add a clip. Each step is undoable. Problems may still list the missing mappings or default animation until you finish.

1. For a sprite actor or animated item, choose **Animation Resources → Add Reference**. An alias identifies a file within this definition. Select the alias to replace or open its file. For a rigged actor choose an existing rig on the definition instead.
2. Select **Animations → Add Animation**. Supply your own logical name. Choose an alias and a clip, or a compatible keyframe clip file for a rig. Select a logical animation and use **Map Clip** to change its source. A rig and its clips must bind successfully.
3. For an actor, choose **any** for direction-independent playback or map individual directions. Mapping a direction can include horizontal mirroring. Set **Fallback** to an explicitly mapped facing. Review the direction list for explicit, mirrored, fallback and unresolved results. Switching between **any** and separate directions replaces the previous mappings after confirmation.
4. Choose the default animation on the definition. **Preserve phase** starts disabled. Try Strider's walk, turn with **Face** during playback and compare the two Striders. **Hold** keeps the final pose and **release** gives up that channel's contribution on completion.
5. Enter additional channel names separated by spaces. The base channel always exists. Select a logical animation, use **Start** and choose a channel. Try Puppet's wave and face animations on separate channels. The most recently started contributing channel is marked with an asterisk. Sprite playback shows its frame. Rig playback combines tracks and resolves competing properties by start order. **Restart** starts a channel again. **Stop** stops one channel. Play, Pause and Speed control the preview as a whole. No script events run.

Rename updates known structured uses together, including matching room animation overrides. Remove rejects known dependencies. Assign alternatives first. Review any script uses yourself. No preview control changes the default animation, authored channels or playback speed.

### Edit geometry, speech and movement

* **Hit Area** draws a rectangle or polygon in actor coordinates. Drag opposite corners or click vertices and press Return. Use **Edit Hit Area** to drag the interior, edges or vertices. Double-click an edge to insert a vertex. Delete removes a selected vertex. Escape cancels the draft. Numerical coordinates are available in Properties. A mirrored frame leaves the hit shape unchanged. Remove the custom area to restore artwork picking.
* **Interaction** uses **Face** to choose the target actor's facing. Set the offset and desired approach direction independently. **Move Offset** works on the canvas. Reset removes just that facing's override.
* **Speech** offers font, colours, outline width and an offset. Actors also have a speech animation and channel. Use **Sample Text** for temporary multiline speech. Actor scale affects the anchor while text retains its declared pixel size. Speaker settings override the game's speech settings. With neither specified, speech uses the first font in declaration order, a two-pixel outline and a maximum width of 600 pixels. The available screen width between the speech margins can narrow the text further. The preview omits dialogue timing and repositioning near screen edges.
* **Movement** is optional. Choose walking and arrival animations and set room pixels per second at perspective scale one. Preview Walk and Preview Arrival play those animations in place. Decorative actors can omit movement entirely.

### Inspect an item or software cursor

Drag the red origin of a static item or static cursor, or enter hotspot X and Y. **Centre Hotspot** removes the item's override. Animated items and cursors show the current frame pivot. Change an animated cursor's file and clip together. **Preview as Cursor** follows the pointer inside the virtual screen using the game's pixel alignment and the item's manual scale. **End Cursor Preview** returns to ordinary inspection. Only **Set as Default** assigns the game's default cursor.

## Inspect media

Double-click an entry in **Fonts**, **Audio** or **Cursors** to work on its declaration in the game document. Use the second toolbar row or its overflow for Rename, Duplicate, Remove and Open Asset. Deleting a declaration keeps the media file. Rename repairs known font uses in text and speech and the configured default cursor. Check names embedded in scripts manually.

* **Fonts** selects the file and declared size. Compare multiline sample text at 100%, change contrast, colour or outline and check Problems for missing glyphs. Opening a font file directly uses the same sample controls and layout at 24 pixels. Sample settings are temporary.
* **Audio** opens WAV or Ogg Vorbis recordings. Check file size, sample rate, channels and elapsed and total time. Play, Pause / Resume, Stop and Volume affect only DevKit playback. Switching away stops the recording.
* Open an image, font or recording directly in File Explorer for inspection without registration. Images show transparency over a checkerboard. Move over loaded artwork to read pixel coordinates and RGBA. Use **Open Externally** to edit the asset, then **Refresh and Validate** if needed.

**Behaviour** and **Open Script** use the [integrated script editor](Scripts.md). Authored edits use the ordinary Undo, Redo, Save and Save All commands. View position, preview channels, cursor motion, sample text and audio controls stay outside project history, builds and exports.

## Complete Milestone 7 roadmap

All five parts cover the shared workspace, rooms, interfaces, reusable definitions and media.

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

### Part IV — Interface Authoring (complete)
- Reuse the shared scene editing infrastructure.
- Virtual-screen coordinate editing.
- Interface layer, object and text authoring.
- Interface geometry editing.
- Preview interfaces over selected rooms.
- Preview multiple interface scenes together.
- Limited preview-only sample dynamic content.

### Part V — Actor, Item and Media Editors (complete)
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

### Milestone 8 — Animation Studio

See the [Milestone 8 roadmap](Milestone8.md).

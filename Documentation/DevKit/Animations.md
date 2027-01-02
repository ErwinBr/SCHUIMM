# Sprite animation editor

A sprite animation (`.anim.json`) has one or more clips, such as `idle` and `walk`. A clip shows drawings one after another. Open an animation from Project Explorer to edit it in Design. The editor is part of [Milestone 8](Milestone8.md): clips, spritesheets, exposures and events are edited here, and a preview plays them.

| Word | Meaning |
| --- | --- |
| Sprite | An image, a rectangle on it and a pivot. |
| Exposure | One drawing of a clip, shown for a number of timeline frames: its hold. |
| Timeline frame | The unit of time in a clip. The first one is frame 0. |
| FPS | How many timeline frames are played each second. |
| Event | A named moment on a timeline frame, such as `footstep`. Scripts can react to it. |

## Create an animation

1. Choose **New Resource...**, then **Sprite Animations**, and enter a file name.
2. Add the first clip, or continue without one.

No artwork is needed yet. An animation without clips, or with an empty clip, is unfinished: you can edit, save and reopen it, and Problems tells what is missing. Building requires a finished animation.

To rename or remove the whole animation, select it in either explorer and press F2 or Delete, or use its context menu. Game resources that use it follow a rename. Nothing replaces a deleted animation there, so check the list in the question first.

## Clips

Each clip is a row under its animation in Project Explorer. Select the row, or use the list above the canvas, to show a clip. The canvas draws it with its pivot on the red origin marker. **Fit** uses the size of all drawings of the clip, so the view does not jump from one to the next. Drag to move the view. The wheel zooms.

| Command | Effect |
| --- | --- |
| Add Clip... | Asks for a name, the FPS (1 to 240) and whether the clip loops in the game. |
| Rename... (F2) | Also updates the actors, rooms, interfaces, inventory items and cursors that use the clip. |
| Duplicate (Cmd/Ctrl-D) | Copies the clip with its exposures and events under a new name. |
| Remove Clip... (Delete) | Asks for a replacement when something still uses the clip. |

A new FPS changes how long the clip takes, not the exposures, holds or frame numbers of events. A clip that plays once may have an event on its end, after the last frame. When you let such a clip loop, DevKit asks what to do with that event, because the end of a looping clip is its frame 0.

## Timeline

The timeline is below the canvas. Drag the bar between them to change its height. A taller timeline has larger pictures. The red playhead marks the timeline frame that the canvas shows. Next to the buttons you see its frame number, the first and last frame, and the time in seconds.

| Action | How |
| --- | --- |
| Go to any frame | Click or drag on the ruler with the frame numbers. At an edge the timeline scrolls on. |
| One frame back or forward | The single arrow buttons, or `,` and `.` |
| Previous or next exposure | The double arrow buttons, or Up and Down |
| First or last frame | The buttons with a bar |
| Zoom | The - and + buttons or keys, Cmd/Ctrl with the wheel, or pinch |
| Show the whole clip | **Fit Timeline** |
| Scroll | The wheel or the scroll bar |

Moving the playhead changes nothing in the animation and keeps the selection. It pauses the preview. It closes **Edit Image**, which shows one selected exposure instead of the clip. Selecting an exposure brings the playhead to it. The keys work while the canvas or the timeline has the focus. In **Edit Image** the arrow keys on the canvas move the pivot.

## Preview

The preview plays the clip on the canvas with the same timing as the game. It continues while you change holds or the FPS, so you see the result at once. The preview never changes the animation, adds no undo steps and does not affect the game.

| Action | How |
| --- | --- |
| Play or pause | The first button, or Space. Playback starts at the playhead. |
| Stop | Goes back to the start |
| Restart | Plays from the start |
| Repeat | **Repeat Preview**. It starts as the clip's own **Loop**, which it does not change. |
| Speed | The button with **1x**, from 0.1x to 4x. The FPS of the clip does not change. |
| Play a part | Put the playhead on the first frame and press `[`. Put it on the last frame and press `]`. Both frames are included. |
| Play everything again | **Preview Whole Clip** |

In a narrow window some of these are in the **...** menu. The blue bar in the ruler shows the part that plays. When it repeats, playback goes from its last frame directly to its first. If you start outside this part, playback begins at its first frame. The part consists of frame numbers. It does not move along when you insert exposures before it. Another clip starts with its own **Loop** setting and without a part.

If a preview that does not repeat reaches the end, it stays on the last frame. Playing again starts from the beginning, also after you put the playhead on the last frame yourself. After a pause the preview always goes on where it was. The preview pauses when you hide the document, edit an image, add an event or click an exposure or event. A clip without a usable FPS or without exposures cannot play.

## Onion skin

**Onion Skin** draws the neighbouring exposures through the current one, each on its own pivot. Previous exposures are red and next ones are blue. Use it to check whether drawings line up. It shows exposures and not timeline frames, so a long hold still shows the drawings before and after it. It does not continue around the ends of a clip.

In **Onion Settings...** you choose up to five previous and five next exposures, and the opacity of the nearest ones. Exposures further away are fainter. The onion skin is hidden while the preview plays and in **Edit Image**. These settings last until you close the document.

## Exposures

The strip in the timeline shows the exposures of the clip in order. A block is as wide as its hold.

### Add artwork

1. Select the exposure after which the artwork should come. Without a selection it is added at the end.
2. Choose **Add Artwork...**.
3. Choose a spritesheet, or **PNG images** for images that are used without a spritesheet. One clip may mix them.
4. Select one or more drawings. Shift selects a range and Cmd/Ctrl adds single ones.
5. Enter the hold for each new exposure. For images, also choose where the pivot goes.

The drawings are added from top to bottom, whatever order you selected them in. Cells of a grid are listed row by row. Other sprites and images are listed by name, with `walk_2` before `walk_10`. A spritesheet that is new to this animation gets a name automatically.

You can also drop a file from either explorer. A PNG becomes an exposure with its pivot at the bottom centre. A spritesheet asks which sprites to add. Drop on the strip to choose the place, or on the canvas to add it behind the selection.

### Change exposures

| Action | How |
| --- | --- |
| Select | Click. Shift-click selects a range, Cmd/Ctrl-click adds or removes one, and Cmd/Ctrl-A selects all. Left, Right, Home and End move the selection. |
| Change the hold | Drag the end of a block, or enter **Hold** in Properties for all selected exposures. |
| Reorder | Drag the blocks, or use **Move Earlier** and **Move Later** (Alt-Left and Alt-Right). |
| Use another drawing | **Replace Artwork...** keeps the hold. |
| Split | Put the playhead inside a block that is held for more than one frame, then choose **Split at Playhead**. The second part starts at the playhead. |
| Duplicate | **Duplicate** (Cmd/Ctrl-D) puts a copy behind the selection. |
| Copy and paste | Cmd/Ctrl-C and Cmd/Ctrl-V, also between clips and animations of the project. Pasted sprites come from the same spritesheet file, also when the other animation uses that name for something else. |
| Remove | **Remove** (Delete). |

Each action, also a whole drag, is one undo step. Escape cancels a drag. An edit may take away the frame of an event. See [Events and exposures](#events-and-exposures).

### Images without a spritesheet

Select one exposure that shows a PNG directly and choose **Edit Image**, or double-click its block. The canvas then shows the whole image.

* Drag the handles to choose the part of the image that is used. Drag inside the rectangle to move it. **Use Whole Image** removes the rectangle.
* Drag the red marker to move the pivot. It moves by whole pixels, or by half pixels with Shift. The arrow keys move it one pixel, or ten with Shift. The pivot may lie outside the image.
* Properties has the same values, and a preset for the top left, centre or bottom centre. Pivots and presets can be set for several images at once.

The pivot is measured from the top left of the rectangle, so it moves along with the rectangle.

The rectangle and pivot of a sprite belong to its spritesheet and are only shown here. **Edit Sprite**, or a double-click on the block, opens it in the [spritesheet editor](Spritesheets.md). A change there is seen by everything that uses the sprite.

## Events

The strip under the ruler shows the events of the clip as flags, each on its timeline frame. The name of an event is free. A script reacts to it with a function of that name, but the function may come later. Names may repeat, and a frame may have several events.

| Action | How |
| --- | --- |
| Add | Double-click an empty place in the strip, or choose **Add Event...** to add one at the playhead. The dialog suggests names that this animation uses already. |
| Select | Click a flag. Shift-click selects a range, Cmd/Ctrl-click adds or removes a flag, and Cmd/Ctrl-A selects all. Left, Right, Home and End go along the events. |
| Move | Drag the flag, press Alt-Left or Alt-Right, or enter **Timeline frame** in Properties. |
| Rename | Double-click the flag, press F2, or use Properties. This works for several events at once. |
| Copy to another frame | Move the playhead there and choose **Duplicate at Playhead** (Cmd/Ctrl-D). Several events keep their distances. |
| Remove | **Remove** (Delete) |

Events on one frame share a flag and happen one after another. Click again to select the next one. The flag then shows for example `dust (2 of 3)`. **Happens Earlier** and **Happens Later** change the order. An event that you move to an occupied frame happens last there.

A clip that plays once may have events on its end, one frame after the last one. Drag a flag to the end or double-click behind the last exposure. An event that cannot be used has a red flag. Without a valid frame it is shown at the end of the clip. Properties tells what is wrong.

### Events and exposures

Events normally keep their timeline frame when you insert, remove, reorder or hold exposures differently. Turn on **Events Follow** above the canvas to move them along with the exposure that they are on. It is off when you open a document, and the line under the timeline tells when it is on.

With **Events Follow**:

* An event stays on the same frame within its exposure, also when the exposure moves or is split.
* An event on the end of a clip stays on the end.
* New, pasted and duplicated exposures come without events.

Sometimes the frame of an event disappears: the clip becomes shorter than the event, or with **Events Follow** its exposure is removed or held shorter. DevKit then lists these events and the nearest frames that are left. When another drawing takes the place of the removed one, the frame number may stay the same. Choose **Move Events**, **Delete Events** or **Cancel**. The exposures and events change together, in one undo step.

### Events in the preview

While the preview plays, the flag of each event that is passed lights up and its name appears in the line under the timeline. Events happen in the same order as in the game, also on frame 0, at each repeat and at the end of a clip that plays once. The preview never runs scripts and plays no sounds.

Only playing passes events. Moving the playhead or selecting something does not. If you start playing on the frame of an event, that frame was reached already and its events are not reported. The first frame of the clip, or of the part that plays, is the exception.

## Spritesheets

An animation refers to each [spritesheet](Spritesheets.md) by a short name of its own. **Add Spritesheet...** chooses the name for you. You can also drop a spritesheet on the canvas. The names are listed under **Spritesheets** in Project Explorer.

* **Rename...** updates every exposure of this animation. Other animations have their own names.
* **Open Spritesheet** opens it in the spritesheet editor. Sprites and pivots are edited there, because other resources share them.
* **Use Another...** lets the name stand for another spritesheet. It must have the sprites that the exposures use.
* **Remove...** asks for a replacement when exposures still use the name.

## Names that are in use

A rename or replacement and all its references are one undo step. Changed files open as modified tabs. Scripts that contain the name as text are listed and never changed. The editor refuses a change when a file that may use the clip is missing or in conflict, and asks first when such a file is broken. Undo and redo change all of these files or none.

A path counts however it is written: `./Actors/Hero/hero.anim.json` and `Actors/Hero/hero.anim.json` are the same file.

The name of a spritesheet belongs to the animation itself. **Rename...** and **Remove...** refuse when a clip with a wrong structure may use the name, and tell where. Repair that place in JSON first.

## Use a clip in the game

The editor only changes the animation itself. Something in the game has to show it:

| To use it for | Do this |
| --- | --- |
| A thing in a room | Open the room. Right-click **Objects** in Project Explorer and choose **New Animated Object...**, or **Layers** and **New Animated Layer...** for scenery. Choose the animation and its first clip. You can also drop the animation on the room. |
| An actor or inventory item | Choose the animation when you [create it](Resources.md), or add it to an existing one with [Design](VisualAuthoring.md#configure-actors-and-inventory-items). |
| A mouse pointer | Choose **New Cursor...** under **Cursors**. The pivot of each drawing is the point that clicks. |

Choose **Run** to see it. The game shows the same drawings on the same pivots, with the same holds and events as the preview. Where you place it in the room, and the room's perspective, decide its position and size.

## Undo, save and repair

Every dialog, drag or changed field is one undo step. The playhead, preview, onion skin, zoom and selection never change the animation. Design, Properties and JSON show the same text, and fields that the editor does not know are kept.

An animation with errors stays editable as long as its JSON can be read. You can repair one value while others are still wrong, in any order. Properties shows a value that cannot be used as it is written. An exposure whose artwork is missing keeps its place and hold, so that you can choose other artwork. The editor refuses a change that adds a new error, also when another exposure already has the same one. You can move or duplicate an exposure with errors. Sometimes a repair reveals another problem. Problems then shows what is left.

## Keyboard shortcuts

These work while the canvas or the timeline has the focus. Cmd is Ctrl on Windows and Linux.

| Key | Clip selected | Exposures selected | Events selected |
| --- | --- | --- | --- |
| Left, Right | Select the first or last exposure | Previous or next exposure. Shift extends the selection. | Previous or next event. Shift extends the selection. |
| Home, End | First or last exposure | First or last exposure | First or last event |
| Alt-Left, Alt-Right | | Move earlier or later | One frame earlier or later |
| Cmd-A | All exposures | All exposures | All events |
| Cmd-D | Duplicate the clip | Duplicate | Duplicate at the playhead |
| Cmd-C, Cmd-V | Paste at the end | Copy, and paste behind the selection | |
| Delete | Remove the clip | Remove | Remove |
| F2 | Rename the clip | | Rename |
| Escape | | Cancel a drag, or select the clip | Cancel a drag, or select the clip |

| Key | Effect |
| --- | --- |
| Space | Play or pause |
| `,` and `.` | One frame back or forward |
| Up, Down | Previous or next exposure, without selecting it |
| `[` and `]` | Start and end of the part that plays |
| `+` and `-` | Zoom the timeline |
| Arrow keys on the canvas in **Edit Image** | Move the pivot one pixel, or ten with Shift |

## Limitations

- Images are used as they are. There is no painting, trimming, packing or blending between drawings.
- A clip has at most 1024 exposures, 1024 events and 1 048 576 timeline frames. The FPS is a whole number from 1 to 240. The name of an event has at most 64 characters, fewer with accented letters.
- The preview shows one clip, without an actor, scaling or a room. It runs no scripts and plays no sounds.
- Events cannot be copied from one clip to another. Duplicating a clip includes them.
- Settings of the preview, the onion skin and **Events Follow** are forgotten when you close the document.
- The preview keeps a limited amount of artwork in memory. An image that is too large for it is reported and not drawn.
- Script text that builds the name of a clip in parts cannot be found.
- Keyframe clips are edited as Properties or JSON until a [later part](Milestone8.md) of Milestone 8. [Rigs](Rigs.md) have their own editor.

The code is described in [Architecture](Architecture.md#sprite-animation-editing).

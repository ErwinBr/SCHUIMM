# Sprite animation editor

A sprite animation (`.anim.json`) has one or more clips, such as `idle` and `walk`. A clip shows drawings one after another. Open an animation from Project Explorer to edit it in Design. The editor is part of [Milestone 8](Milestone8.md): clips and spritesheets can be managed here now. Exposures and events are still edited in [Properties or JSON](Resources.md#edit-and-save).

| Word | Meaning |
| --- | --- |
| Sprite | An image, a rectangle on it and a pivot. |
| Exposure | One drawing of a clip, shown for a number of timeline frames: its hold. |
| Timeline frame | The unit of time in a clip. The first one is frame 0. |
| FPS | How many timeline frames are played each second. |

## Create an animation

1. Choose **New Resource**, then **Animation**.
2. Add the first clip, or continue without one.

No artwork is needed yet. An animation without clips, or with an empty clip, is unfinished: you can edit, save and reopen it, and Problems tells what is missing. Building requires a finished animation.

## Clips

Each clip is a row under its animation in Project Explorer. Select the row, or use the list above the canvas, to show a clip. The canvas draws it with its pivot on the red origin marker. **Fit** uses the size of all drawings of the clip, so the view does not jump from one to the next. Drag to move the view. The wheel zooms.

| Command | Effect |
| --- | --- |
| Add Clip... | Asks for a name, the FPS (1 to 240) and whether the clip loops in the game. |
| Rename... (F2) | Also updates the actors, rooms, interfaces, inventory items and cursors that use the clip. |
| Duplicate (Cmd/Ctrl-D) | Copies the clip with its exposures and events under a new name. |
| Remove Clip... (Delete) | Asks for a replacement when something still uses the clip. |

A new FPS changes how long the clip takes, not the exposures, holds or frame numbers of events. A clip with an event on its very last moment cannot loop: the end of a looping clip is its frame 0.

## Spritesheets

An animation refers to each [spritesheet](Spritesheets.md) by a short name of its own. **Add Spritesheet...** chooses the name for you. You can also drop a spritesheet on the canvas. The names are listed under **Spritesheets** in Project Explorer.

* **Rename...** updates every exposure of this animation. Other animations have their own names.
* **Open Spritesheet** opens it in the spritesheet editor. Sprites and pivots are edited there, because other resources share them.
* **Use Another...** lets the name stand for another spritesheet. It must have the sprites that the exposures use.
* **Remove...** asks for a replacement when exposures still use the name.

## Names that are in use

A rename or replacement and all its references are one undo step. Changed files open as modified tabs. Scripts that contain the name as text are listed and never changed. The editor refuses a change when a file that may use the clip is missing or in conflict, and asks first when such a file is broken.

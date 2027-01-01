# Spritesheet editor

A [spritesheet](../Architecture/Sprites.md) names pieces of artwork on one or more PNG images, its texture pages. Animations, rigs and keyframe clips use the sprites by name. Open a `.sprites.json` file to edit it in **Design**. Its pages, grids and sprites are rows below the sheet in Project Explorer. A sheet is always listed there, also before an animation uses it. Properties then shows **Unused**. Properties shows the fields of the selection.

## Create a sheet

1. Import the PNG images with **Import Files** in File Explorer.
2. Choose **New Resource**, then **Spritesheet**. Choose the first image or continue without one.
3. Use **Add Grid** for regular artwork or **Draw Sprite** for single pieces.

A sheet needs at least one page and one named sprite. Until then it is unfinished: you can edit, save and reopen it, and Problems tells what is missing. Building requires a finished sheet.

## View and select

| Control | Effect |
| --- | --- |
| Page list | Shows another texture page. This is not an edit. |
| Fit, 100%, − and + | Zoom. 100% shows one artwork pixel per rendering pixel. The wheel, middle button and Pan tool work as in [rooms](VisualAuthoring.md#work-with-a-room). |
| Overlays | Hides grids, outlines and pivots. |
| Isolate | Shows only the selected sprite with its pivot. |
| Click | Selects a cell or sprite. Alt-click cycles through overlapping sprites. |
| Cmd-click (Ctrl-click) or a marquee | Selects several cells and sprites. |
| Escape | Cancels a drag. Otherwise selects the grid of a cell, then the whole sheet. |

A checkerboard marks transparent pixels. Commands for the selection are on the second toolbar row, in the canvas menu and under **Spritesheet Actions...** in Project Explorer.

## Texture pages

**Add Page...** adds a project image. You can also drop a PNG from File Explorer on the canvas. Several pages may use one image. **Rename...** also updates the grids and sprites on the page. **Remove Page...** removes them with the page.

**Replace Image...** keeps every definition. If the new image is smaller, Problems lists the grids and sprites that no longer fit. Select each one and correct it, in any order. A missing or unreadable image leaves the rest of the sheet editable.

## Grids

A grid cell holds one drawing. **Add Grid...** asks how many drawings are next to each other (columns) and below each other (rows), and divides the page evenly. An image of 2412 x 3260 pixels with 6 columns and 5 rows gets cells of 402 x 652. The dialog tells how many pixels remain unused. Enter an origin or spacing for artwork with margins or gaps.

Choose **Cell size in pixels** if you know the size instead. **Fill Page** then uses as many whole cells as fit. The default pivot applies to every cell. A page can hold several grids next to manual sprites.

A new grid has no sprites yet: a cell becomes a sprite when it has a name.

Select a grid to drag it, or to drag the handles for the cell size and for the number of columns and rows. Properties has the same values as numbers. The complete grid must fit the page. Names and individual pivots stay with their column and row when the counts change. Shrinking a grid past named cells asks before it removes them.

Cells without a name are unused. Use **Name...** on one cell or **Mark Unused** on several. **Name Cells...** numbers the selected cells, or the whole grid, from a prefix, a first number and a number of digits. It lists every name before anything changes. A name that is invalid or already used blocks the change. **Keep existing names** fills only the unused cells.

## Manual sprites

With **Draw Sprite**, drag over the artwork. The rectangle covers every pixel you touch. Move a sprite by dragging and resize it with its handles, or enter whole pixels in Properties. The arrow keys move the selection by one pixel, or ten with Shift. Rectangles may overlap but must stay on the page.

**Duplicate** copies a sprite under a new name. **Move to Page...** keeps the name and the pivot. The rectangle must fit the other page.

## Pivots

The pivot is the point of a sprite that is placed at its position. It is measured in pixels from the top-left corner of the sprite, on pixel edges, and may lie outside the sprite. Drag the marker, enter X and Y, or use **Top Left**, **Centre** and **Bottom Centre**, which use the size of each selected sprite. Dragging uses whole pixels. Hold Shift for half pixels. With **Isolate** on, the arrow keys move the pivot.

A grid has a default pivot for all of its cells. Changing the pivot of one or more cells gives those an individual pivot. Later changes of the default leave them alone. **Used pivot** in Properties shows which one applies. **Reset Pivot** returns to the default. Renaming a cell keeps its pivot, and marking it unused removes it. A pivot written in JSON for a name the grid does not have is an error that **Remove Stray Pivots** repairs.

## Rename and remove sprites that are in use

Animations, rigs and clips refer to a sprite by the sheet and its name. Renaming updates those references in all resources, including closed ones and unsaved tabs. The changed files open as modified tabs. The rename and the updates are one undo step. Save All writes them.

Removing a sprite that is still used asks for a replacement among the remaining sprites. The change is refused while an open resource that mentions the sheet is missing on disk or in conflict: restore the file, save or close the tab, or resolve the conflict first. Some errors hide which sprites a resource uses, such as a list of frames in the wrong place. The editor then names the resource and the part that it cannot check, and asks before continuing. Errors that cannot hide the sprite are no obstacle.

Names in scripts are text and are never changed. The editor names the scripts that contain the old name so that you can check them.

## Undo, save and repair

A drag, a dialog or a changed field is one undo step. Zoom, the active page and the selection never modify the document. Design, Properties and JSON show the same text. Fields and formatting that the editor does not know are preserved.

A sheet with errors stays editable as long as its JSON can be read. You can repair one value while others are still wrong, in any order. Properties shows a value that cannot be used as it is written, and **Missing** where there is none. Changing one value leaves the values next to it alone. The editor refuses a change that adds a new error. Repairing a value may reveal that the other values do not fit the page. That repair is accepted, and Problems shows what is left.

## Limitations

- Images are used as they are. There is no packing, trimming, splitting or automatic detection of sprites.
- A sheet has at most 64 pages, 256 grids and 16 384 sprites.
- The preview keeps a limited amount of artwork in memory. An image that is too large for it is reported and not drawn.
- Script text that builds a sprite name in parts cannot be found.
- Grids are rectangular and follow row-major order. Reordering grids is possible in JSON.

## Implementation

- [Sheets](../../Source/Editor/Sheets.h) in Editor Core projects the document text into pages, grids and sprites. It reads every usable entry, so one error does not hide the others. The projection also supplies the explorer rows.
- Validation checks every property, and every component of an array, on its own with the readers that the runtime uses. The runtime decoder has the last word: a difference between the two is reported as a problem.
- [References](../../Source/Editor/References.h) finds the uses of names that one resource defines. It covers the project and every open document, and tells confirmed uses from resources that cannot be checked and documents that are missing or in conflict. The reader of each format decides what a reference is.
- `SheetEdit` holds one authored change on a snapshot. Commit refuses new problems and publishes the sheet and its users with `Session::editTogether`.
- [SheetPanel](../../Applications/DevKit/SheetPanel.h) is the canvas and its commands. It implements [DesignView](../../Applications/DevKit/DesignView.h), the interface between a document page and its visual editor. The editors of the [next parts](Milestone8.md) implement the same interface.
- The panel draws whole pages from a bounded cache that decodes on a worker. A sprite never has its own texture.

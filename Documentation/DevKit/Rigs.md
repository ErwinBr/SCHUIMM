# Rig editor

A rig (`.rig.json`) is a puppet made of nodes. Each node has a place relative to its parent, and can show a sprite. Keyframe clips move the nodes by their name. Open a rig from Project Explorer to edit it in Design. The editor is part of [Milestone 8](Milestone8.md). The [format](../Architecture/Rigs.md) has the details of every value.

## Create a rig

1. Choose **New Resource...**, then **Rigs**, and enter a file name. The folder must exist. Make one with **New Folder...** first.
2. Add a first node named `root`, or continue without one.

A rig without nodes is unfinished: you can edit, save and reopen it. Problems and Properties tell what is missing. Building a game that uses it requires a finished rig.

### Make a figure

1. Import the PNG images in File Explorer. To cut several parts out of one image, make a [spritesheet](Spritesheets.md) first. The pivot of each sprite is the point where that part is attached: the shoulder of an arm, the neck of a head.
2. Select `root` and choose **Add Child with Artwork...** for the body. Select the body and add the head and arms in the same way, or drop their artwork on it.
3. Drag each part to its place. Turn and scale it where needed.
4. Put an arm behind the body with **Send Backward**.
5. Choose **Save All**.

### Use it in the game

1. Choose **New Resource...**, then **Actors**, and choose **Rig** as the initial appearance. Choose the rig, a keyframe clip and a name for the animation. For an existing actor, set the rig and clips in its [definition](VisualAuthoring.md#configure-actors-and-inventory-items).
2. Add the actor to a room, and run the game.

An actor with a rig needs at least one keyframe clip, and the rig needs every node that its clips move. Keyframe clips are made in Properties or JSON until a [later part](Milestone8.md) of Milestone 8.

## The canvas

The canvas shows the rest pose: the rig as the game draws it while no clip moves it.

| To | Do this |
| --- | --- |
| Select a node | Click its artwork or its mark, a small diamond at the point where it is attached. A selected node has a solid mark and an outline. |
| Reach what lies behind | Alt/Option-click again, or select it in Project Explorer. Transparent pixels of artwork are not clickable. |
| Select several nodes | Cmd/Ctrl-click them, or drag a rectangle from an empty place (not in the **Rotate** tool while one node is selected). Cmd/Ctrl-drag adds to the selection. Cmd/Ctrl-A selects all. |
| Select nothing | Click an empty place or press Escape. |
| Move the view | Zoom with the mouse wheel or by pinching, drag with the middle button or use the **Pan** tool. **Fit** shows the whole rig. |
| Hide the marks | Turn off **Nodes**. Lines connect each node with its parent. |
| Find the position of the actor | The red cross of **Origin**. |
| Get a node out of the way | In Project Explorer, click its eye to hide it or its padlock to lock it, with everything below it. A dash means that some nodes below it are hidden or locked. The icons on **Nodes** are for all of them. |

A hidden node is not drawn. A hidden or locked node cannot be clicked on the canvas, and a locked one cannot be changed or deleted. Select it in Project Explorer to see its values. This belongs to the open tab: it is not saved, has no undo step and changes nothing in the game. To hide a node in the game, use **Visible** in Properties.

### Move, rotate and scale

| To | Do this |
| --- | --- |
| Move nodes | In the **Select and Move** tool, drag one of the selected nodes, or press the arrow keys. Everything attached to them comes along. |
| Move to a grid | Turn on **Snap**. **Spacing...** sets the distance and **Grid** shows the lines, which start at the origin of the rig. The first selected node lands on a line and the others keep their distance. An arrow key then moves by one step of the grid. Hold Shift to do the opposite of **Snap**. |
| Rotate a node | In the **Rotate** tool, drag around the node. Farther away is more precise. Hold Shift for steps of 15 degrees. Going round more than once adds whole turns. |
| Scale a node | Drag a square on a side to change one direction, or on a corner to keep the proportions. With Shift a side keeps the proportions too. Past the node itself the artwork is mirrored. Small artwork, and a node without artwork, only have their squares in the **Scale** tool. |
| Stop halfway | Press Escape. Nothing has changed. |

A node turns and scales around the point where it is attached, which is the pivot of its artwork. A drag changes the same values that Properties shows, relative to the parent, and is one step for Undo. Properties also takes exact values.

A node cannot be dragged when a scale above it is 0 or almost 0, since no place on the canvas then belongs to it. The line below the canvas tells so. Type the values in Properties, or change that scale first.

The line below the canvas tells why a selected node cannot be seen, for example because its scale is 0. When a part of the rig needs repair, that node and everything below it are left out and the rest stays visible.

### Drop artwork

Drag a PNG image or a spritesheet from Project Explorer or File Explorer onto the canvas. With a spritesheet you choose one of its sprites. Then you choose what it is for:

| Dropped on | Choices |
| --- | --- |
| A node | Replace its artwork, attach a new node to it, or add a new root node. |
| An empty place, with one node selected | Attach a new node to the selected one, or add a new root node. |
| An empty place, with nothing selected | It becomes a new root node. |

The pivot of the artwork lands at the pointer. That is the bottom centre of a PNG image. **Snap** works as for a move. A new node gets its name from the artwork. A node that gets other artwork keeps its name, place and other values.

## Nodes

Project Explorer shows the spritesheets of the rig and, under **Nodes**, each node below its parent. A rig can have several root nodes. Cmd/Ctrl-click selects several nodes. A node with a problem has **(needs repair)** behind its name. Artwork with a draw order other than 0 has that number there too, such as `arm (-1)`.

| To | Do this |
| --- | --- |
| Add a node | Select its parent and choose **Add Child Node...**, or choose **Add Root Node...**. |
| Add a node that shows something | **Add Child with Artwork...** and **Add Root with Artwork...** ask for the artwork first. The name comes from the artwork. |
| Rename | Press F2, choose **Rename...** or change **Name** in Properties. Its children stay attached. |
| Copy | **Duplicate** (Cmd/Ctrl-D) copies the selected nodes. **Duplicate Branch** also copies everything below them. Copies get names such as `arm_2`. Clips do not move them. |
| Attach to another node | Drag its row in Project Explorer onto the other node, or onto **Nodes** to make it a root node. **Attach To...** and **Parent** in Properties do the same, also for several nodes. Everything below the node comes along. |
| Delete | Press Delete or choose **Delete...**. If other nodes are attached to it, you choose whether they go too or stay. |
| Change the artwork | **Choose Artwork...** offers the sprites of a spritesheet and the PNG images of the project. **Remove Artwork** keeps the node. |
| Change what is in front | **Bring Forward** draws the node after the next artwork, **Send Backward** before the previous one. |

The commands are above the view, and in the context menu of Project Explorer. Undo and redo also bring the selection back.

A node keeps its own values when it gets another parent, so it may move on the screen. A node cannot be attached to itself or to something below it.

What is in front does not depend on the hierarchy: an arm can be drawn behind the body that it is attached to. **Bring Forward** and **Send Backward** change the draw order of as few nodes as possible, often only the selected one. The line below the canvas names the artwork that was passed, which may be somewhere else in the rig. A locked node keeps its draw order.

## Properties

| Property | Default | Meaning |
| --- | --- | --- |
| X, Y | 0 | Pixels from the origin of the parent, in the directions of the parent. |
| Rotation | 0 | Degrees, clockwise. More than one turn is allowed. |
| Scale X, Scale Y | 1 | Also negative or 0. |
| Flip X, Flip Y | No | Mirrors the node and everything below it. |
| Visible | Yes | An invisible node also hides everything below it. |
| Opacity | 1 | From 0 to 1. Everything below the node gets it too. |
| Tint | #FFFFFF | A colour that is multiplied with the artwork, also below the node. |
| Draw order | 0 | Lower is drawn first. It does not depend on the parent. Nodes with the same draw order are drawn in the order of the file. |

A grey value, or one marked **Default**, is not in the file. Clear a field to go back to the default. With several nodes selected, Properties shows the values that they share, and a change applies to all of them. A wrong value is shown as it is written, so that you can repair it.

Sprites of a spritesheet have their rectangle and pivot there. **Edit Sprite** opens it. A change there is for every rig, animation and other resource that uses the sprite. A PNG image that is used directly has its own rectangle and pivot in the rig.

## Spritesheets of the rig

A rig refers to each spritesheet by a short name of its own. Choosing or dropping artwork adds the spritesheet by itself. Select it in Project Explorer for these commands:

| To | Do this |
| --- | --- |
| Add one before you need it | **Add Spritesheet...** |
| Change its name in this rig | **Rename...**. The nodes follow. |
| Take the same sprites from another file | **Use Another...**. The sprites must have the same names there. |
| Remove it | **Remove...**. When nodes use it, you choose the spritesheet that replaces it. |
| Edit it | **Open Spritesheet** |

When you rename a sprite in the spritesheet editor, the rigs that use it follow.

## Keyframe clips

A clip refers to nodes by name. When you rename a node, the clips that only actors with this rig play follow without a question. The **Keyframe Clips** dialog opens when there is something to decide:

| Question | When | Answers |
|---|---|---|
| Movement of deleted nodes | A clip animates a node that you delete | Delete the tracks, or use them for another node. That node cannot have a track for the same value already |
| Clips that other rigs play too | An actor with another rig, or without one, plays the clip as well | The clip stays as it is. The actors with this rig get a changed copy. You can change its name, such as `nod_puppet` |
| Clips that no actor plays | The clip has the name of the node, but nothing tells for which rig it was made | Change it too, or leave it as it is |

With **Cancel** nothing changes. When an answer is not possible, DevKit says why and asks again, with your other answers kept. A clip cannot lose its last track this way: let another node use it, or delete the clip first.

The rig, the clips, the copies and the actors are one undo step. A copy is written to disk at once and Undo removes it. Use **Save All** for the other changes. Scripts never change.

If a clip or actor contains errors and may use the node, DevKit asks whether to go on without it. Files that were changed by another program have to be resolved first.

## Repair a rig

A rig with errors stays editable as long as its JSON can be read. Problems lists what is wrong, and a double-click selects the node. You can repair one value while others are still wrong, in any order. The editor refuses a change that adds a new error, also when another node already has the same one. Sometimes a repair reveals another problem. Problems then shows what is left.

| Problem | Repair |
| --- | --- |
| A value cannot be used | Properties shows it as it is written. Type another one, or clear the field for the default. |
| The parent does not exist, or nodes are attached to each other in a circle | Choose another **Parent**. |
| Two nodes have the same name, or a name is missing | Change **Name**. Children belong to the first node with that name. |
| The spritesheet, sprite or image is missing | **Choose Artwork...**, or bring the file back. |
| A rectangle lies outside an image that has become smaller | Change **Source X** and the other source fields. |

Artwork that changes in another tab or program shows at once. When another program changes the rig itself while you have unsaved changes, the rig cannot be edited until you choose one of the versions.

## Keyboard shortcuts

These work while the canvas has the focus. Cmd is Ctrl on Windows and Linux. F2, Delete and Cmd-D also work on the nodes in Project Explorer.

| Key | Effect |
| --- | --- |
| Arrow keys | Move the selected nodes one pixel, or one step of the grid with **Snap** |
| Shift with an arrow key | The opposite of **Snap** |
| F2 | Rename |
| Delete | Delete the nodes, or remove the spritesheet |
| Cmd-D | Duplicate |
| Cmd-A | Select all nodes |
| Escape | Stop a drag, or select nothing |

## Limitations

- The canvas shows the rest pose only. Play the animations in the definition of an actor, or run the game.
- A rig has at most 1024 nodes, 64 levels deep.
- A node that gets another parent keeps its values. There is no option that keeps its place on the canvas.
- A node turns around the pivot of its artwork. It has no pivot of its own.
- Several nodes can be moved together, but are turned and scaled one at a time. To turn a group, attach the nodes to one node and turn that.
- Nodes cannot be copied from one rig to another.
- What is hidden or locked is forgotten when you close the document.
- Rigs have no bending artwork, constraints or inverse kinematics.
- Scripts are not changed when a node, clip or sprite gets another name.

The code is described in [Architecture](Architecture.md#rig-editing).

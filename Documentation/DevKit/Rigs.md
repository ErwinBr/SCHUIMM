# Rig editor

A rig (`.rig.json`) is a puppet made of nodes. Each node has a place relative to its parent, and can show a sprite. Keyframe clips move the nodes by their name. Open a rig from Project Explorer to edit it in Design. The editor is part of [Milestone 8](Milestone8.md) and not finished: nodes are edited in Project Explorer and Properties. The canvas follows. The [format](../Architecture/Rigs.md) has the details of every value.

## Create a rig

1. Choose **New Resource...**, then **Rigs**, and enter a file name.
2. Add a first node named `root`, or continue without one.

A rig without nodes is unfinished: you can edit, save and reopen it. Problems and Properties tell what is missing. Building a game that uses it requires a finished rig.

## Nodes

Project Explorer shows the spritesheets of the rig and, under **Nodes**, each node below its parent. A rig can have several root nodes. Cmd/Ctrl-click selects several nodes. A node with a problem has **(needs repair)** behind its name.

| To | Do this |
| --- | --- |
| Add a node | Select its parent and choose **Add Child Node...**, or choose **Add Root Node...**. |
| Rename | Press F2, choose **Rename...** or change **Name** in Properties. Its children stay attached. |
| Copy | **Duplicate** (Cmd/Ctrl-D) copies the selected nodes. **Duplicate Branch** also copies everything below them. Copies get names such as `arm_2`. Clips do not move them. |
| Attach to another node | Choose the **Parent** in Properties. Everything below the node comes along. |
| Delete | Press Delete or choose **Delete...**. If other nodes are attached to it, you choose whether they go too or stay. |
| Change the artwork | **Choose Artwork...** offers the sprites of a spritesheet and the PNG images of the project. |

The commands are above the view, and in the context menu of Project Explorer. Undo and redo also bring the selection back.

A node keeps its own values when it gets another parent, so it may move on the screen.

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

Sprites of a spritesheet have their rectangle and pivot there. **Edit Sprite** opens it. A PNG image that is used directly has its own rectangle and pivot in the rig.

## Keyframe clips

A clip refers to nodes by name. When you rename a node, the clips that only actors with this rig play are changed in the same undo step. Some changes need a choice that the editor does not offer yet. It then tells which clip is in the way and changes nothing:

- Deleting a node that a clip animates.
- Renaming or deleting a node when its clip is also played by an actor with another rig, or by no actor at all.

The code is described in [Architecture](Architecture.md#rig-editing).

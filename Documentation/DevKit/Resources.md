# Resource and document management

## Find and inspect

Use the [required filename suffix](../Architecture/ResourceFormats.md#authored-filenames) for each resource family. A file such as `Hall.json` can be inspected as JSON. Only a file named with the room suffix, such as `Hall.room.json`, can be registered as a room.

Open the project's `.schuimm-project.json` file. **View → Explorers** shows two trees. Drag the divider to adjust their heights. The DevKit remembers the split. Double-click the divider for equal heights or use **View → Restore Default Layout** to reset the entire workspace.

* **Project Explorer** groups the configured game and its reachable resources by type. The actor in `Keeper.actor.json` appears as `keeper_model`. Resources without an ID use their filename stem. Scripts keep the `.sch` extension. Fonts, audio and cursors appear under their declared names.
* **File Explorer** shows folders and filenames under the asset root, including unused files. Copying a file here makes it available to the editor. It becomes part of the game when the game registers it or a reachable resource references it. For example, an imported TTF needs a font declaration in the game definition.

Each tree has its own filter. Search by resource ID or path above and by path below. Selecting an entry highlights its counterpart when visible. **Show in File Explorer** and **Show in Project Explorer** clear the destination filter if necessary. A file with no project entry has no jump to Project Explorer.

Double-click a JSON file or a [script](Scripts.md) in either tree to open the same document tab. Double-click a named font, cursor or audio declaration to open its Design view in the game definition. Double-click a raw image, font or audio file to inspect it without registering it. Use **Open Externally** in File Explorer to launch an external editor. **Show Containing Folder** opens the platform file manager.

Hover over a row for its path. Select it to see the type, available ID, file, status, size, media details, references and known users in **Properties**. A folder or file without a counterpart stays selected while the other tree clears its selection. **Registered** identifies direct game registrations. **Referenced dependency** means the game reaches the file through a reference. **Unused** means the editor cannot trace a path to the file. Check scripts and invalid resources before deleting anything. Properties also reports warnings, errors and unsaved changes.

**Problems** reports parser, resource decoder, reference and external-file errors. Double-click a line to open the resource. When the parser supplies a location, the editor goes to that line and column. For validation errors the editor matches the decoder path to a JSON pointer. For example, `objects[2].position` selects `/objects/2/position`. If a required field is absent, navigation selects the closest existing container when available. Use **Resources → Refresh and Validate** after external work. Compilation remains the final check for scripts, full resource relationships and media content.

## Edit and save

Rooms, interfaces, actors, inventory items, [spritesheets](Spritesheets.md), [animations](Animations.md) and [rigs](Rigs.md) open in [Design](VisualAuthoring.md). Use the tab selector to switch to **Properties** or **JSON**. Double-click an entry in the property tree or use **Edit**. File references offer a searchable chooser and also accept a relative path. **Add** appends an array value or prompts for an object key and an initial value. **Remove** omits an entry. **Set null** leaves an explicit null. **Up** and **Down** move entries within a collection. These operations do not insert absent defaults.

The tree supports all nine JSON resource families. It uses shared numeric, text, boolean, coordinate, rectangle, colour, choice and file-reference controls. Complex properties such as polygons, animation mappings and keyframes can be edited by expanding the tree or editing their JSON value. Use [room composition](VisualAuthoring.md#compose-a-room) to create and arrange scenery, animated or static objects, text, objects without artwork and actors. Right-click an embedded element to edit, rename, copy, duplicate or delete it in its owning room. Dropping a compatible resource onto the room creates a placement and leaves the original file alone. [Sprite animations](Animations.md) have a timeline. One for keyframe clips follows in a later part of [Milestone 8](Milestone8.md). Adding new schema fields can require entering the property name and a JSON value. Refer to the [engine resource documentation](../Architecture/ResourceFormats.md).

JSON mode provides syntax colours, line numbers, automatic indentation, Find, Replace, Replace All and Go to Line. See the [shared shortcuts and project search](Scripts.md). Malformed input, including a duplicate key, remains editable as entered. A parser error or incompatible resource version blocks structured editing. A semantic error allows repairs to the parts the editor can interpret. Switching views does not save, format or create an undo step.

An asterisk means the buffer differs from the saved text. An exclamation mark indicates an error, missing file or conflict. Tabs use `[warning]` or `[info]` for lower severities. Save and Save All ask about errors only on modified documents being saved. Use **Save** or **Save All** to publish edits. [Building a game](Playtesting.md) also saves all modified documents automatically, including unfinished text. You may explicitly save unfinished text. Unchanged files are left untouched. Save All reports individual failures and keeps unsuccessful buffers open. Saving retains undo history. Undoing a saved edit makes the document modified again.

Close Document uses the platform's usual close shortcut. Close Other Documents and Close All Documents apply to resource tabs. Close Project is separate. When closing, choose Save, Discard or Cancel. A replacement project is loaded and indexed before the existing documents are asked to close.

For [interface authoring](VisualAuthoring.md#compose-an-interface), register a `.interface.json` in the game and expand its Layers and Objects in Project Explorer. These children live in the interface file. The background, other preview interfaces and temporary samples stay outside the document.

## Create a font, audio entry or cursor

Import the asset into **File Explorer** first. Then right-click **Fonts**, **Audio** or **Cursors** in **Project Explorer** and choose the matching command. Alternatively, drag the file from File Explorer onto that category to preselect it.

| Command | What to choose |
| --- | --- |
| **New Font…** | Choose a TTF, OTF or TTC file and a size from 1 to 256 pixels. Type sample text to preview the selected font. The sample text stays in the dialog. |
| **New Audio…** | Choose a WAV or Ogg Vorbis recording. Use the resulting ID in scripts. |
| **New Cursor…** | For a PNG, enter the hotspot in pixels from the top left. The hotspot must fall inside the image. For a sprite animation, choose a clip. Each frame uses its own pivot as the hotspot. |

Give the entry an ID unique within its category. Start with an ASCII letter or underscore and use letters, digits and underscores. You can reuse the same asset with different IDs, for example to create two sizes of one font.

**Create** selects the new entry and makes one undoable edit in **Game Settings**. Save the game definition to keep it. Cancel leaves it untouched. Creating a cursor does not set the game's default cursor. To choose a specific font for dialogue, set the game's `speech.font` to the new ID. See [game settings](../Architecture/ResourceFormats.md) for the available options.

## Register by dragging

Drag an unregistered room, inventory item, interface or script from **File Explorer** onto its highlighted category in **Project Explorer**. Confirm registration to update the game definition on disk. A script registered this way becomes a global script. If the category is hidden by a filter, clear the project filter first. Dropping on an unrelated category or an individual entry has no effect.

Crossing between the explorers leaves the original file in place. Dragging within File Explorer still moves files and folders.

## Organise assets

Right-click an entry for actions that apply to it. The **Resources** menu keeps unavailable commands greyed out. Right-click a category such as **Rooms** for **New Room** or **Register Existing Room** when an unregistered room is available. Named entries offer **Open Declaration** to edit the corresponding property in the game document.

Use **File Explorer** for folder creation, imports, renaming, moving and deletion. Creating a folder selects it in the tree. Register individual resources inside a folder as needed. Paths are relative to the asset root with `/` separators. See [portable names](Projects.md#portable-names-for-new-files).

* **New Resource** asks for a resource family, path and applicable [script identifier](VisualAuthoring.md#identifiers). Choose dimensions for a room or choose existing artwork for an actor or item. A traditional actor or animated item needs a clip and logical name. A rigged actor needs a rig and compatible keyframe clip. An interface starts empty. A [spritesheet](Spritesheets.md#create-a-sheet) starts with an image of your choice, or unfinished without one. An [animation](Animations.md#create-an-animation) starts with a first clip if you want one, and needs no artwork yet. A [rig](Rigs.md#create-a-rig) starts with a root node if you want one. Associate a script if desired. When required artwork is unavailable, an explicitly unfinished definition needs repair before building. Other resource families retain the JSON template workflow. Rooms, interfaces, items and global scripts can be registered as part of creation.
* **Register in Game** and **Unregister from Game** edit the configured game definition. Only the applicable command is available for rooms, items, interfaces and global scripts. Unregistering leaves the file in place. Fonts, audio and cursors are declarations in the game document.
* **Import Files** copies selected files, including PNG, WAV, Ogg Vorbis, TTF, TTC, OTF, SCHUIMM scripts and authored resource formats. Drop files onto File Explorer or use **Import Folder** to preserve a directory hierarchy. Choose the destination. For a collision rename the incoming entry, skip or cancel. Folder import skips protected names and rejects unsupported children. Dependencies are not fetched. Check Problems afterward.
* **Duplicate** creates a separate file and leaves shared dependencies alone. Provide a different identifier where required. [Names of the script language](VisualAuthoring.md#identifiers) are refused for rooms, items and interfaces. The copy starts unregistered.
* **Rename** (F2), **Move** and **Delete** work on a file in either explorer. They are in the context menu and under **Resources**. Rename and Move change paths without changing script names or IDs. A new filename without an ending keeps the old one. In File Explorer you can drag into a folder. Review the list of affected files. A directory move matches complete path components.
* **Delete** removes the selected file or subtree, leaving dependents intact. Broken references can be repaired later. Undo before closing the session if necessary.

These are explicit filesystem operations. They can write registration and reference changes immediately. Save documents that require reference rewrites or cancel. An open script can move with unsaved edits while keeping its disk version separate. Unrelated unsaved buffers remain in memory. An invalid document can block a move when its references cannot be determined safely. The descriptor, asset root and configured game file are protected against ordinary moves and deletion.

## External tools and recovery

A clean tab reloads a changed file. A dirty tab keeps the editor buffer and reports a conflict. Use **Resolve Active Document** to reload, keep the current buffer pending an explicit save, or save a separate copy to a new path. A missing file stays open. Locate the file or save a separate copy before discarding it. Restore a missing game file and refresh. Reopen after a descriptor or root replacement.

Use **Repair External Move** to review the old path, enter or check the proposed replacement and inspect known users. Suggestions can come from paired watcher events, native identity or matching content. They are never applied automatically. If ambiguous, supply the replacement manually. Cancel to leave the issue unresolved. Confirming the location reconnects open tabs. If a moved file was also edited externally, a clean tab reloads. A modified tab keeps your changes and reports a conflict. Use **Resolve Active Document**, then return to **Repair External Move**. Updating references requires separate confirmation and leaves unresolved conflicts untouched. Undoing it leaves the external filesystem move intact.

While a project is open the DevKit periodically checkpoints unsaved buffers in the application data directory under `org.schuimm.devkit/Recovery`. On reopening choose Recover, Discard or Later. **Review Recovery Copies** shows deferred records even for open tabs. A preview helps identify the copy. Choosing Later leaves it in place. New edits get a separate checkpoint. Recovering into an open tab requires confirmation and leaves any displaced unsaved buffer available in the recovery list. Discard removes only the selected copy. Saving or closing the active document leaves deferred copies intact. A failed checkpoint is reported by path and remaining documents still get their own attempts. A recovery restores an editing buffer. If the file changed or disappeared, resolve the conflict before publishing. Checkpoints are local to the descriptor path and are not project assets. Work since the last checkpoint can still be lost in a crash.

## Editor Core contract

`editor::Session` is GUI independent. It owns the indexed inventory, open documents, diagnostics, relocation suggestions and project-wide command history. Paths are exact asset-relative spellings. `fs::fileStamp` provides local identity and change hints. A different spelling resolving to the same file reuses the indexed path. Multiple hard links are protected against document editing. ASCII case mismatches are diagnosed even on case-insensitive hosts. Unicode normalisation and locale-specific case equivalence are filesystem dependent.

For a new editor, request `Session::open` and retain its shared document. Read `Document::text` and `model`. Use `Session::property` for individual field operations and `Session::edit` for a complete source edit. Group an interaction by committing its final change once. The engine's strict decoder accepts or rejects JSON before source tokens are located. The field table contains offsets into the current UTF-8 source only. Discard old offsets after each edit. Structured edits splice intended ranges and preserve untouched text, including unknown fields and number spelling. Runtime objects are temporary validation results. They are never serialised back as authored data.

The controller observes session revisions, refreshes views after commands and debounces validation while typing. Scintilla's independent undo collection is off. History groups nearby typing and stores at most 128 commands with an approximate 32 MiB text budget. Text commands follow the open document across renames. Closing it or accepting an external reload clears those commands under all prior names. Saving a moved script updates the expected contents for undo and redo of its moves. For folder moves the editor recomputes parent fingerprints from recorded entries so external edits to siblings still block reversal. Filesystem commands keep staged files on disk and verify content before reversing operations.

The schema map in `Authoring.cpp` mirrors asset-path fields in the runtime decoders. Update it and the resource tests whenever a loader gains another file field. It covers game lists, media and export icons, room and interface layers, objects, placements, maps and scripts, actor rigs and animation resources, items, sheet pages, sprite frames, rig sprites and keyframe sprite values. An actor mapping's clip is a path only for a rigged actor. Compiled programs, sprite and animation names, text, arbitrary script strings and unknown extension fields are outside automatic repair. Both the saved and current buffer contribute to dependency warnings.

## Safety and limits

The index skips generated suffixes, build and export folders, editor storage, Git metadata, symbolic links, Windows reparse points and special files. Keep generated output in separate folders. Arbitrary custom output directories with ordinary source filenames can be indistinguishable from authored data. Do not edit through directory aliases or change mount points during an operation. Use a local filesystem supporting exclusive same-volume renames. No project lock protects against a second writer racing the final check.

The watcher observes indexed directories and coalesces events. Focus, polling and explicit refresh reconcile the inventory even if a notification is lost. Ordinary polling reuses unchanged size and timestamp information. Full checks also compare content fingerprints. A fingerprint is a matching hint, not proof of identity. Scanning large trees and validating large documents can take time. Editing is limited to 8 MiB of UTF-8 per JSON or script document. JSON also has limits of 128 nesting levels and 200,000 fields. Import and duplication read one file at a time with a 256 MiB per-file limit. Media checks inspect headers and do not guarantee successful full decoding.

A single document save uses a verified temporary file and atomic publication. A filesystem transaction uses an ordered sequence of exclusive renames with staged replacements and originals under `.schuimm/undo-…` in the asset root. Exclude `.schuimm/` directories from version control. A multi-file operation can be visible in progress. Failure reverses the completed steps if their contents still match. No persistent undo stack is loaded on startup.

If opening reports an interrupted operation, stop other writers and copy the project **including the hidden undo folder** to a safe location first. Inspect `pending.json` for the ordered source and destination pairs. Compare the remaining numbered files and authored paths with your backup or Git. Recover missing originals to separate paths before deciding which versions to restore. Move the interrupted undo folder aside only after checking the restored project. Reopen and validate. Recovery is deliberately manual when the final state is uncertain.

### Shared media and references

Use [Design](VisualAuthoring.md#inspect-media) to manage declarations in the game tab. Open references in the affected tabs, review the edits and use Save All. A rename can update multiple buffers as a single undo step. Discarding a participant closes its grouped history. Removing a declaration leaves the file and other declarations intact. A reusable definition open for editing can appear in the project tree before registration or placement. Check its usage in File Explorer.

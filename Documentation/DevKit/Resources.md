# Resource and document management

## Find and inspect

Use the [required filename suffix](../Architecture/ResourceFormats.md#authored-filenames) for each resource family. A file such as `Hall.json` can be inspected as JSON. Only a file named with the room suffix, such as `Hall.room.json`, can be registered as a room.

Open the project's `.schuimm-project.json` file. In **Project Explorer**, choose **Logical** to group authored resources by type or **Physical** to navigate the asset directory. Filter by path or resource ID. Both use the same in-memory index. Double-click a JSON file to open its document. Double-click a named font, cursor or audio declaration to jump to the entry inside its game definition. For media and scripts, use **Open Externally**. **Show Containing Folder** opens the platform file manager.

The **Properties** pane shows the selected asset's size, PNG dimensions when available, outgoing paths and known users. **Registered** identifies direct game declarations of rooms, items, interfaces or global scripts. **Unused** means unreachable from the configured game through the paths currently understood by the editor. A script or invalid file may still need that resource. Check those uses before deleting anything.

**Problems** reports parser, resource decoder, reference and external-file errors. Double-click a line to open the resource. When the parser supplies a location, the editor goes to that line and column. For validation errors the editor matches the decoder path to a JSON pointer. For example, `objects[2].position` selects `/objects/2/position`. If a required field is absent, navigation selects the closest existing container when available. Use **Resources → Refresh and Validate** after external work. Compilation remains the final check for scripts, full resource relationships and media content.

## Edit and save

Use the selector on a document tab to switch between **Properties** and **JSON**. Double-click an entry in the property tree or use **Edit**. File references offer a searchable chooser and also accept a relative path. **Add** appends an array value or prompts for an object key and an initial value. **Remove** omits an entry. **Set null** leaves an explicit null. **Up** and **Down** move entries within a collection. These operations do not insert absent defaults.

The tree supports all nine JSON resource families. It uses shared numeric, text, boolean, coordinate, rectangle, colour, choice and file-reference controls. Complex properties such as polygons, animation mappings and keyframes can be edited by expanding the tree or editing their JSON value. This release has no visual composition or timeline tools. Adding new schema fields can require entering the property name and a JSON value. Refer to the [engine resource documentation](../Architecture/ResourceFormats.md).

JSON mode provides syntax colours, line numbers, automatic indentation, Find, Replace All and Go to Line. Malformed input, including a duplicate key, remains editable as entered. A parser error or incompatible resource version blocks structured editing. A semantic error allows repairs to the parts the editor can interpret. Switching views does not save, format or create an undo step.

An asterisk means the buffer differs from the saved text. An exclamation mark indicates a diagnostic, missing file or conflict. Use **Save** or **Save All** to publish edits. You may explicitly save unfinished text. Unchanged files are left untouched. Save All reports individual failures and keeps unsuccessful buffers open. Saving retains undo history. Undoing a saved edit makes the document modified again.

Close Document uses the platform's usual close shortcut. Close Other Documents and Close All Documents apply to resource tabs. Close Project is separate. When closing, choose Save, Discard or Cancel. A replacement project is loaded and indexed before the existing documents are asked to close.

## Organise assets

Select a file or folder and use the Resources menu or the explorer context menu. Paths are relative to the asset root with `/` separators. See [portable names](Projects.md#portable-names-for-new-files).

* **New Resource** asks for a resource family, path and applicable script identifier. Review the initial JSON. Some templates deliberately need further work, such as selecting artwork. Rooms, interfaces, items and global scripts can be registered as part of creation.
* **Register in Game** and **Unregister from Game** edit the configured game definition. Unregistering leaves the file in place. Fonts, audio and cursors are declarations in the game document.
* **Import Files** copies selected files, including PNG, WAV, Ogg Vorbis, TTF, TTC, OTF, SCHUIMM scripts and authored resource formats. Drop files onto the explorer or use **Import Folder** to preserve a directory hierarchy. Choose the destination. For a collision rename the incoming entry, skip or cancel. Folder import skips protected names and rejects unsupported children. Dependencies are not fetched. Check Problems afterward.
* **Duplicate** creates a separate file and leaves shared dependencies alone. Provide a different identifier where required. The copy starts unregistered.
* **Rename** and **Move** change paths without changing script names or IDs. In Physical view you can drag into a folder. Review the list of affected files. A directory move matches complete path components.
* **Delete** removes the selected file or subtree, leaving dependents intact. Broken references can be repaired later. Undo before closing the session if necessary.

These are explicit filesystem operations. They can write registration and reference changes immediately. Save affected dirty documents or cancel. Unrelated unsaved buffers remain in memory. An invalid document can block a move when its references cannot be determined safely. The descriptor, asset root and configured game file are protected against ordinary moves and deletion.

## External tools and recovery

A clean tab reloads a changed file. A dirty tab keeps the editor buffer and reports a conflict. Use **Resolve Active Document** to reload, keep the current buffer pending an explicit save, or save a separate copy to a new path. A missing file stays open. Locate the file or save a separate copy before discarding it. Restore a missing game file and refresh. Reopen after a descriptor or root replacement.

Use **Repair External Move** to review the old path, enter or check the proposed replacement and inspect known users. Suggestions can come from paired watcher events, native identity or matching content. They are never applied automatically. If ambiguous, supply the replacement manually. Cancel to leave the issue unresolved. Confirming the location reconnects open tabs. If a moved file was also edited externally, a clean tab reloads. A modified tab keeps your changes and reports a conflict. Use **Resolve Active Document**, then return to **Repair External Move**. Updating references requires separate confirmation and leaves unresolved conflicts untouched. Undoing it leaves the external filesystem move intact.

While a project is open the DevKit periodically checkpoints unsaved buffers in the application data directory under `org.schuimm.devkit/Recovery`. On reopening choose Recover, Discard or Later. **Review Recovery Copies** shows deferred records even for open tabs. A preview helps identify the copy. Choosing Later leaves it in place. New edits get a separate checkpoint. Recovering into an open tab requires confirmation and leaves any displaced unsaved buffer available in the recovery list. Discard removes only the selected copy. Saving or closing the active document leaves deferred copies intact. A failed checkpoint is reported by path and remaining documents still get their own attempts. A recovery restores an editing buffer. If the file changed or disappeared, resolve the conflict before publishing. Checkpoints are local to the descriptor path and are not project assets. Work since the last checkpoint can still be lost in a crash.

## Editor Core contract

`editor::Session` is GUI independent. It owns the indexed inventory, open documents, diagnostics, relocation suggestions and project-wide command history. Paths are exact asset-relative spellings. `fs::fileStamp` provides local identity and change hints. A different spelling resolving to the same file reuses the indexed path. Multiple hard links are protected against document editing. ASCII case mismatches are diagnosed even on case-insensitive hosts. Unicode normalisation and locale-specific case equivalence are filesystem dependent.

For a new editor, request `Session::open` and retain its shared document. Read `Document::text` and `model`. Use `Session::property` for individual field operations and `Session::edit` for a complete source edit. Group an interaction by committing its final change once. The engine's strict decoder accepts or rejects JSON before source tokens are located. The field table contains offsets into the current UTF-8 source only. Discard old offsets after each edit. Structured edits splice intended ranges and preserve untouched text, including unknown fields and number spelling. Runtime objects are temporary validation results. They are never serialised back as authored data.

The controller observes session revisions, refreshes views after commands and debounces validation while typing. Scintilla's independent undo collection is off. History groups nearby typing and stores at most 128 commands with an approximate 32 MiB text budget. Closing a document or accepting an external reload invalidates its text history. Filesystem commands keep staged files on disk and verify content before reversing operations.

The schema map in `Authoring.cpp` mirrors asset-path fields in the runtime decoders. Update it and the resource tests whenever a loader gains another file field. It covers game lists, media and export icons, room and interface layers, objects, placements, maps and scripts, actor rigs and animation resources, items, sheet pages, sprite frames, rig sprites and keyframe sprite values. An actor mapping's clip is a path only for a rigged actor. Compiled programs, sprite and animation names, text, arbitrary script strings and unknown extension fields are outside automatic repair. Both the saved and current buffer contribute to dependency warnings.

## Safety and limits

The index skips generated suffixes, build and export folders, editor storage, Git metadata, symbolic links, Windows reparse points and special files. Keep generated output in separate folders. Arbitrary custom output directories with ordinary source filenames can be indistinguishable from authored data. Do not edit through directory aliases or change mount points during an operation. Use a local filesystem supporting exclusive same-volume renames. No project lock protects against a second writer racing the final check.

The watcher observes indexed directories and coalesces events. Focus, polling and explicit refresh reconcile the inventory even if a notification is lost. Ordinary polling reuses unchanged size and timestamp information. Full checks also compare content fingerprints. A fingerprint is a matching hint, not proof of identity. Scanning large trees and validating large documents can take time. Editing is limited to 8 MiB of UTF-8 per JSON document, 128 nesting levels and 200,000 fields. Import and duplication read one file at a time with a 256 MiB per-file limit. Media checks inspect headers and do not guarantee successful full decoding.

A single document save uses a verified temporary file and atomic publication. A filesystem transaction uses an ordered sequence of exclusive renames with staged replacements and originals under `.schuimm/undo-…` in the asset root. Exclude `.schuimm/` directories from version control. A multi-file operation can be visible in progress. Failure reverses the completed steps if their contents still match. No persistent undo stack is loaded on startup.

If opening reports an interrupted operation, stop other writers and copy the project **including the hidden undo folder** to a safe location first. Inspect `pending.json` for the ordered source and destination pairs. Compare the remaining numbered files and authored paths with your backup or Git. Recover missing originals to separate paths before deciding which versions to restore. Move the interrupted undo folder aside only after checking the restored project. Reopen and validate. Recovery is deliberately manual when the final state is uncertain.

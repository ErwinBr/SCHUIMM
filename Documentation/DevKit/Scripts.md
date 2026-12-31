# Editing SCHUIMM Script

Open a [project](Projects.md) and double-click a `.sch` file in Project Explorer.
A bare game starts with `Scripts/Game.sch`. In ActorDemo, try opening a room and
pressing **F12** to follow its script reference. From a script, **Open Related
Script or Resource** shows known users. Choose a destination when several match.
These links come from resource fields. A filename in a string or comment creates no link.

Use **New Resource** to create a blank script. Choose a path ending in `.sch`.
Register it as a global script if the game should load it globally. For a behaviour
script, set the corresponding reference in its owning resource.

## Reading and writing code

Select a declaration in the outline to jump to its name. Functions, global variables,
enumerations and room, actor, item, interface and object declarations appear as the
lexer recognises them. Members, behaviour variables and handlers appear under their
owners. Moving the caret updates the selection. Click a folding arrow to hide or
reveal an indented block. The caret display gives the current line and column.
Matching brackets are highlighted near the caret.

The editor distinguishes keywords, declarations, types, native names, literals,
operators, strings and comments. Colours follow the workspace appearance.
In Preferences, change the code font size, tab width, line numbers, whitespace,
current-line highlighting, wrapping or script folding. These are local settings.
Changing the tab width changes how a tab looks on screen and leaves the file intact.

Use **tabs** for each indentation level. Enter carries forward leading tabs and adds
a level after a block header. Tab and Shift+Tab indent and unindent selected lines.
Pasted source retains its whitespace. Turn on whitespace display to spot leading
spaces. The editor keeps existing line endings and does not format on save.

| Action | Shortcut |
| --- | --- |
| Cut, copy, paste, select all | Ctrl+X, Ctrl+C, Ctrl+V, Ctrl+A |
| Undo, redo | Ctrl+Z, Ctrl+Shift+Z |
| Find, next, previous | Ctrl+F, F3, Shift+F3 |
| Replace one, replace all in this document | Ctrl+Alt+F, Ctrl+Alt+R |
| Go to line | Ctrl+G |
| Indent, unindent | Ctrl+], Ctrl+[ |
| Complete Script Name | Ctrl+Space |
| Native Signature | Ctrl+Shift+Space |
| Find in Files | Ctrl+Shift+F |
| Open Related Script or Resource | F12 |
| Save, Save All | Ctrl+S, Ctrl+Shift+S |

On macOS use Command for Ctrl and Option for Alt, except that completion and
signatures use Control. If the desktop reserves a shortcut, use the Edit menu.

Type `change_ro` and request completion. Select `change_room` and accept, or press
Escape to cancel. Suggestions include keywords, types, native names and declarations
from this script. Type an opening parenthesis after a native function or request its
signature to see the available overloads. The core and adventure interfaces supply
parameter types and return types. Parameter names are unavailable. Suggestions use
spelling and can include names outside the current scope.

## Searching and following problems

Find wraps within the document and matches case. Replace acts on the matching
selection or next occurrence. Replace All changes only the active document.

**Find in Files** searches for literal, single-line text in indexed JSON and script
files. Open tabs contribute unsaved text. Closed files contribute their indexed
saved text. Refresh after external changes. Generated output, recovery and undo
storage and binary media stay outside the search. Case-insensitive matching folds
ASCII letters. Other characters match exactly. Whole words treat letters, digits,
underscores and non-ASCII characters as word characters. Cancel between files to
keep partial results. The list stops at 2,000 matches. Activate a row to select its
match. Repeat a search if the source has changed.

Double-click a **Problems** entry to open its file. A current, valid source location
takes you to the reported text. Errors and warnings are marked in the editor.
Editing invalidates stale marks. The outline, highlighting and lexical diagnostics
refresh after a pause. Incomplete code can give a partial outline. You can still
edit, save, undo and recover it.

The shared lexer catches problems such as malformed tokens. It cannot establish
whether a call is well typed or a game compiles. The [compiler](../Scripting/Compiler.md)
is authoritative. [Build and Run](Playtesting.md) saves the open changes and invokes the full
compiler. Check the build number in Problems when reviewing errors. Live analysis covers scripts up to 256 KiB and reports up to 100 lexical
issues per script. Larger files remain editable within the 8 MiB UTF-8 document limit.

## Keeping work safe

Script and JSON tabs share Save All, undo history and recovery. Saving an unchanged
script leaves the file alone. Use **Rename** or **Move** and review the proposed
reference repairs. An open script moves with its unsaved buffer. The saved file
keeps its saved contents until you save the script. Save any modified referring
resources before approving their rewrite.

**Open Externally** opens the disk version. A clean tab reloads external changes.
For a modified tab, use **Resolve Active Document**. To keep both versions, save
a separate copy to a fresh path before reloading. Keeping the buffer lets you
review it before explicitly overwriting the disk file. After an external rename
and edit, confirm the location in **Repair External Move**, resolve the conflict,
then return to review the reference updates.

After an interruption choose Recover to reopen a checkpoint as unsaved text.
Later preserves it for **Review Recovery Copies**, even when the script is open.
New checkpoints are separate. Changes since the last checkpoint can still be lost.
See [resource operations and recovery](Resources.md) for missing files, deferred
copies and the limits of filesystem transactions.

## Navigate from Design

Choose **Open Script** to open an associated file. **Behaviour** locates the top-level declaration for a room, interface, named object, actor or item. Select the resource itself for its own behaviour, or a named room or interface object for its object declaration. Creating a declaration always requires an explicit request.

If the resource has no script, choose an existing script or enter a new project-relative `.sch` path in an existing folder. An existing file at a new path is protected. If the behaviour is missing, supply your own first function name. The editor appends a parsed declaration with a return statement. No gameplay events are chosen for you. Cancel to leave the source alone. Undo groups the reference and script edit or file creation. Save All persists the changed buffers. Script strings and identifiers affected by asset or animation renames remain for you to review with Find in Files.

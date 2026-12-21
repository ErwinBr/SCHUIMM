# SCHUIMM DevKit

The native DevKit provides project setup, [resource and document management](Resources.md), [script editing](Scripts.md), a dockable workspace and an embedded rendering example. See [Building](Building.md), [Projects](Projects.md), [Design System](DesignSystem.md), [Controls](UIComponents.md), [Embedded Rendering](EmbeddedRendering.md) and [Testing](Testing.md).

## Ownership

* The wx application owns windows, menus and the event loop. ResourceDesk connects the two explorer views, tabbed editors, Properties and Problems to an Editor Core session. The frame manages project changes and workspace preferences.
* `Source/Editor` builds `Schuimm::Editor` with the DevKit or the headless tests. It uses SCHUIMM filesystem operations, `AssetPath`, the strict JSON decoder and `decodeGameResource`. No wx types, graphics device, compiler or running game are required. The UI converts strings at its boundary and handles `Result` and `Status`.
* The frame prepares a candidate session before asking to close open tabs. A failed candidate leaves the current session intact. On close the controller stops monitoring and releases views before disposing of the session.
* The DevKit links the OpenGL device directly. Only the test fixture links the game launcher. The runtime, compiler, standalone player and exported games have no dependency on the DevKit.

## Source documents

`DocumentPage` hosts wxStyledTextCtrl for JSON and script source. `SourceView.cpp`
maps editor events to Session commands and projects byte ranges onto the control.
The shared document owns the UTF-8 buffer, baseline and history through the session.
Script documents bypass the JSON decoder. Only open scripts need cached presentation data.

`Source/Editor/Script.cpp` uses `Schuimm::ScriptLexer` for tokens and indentation.
A tolerant walk over the tokens derives outline and fold levels. The UI debounces
updates and the session reuses analysis for unchanged content. Completion and
signature help read the keyword table and the core and adventure interface
declarations once. No game session, VM initialisation or compiler invocation is needed.

Problems carry a severity, origin, asset path and message. JSON pointers identify
resource fields. Source locations use one-based lines and UTF-8 byte columns with
a byte length for the selection. These can differ from displayed columns after
tabs or multibyte characters. Search matches and diagnostics carry a content
fingerprint to reject stale locations. `Session::setCompilerProblems(build, reports)`
replaces the compiler batch and leaves other origins intact. Use increasing build
numbers within a session. A late batch from an older build is ignored.

Reports can identify JSON properties, script ranges, media, missing assets or
the project as a whole (empty path). File navigation requires an exact match
in the project index or open documents. A compiler location needs the fingerprint
of the actual input to select text or mark a range. Reports without it remain
visible as build results. The editor never fills in a revision from a newer buffer.
Tests use synthetic reports until Part IV.

Search walks the inventory on the
calling thread and checks cancellation between files.

## Local state

`fs::userDataDirectory()` supplies the base directory for `org.schuimm.devkit/Preferences.json`. This is Local AppData on Windows, Application Support on macOS and XDG data home (default `$HOME/.local/share`) on Linux. Keep these paths outside project files and save games.

Preference version 1 stores normal window bounds (screen position and DIP dimensions), maximisation, appearance, optional source editor settings, up to ten recent paths and a separate version 1 wxAUI perspective. The latter is local to this application. A length limit, checksum for accidental corruption, pane names and a central notebook check protect restoration. A missing or unreadable file or unknown preference version starts with defaults. A damaged perspective alone need not discard the other settings. Window and floating pane bounds are constrained to available work areas. Clear recent history from Preferences. Use **View → Restore Default Layout** to reset the panes. For a full reset, move the preferences file aside with the app closed.

## Decisions for later parts

Future visual editors should follow the [Editor Core contract](Resources.md#editor-core-contract). The current text, saved baseline, schema references and undo commands belong to the session. Recreate views from that state.

Build, Run and Export will save changes first. A separate `schuimmc` process will provide structured diagnostics and progress. Playtesting will use an external player and isolated configuration and saves. Future lifecycle checks must run before replacing or closing a project.

A future GUI-independent Export Manager will select platform exporters and compatible bundled runtimes for Windows x86-64, macOS Intel and ARM64, and Linux x86-64. Desktop exports will be release directories assembled on any host without a toolchain or extra runtime downloads. Keep platform output formats open for other targets. These workflows are outside Part III.

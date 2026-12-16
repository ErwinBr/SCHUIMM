# SCHUIMM DevKit

Part I provides project setup, a dockable workspace and an embedded rendering example. Start with [Building](Building.md) and [Projects](Projects.md). See the [design system](DesignSystem.md), [controls](UIComponents.md), [rendering contract](EmbeddedRendering.md) and [verification checklist](Testing.md) when working on the application.

## Ownership

* `Applications/DevKit` owns the single wx event loop. The frame owns the workspace, preferences and wxAUI manager. wx owns child windows. The central notebook stays docked. The Project Explorer currently shows the asset folder and game path. Properties shows the resolved root. Output and Problems report opening and definition errors.
* `Source/Editor` builds `Schuimm::Editor` with the DevKit or the headless tests. It uses SCHUIMM filesystem operations, `AssetPath`, the strict JSON decoder and `decodeGameResource`. No wx types, graphics device, compiler or running game are required. The UI converts strings at its boundary and handles `Result` and `Status`.
* A candidate is loaded before `Workspace::replace` changes the active project. Cancellation and errors leave it intact. Closing the project releases the preview and clears the overview. Normal shutdown saves preferences once, closes the project and detaches the pane manager. No document is editable yet.
* The DevKit links the OpenGL device directly. Only the test fixture links the game launcher. The runtime, compiler, standalone player and exported games have no dependency on the DevKit.

## Local state

`fs::userDataDirectory()` supplies the base directory for `org.schuimm.devkit/Preferences.json`. This is Local AppData on Windows, Application Support on macOS and XDG data home (default `$HOME/.local/share`) on Linux. Keep these paths outside project files and save games.

Preference version 1 stores normal window bounds (screen position and DIP dimensions), maximisation, appearance, up to ten recent paths and a separate version 1 wxAUI perspective. The latter is local to this application. A length limit, checksum for accidental corruption, pane names and a central notebook check protect restoration. A missing or unreadable file or unknown preference version starts with defaults. A damaged perspective alone need not discard the other settings. Window and floating pane bounds are constrained to available work areas. Clear recent history from Preferences. Use **View → Restore Default Layout** to reset the panes. For a full reset, move the preferences file aside with the app closed.

## Decisions for later parts

Authored files remain authoritative. Part II will present physical and logical views over a reconstructible index. Each resource will have one mutable document, distinct from immutable runtime data. JSON and structured views will share modification state and undo history. Invalid text remains editable. Switching to structured editing requires a usable parse and structure. Explicit saves will use atomic replacement, with separate automatic recovery copies. Managed moves and renames will update references in multi-resource transactions. External changes require monitoring, conflict handling and confirmation before reference repairs.

Build, Run and Export will save changes first. A separate `schuimmc` process will provide structured diagnostics and progress. Playtesting will use an external player and isolated configuration and saves. Future lifecycle checks must run before replacing or closing a project.

A future GUI-independent Export Manager will select platform exporters and compatible bundled runtimes for Windows x86-64, macOS Intel and ARM64, and Linux x86-64. Desktop exports will be release directories assembled on any host without a toolchain or extra runtime downloads. Keep platform output formats open for other targets. These workflows are outside Part I.

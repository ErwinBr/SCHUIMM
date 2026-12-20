# SCHUIMM DevKit

The native DevKit provides project setup, [resource and document management](Resources.md), a dockable workspace and an embedded rendering example. See [Building](Building.md), [Projects](Projects.md), [Design System](DesignSystem.md), [Controls](UIComponents.md), [Embedded Rendering](EmbeddedRendering.md) and [Testing](Testing.md).

## Ownership

* The wx application owns windows, menus and the event loop. ResourceDesk connects the two explorer views, tabbed editors, Properties and Problems to an Editor Core session. The frame manages project changes and workspace preferences.
* `Source/Editor` builds `Schuimm::Editor` with the DevKit or the headless tests. It uses SCHUIMM filesystem operations, `AssetPath`, the strict JSON decoder and `decodeGameResource`. No wx types, graphics device, compiler or running game are required. The UI converts strings at its boundary and handles `Result` and `Status`.
* The frame prepares a candidate session before asking to close open tabs. A failed candidate leaves the current session intact. On close the controller stops monitoring and releases views before disposing of the session.
* The DevKit links the OpenGL device directly. Only the test fixture links the game launcher. The runtime, compiler, standalone player and exported games have no dependency on the DevKit.

## Local state

`fs::userDataDirectory()` supplies the base directory for `org.schuimm.devkit/Preferences.json`. This is Local AppData on Windows, Application Support on macOS and XDG data home (default `$HOME/.local/share`) on Linux. Keep these paths outside project files and save games.

Preference version 1 stores normal window bounds (screen position and DIP dimensions), maximisation, appearance, up to ten recent paths and a separate version 1 wxAUI perspective. The latter is local to this application. A length limit, checksum for accidental corruption, pane names and a central notebook check protect restoration. A missing or unreadable file or unknown preference version starts with defaults. A damaged perspective alone need not discard the other settings. Window and floating pane bounds are constrained to available work areas. Clear recent history from Preferences. Use **View → Restore Default Layout** to reset the panes. For a full reset, move the preferences file aside with the app closed.

## Decisions for later parts

Future visual editors should follow the [Editor Core contract](Resources.md#editor-core-contract). The current text, saved baseline, schema references and undo commands belong to the session. Recreate views from that state.

Build, Run and Export will save changes first. A separate `schuimmc` process will provide structured diagnostics and progress. Playtesting will use an external player and isolated configuration and saves. Future lifecycle checks must run before replacing or closing a project.

A future GUI-independent Export Manager will select platform exporters and compatible bundled runtimes for Windows x86-64, macOS Intel and ARM64, and Linux x86-64. Desktop exports will be release directories assembled on any host without a toolchain or extra runtime downloads. Keep platform output formats open for other targets. These workflows are outside Part II.

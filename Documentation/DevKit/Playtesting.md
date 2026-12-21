# Build and playtest a game

Open a [project](Projects.md), edit the game, rooms or [scripts](Scripts.md) and
choose **Build → Build and Run**. A new bare project is ready for this operation.
Its empty starting room has no artwork or controls. Close the game window or use
**Stop Game** to return to editing. For an example with content, open
`Applications/ActorDemo/ActorDemo.schuimm-project.json`.

## Commands

| Build menu | Effect |
| --- | --- |
| Build Game (F7) | Save changes, compile the complete game and publish its archive. |
| Rebuild Game | Save changes and discard the conversion cache and generated resource directory before compiling again. The previous archive stays in place until publication. |
| Cancel Build | Cancel compilation or verification. A cancelled operation can never start a game. |
| Build and Run (F5) | Perform the same incremental build as F7, verify its archive and launch the development player. |
| Stop Game (Shift+F5) | Request shutdown of this playtest. |
| Open Playtesting Data | Open the development saves, configuration and logs for this project. |
| Clean Build Output | After confirmation, remove this project's generated cache, runtime directory and game archive. |
| Follow Output, Clear Output | Resume or pause following new messages, or empty the displayed log. |

The toolbar uses the same commands. **Refresh and Validate** is now Ctrl+Shift+V
(Command+Shift+V on macOS). Use the Build menu if the desktop reserves a key.

**Build, Rebuild and Build and Run save all modified documents automatically.**
This includes unfinished JSON and scripts. Undo remains available. Resolve missing
documents or external conflicts first. A save error prevents compilation. As with
Save All, successful saves can precede a failure in a different file.
Use [Resolve Active Document](Resources.md) to review both versions before retrying.

Read **Output** for the current phase, converted and reused assets, statistics,
compiler duration and result. **Problems** keeps local validation and compiler
reports distinct. Double-click an entry to select a resource or visit a source
location. A build may fail without a source position. Check Output for launch
errors and the player's log. The message history is bounded. Select text or turn
off Follow Output to inspect earlier lines. Build commands reveal the existing
docked panes.

While compiling, inspect tabs, scroll and navigate diagnostics. Editing and
resource mutations resume after verification. During play the game uses the
published archive. Further edits take effect on the next build. Stop the player
before building or cleaning again. Closing or replacing a project, including
quitting the editor, offers to stop the active operation first. Declining keeps
the project open.

## Where the files live

The [local application data directory](Architecture.md#local-state) contains
these separate project trees. The key is the decimal FNV-1a 64 fingerprint of
the resolved descriptor path. A Project file in each tree records the descriptor
for an ownership check. Moving the descriptor changes the key. Two descriptors
with the same game identifier have distinct development data.

```text
org.schuimm.devkit/
  Builds/<key>.lock
  Builds/<key>/
    Project
    Inputs.json
    CompiledAssets/
      Objects/
      Records/
      Output/
    Game.schuimm
  Playtesting/<key>/
    Project
    Saves/
    Configuration/
    Logs/Launcher.log
```

This layout keeps generated files outside the ordinary project and source
control even when the descriptor directory is the asset root. Reserve the cache
tree for the compiler. Cleaning removes Inputs.json, keeps the owner file and lock and leaves all
playtesting data intact. The game archive is the normal SCHUIMM format.
A build does not change resource references to point into this directory.

The development launcher uses a generic window identity, the project's game
definition and its explicit archive. It passes the development save directory
to the existing game session and opens the development log before creating the
platform. Configuration is reserved for future player settings. Development
saves persist between runs and remain subject to the runtime's compatibility
checks. A branded [release player](../Architecture/Releasing.md) uses the game's
own identity and ordinary storage. Release packaging and platform export from
the DevKit are planned for Part V.

## Failure and recovery

* If a host tool is absent, restore the matching [Tools directory](Building.md).
  The editor never searches PATH or chooses another game archive.
* If a dependency is missing or excluded, check the exact name and case.
  Place the original file under the asset root outside reserved directories
  such as Build and Cache. Replace links with regular files and update the
  resource reference.
* If an input changes externally, refresh, resolve conflicts and build again.
  A report marked out of date can still locate unchanged text. It no longer
  describes the whole current game.
* The compiler can reuse intact cache entries after cancellation. Its existing
  publication code recovers interrupted directory swaps on the next open.
  A late cancellation can leave a newly published archive on disk. It still
  prevents automatic launch. Rebuild if cache trouble persists.
* If another DevKit instance owns this output, finish its build or playtest
  first. If an ownership check fails, inspect the reported directory. Do not
  remove an unfamiliar folder to bypass the check.
* Player startup requires desktop OpenGL. Missing audio devices allow silent
  play. The game can quit normally, fail during startup or stop unexpectedly.
  Output stays available after exit. A forced stop can interrupt gameplay
  before the next save.


# Releasing a game

Designers can use [Build → Export Game](../DevKit/Export.md) in a complete DevKit to create releases for all four targets. The CMake workflow below is for engine developers building a native launcher with a linked identity. Both use the same archive, identity rules, icon generation and GamePlayer. The reusable player reads its identity from the compiled record.

A SCHUIMM game ships as a **launcher** with the game's name and icon, and beside it the **game
file** (`<Game>.schuimm`, the [game archive](ResourceFormats.md#game-archive)). The launcher is the
engine's game player (`Applications/GamePlayer`): it runs any compiled game, with the game's
controls, menus and saves, and no debugging tools. A player starts it from the desktop, without
arguments. Milestone 5, Phase 4 ([GameBuildRoadmap.md](GameBuildRoadmap.md#phase-4-export-a-branded-launcher)).

## Export settings

The game definition names what the release is called (`"export"`;
[ResourceFormats.md](ResourceFormats.md#the-game-resource)):

```json
"export": {
  "name": "Actor Demo",
  "identifier": "org.example.actordemo",
  "icon": "Export/Icon.png",
  "file": "ActorDemo"
}
```

- `name` is what the player sees: the window title, the name in the Finder, the Dock, Explorer's
  file properties and the desktop's application menu.
- `identifier` tells the system the application apart from others: the macOS bundle identifier,
  the X11 window class and the desktop entry's file name, and the folder of the launcher's log.
- `icon` is one square PNG of at least 256 × 256 pixels; 1024 × 1024 looks sharp everywhere. The
  build makes every size each platform asks for from it.
- `file` names the files: `ActorDemo.exe`, `ActorDemo.app`, `ActorDemo.schuimm`.

Changing these settings is an edit of the game definition: saves of the earlier build no
longer load ([ResourceFormats.md](ResourceFormats.md#the-game-resource)). The saves themselves
are kept by game id, so renaming the application does not move them.

## Exporting

In the game's CMake project:

```cmake
schuimm_export_game(TARGET MyGameExport ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/Assets" GAME MyGame.game.json)
```

Building `MyGameExport` (for example `cmake --build --preset macos-clang-release --target
MyGameExport`) compiles the game, writes the icons and the launcher, and puts the release in
`<build>/Export/MyGameExport/<config>/`. ActorDemo is exported this way as `ActorDemoExport`.

| Platform | Release folder |
|---|---|
| Windows | `MyGame.exe` (the icon and version information; no console window) and `MyGame.schuimm` |
| macOS | `MyGame.app`: `Contents/Resources` holds `MyGame.schuimm` and `MyGame.icns`; the Info.plist has the name, identifier, icon, version and minimum macOS version (10.13) |
| Linux | `MyGame`, `MyGame.schuimm`, `icons/hicolor/<n>x<n>/apps/<identifier>.png`, `<identifier>.desktop.in` and `install-desktop-entry.sh` |

The folder is the release: zip it, or put it in an installer or disk image. It runs from
wherever it is copied; the launcher finds the game file beside itself (inside the bundle on
macOS), never in the working directory.

On Linux, `./install-desktop-entry.sh` adds the game to the desktop's application menu for the
current user (`~/.local/share/applications/<identifier>.desktop` and the icons). A desktop entry
names its program by an absolute path, so run the script again after moving the folder;
`--uninstall` removes the entry and the icons.

### What the build rewrites

- The **game file** is written only when its bytes change. A content edit (a script, a room, an
  image) rewrites `MyGame.schuimm` and nothing else.
- The **icons** are written only when the icon changes.
- The **launcher** is rebuilt only when the engine or the export settings change. So a
  content-only update replaces the game file and keeps the signed launcher (Windows), or keeps
  the launcher binary inside a bundle that is signed again (macOS).

## When the game cannot start

If the game file is missing, damaged, truncated or of an unsupported version, the launcher does
not open its window. It shows the reason in an error dialog (Windows and macOS; on Linux there is
none without a toolkit), writes it to the console and to its log, and exits with code 1. The log
is `Launcher.log` in the user's data folder, in a folder named by the identifier:

| Platform | Log |
|---|---|
| Windows | `%LOCALAPPDATA%\<identifier>\Launcher.log` |
| macOS | `~/Library/Application Support/<identifier>/Launcher.log` |
| Linux | `$XDG_DATA_HOME/<identifier>/Launcher.log` (`~/.local/share/...`) |

Options for testing and support: `--game FILE` (absolute) runs another game file, `--save-dir DIR`
puts the saves elsewhere, `--no-audio`, `--frames N` quits after N frames, `--no-error-dialog`
reports launch errors on the console and in the log only, `--help`.

## Signing and notarization

The export does not sign anything; the developer's own certificates and tools do, after the
export, in this order.

**Windows.** Sign the launcher after the build, with the version information already in it:

```bat
signtool sign /fd SHA256 /tr http://timestamp.example.com /td SHA256 /f MyCertificate.pfx MyGame.exe
```

The game file is not an executable and is not signed. A content-only update replaces
`MyGame.schuimm` and ships the already signed `MyGame.exe` unchanged.

**macOS.** The bundle is complete after the export: sign it as a whole, with the hardened
runtime, then notarize and staple it:

```bash
codesign --force --options runtime --timestamp --sign "Developer ID Application: Example (TEAMID)" MyGame.app
ditto -c -k --keepParent MyGame.app MyGame.zip
xcrun notarytool submit MyGame.zip --keychain-profile "notary" --wait
xcrun stapler staple MyGame.app
```

The game file lives inside the bundle, so a content-only update changes the bundle: sign,
notarize and staple it again (the launcher binary itself is unchanged). An unsigned bundle runs
on the machine that built it; elsewhere Gatekeeper refuses it until it is signed and notarized.

**Linux.** No signing; distribute the folder as an archive or a package of your own.

# Projects

Choose **File → New Project**, enter a game name, an identifier, an existing parent directory and a virtual resolution, then choose pixel-perfect rendering. The name becomes the new folder and filename stem. The ID uses the engine identifier rules. The existing [game decoder](../Architecture/ResourceFormats.md) checks the resolution (16–8192 per axis) and other game settings.

Select **Empty Game** for a bare project or **Starter Adventure** for an
editable 640 × 360 harbour. Click the pier to move the keeper or click the
lantern to collect it. The startup and mouse scripts, walkable area, actor,
sprite sheet, animation clips and room are ordinary project files. Both
templates are embedded in Editor Core. Starter artwork is generated locally,
with a CC0 notice in Assets/Artwork.txt. Every new project gets independent
files. The game name and ID supply the initial display name, game ID, filename
stem and example application identifier. Review [Export Settings](Export.md)
before distribution.

For an **Empty Game** named `Harbour`, commit the following files.

```text
Harbour/
  Harbour.schuimm-project.json
  .gitignore
  Assets/
    Harbour.game.json
    Rooms/Start.room.json
    Scripts/Game.sch
```

The room matches the virtual resolution. The global script enters it in `start_game()`. There are no actors, media, fonts, interactions, interface, export settings or input conventions. Build output, exports and reserved local editor state are ignored. Add other folders as needed. Folder categories carry no runtime meaning.

## Descriptor version 1

```json
{
  "assets": "Assets",
  "game": "Harbour.game.json",
  "version": 1
}
```

All three fields are required. Unknown and duplicate keys are errors. Paths are UTF-8 with forward slashes and normalised relative components. `assets` resolves from the descriptor directory (use `.` for the same directory). `game` resolves from that asset root. The `.game.json` file owns the game settings and declarations. The compiled `.schuimm` archive is build output. Relocate a project by moving the descriptor and asset tree together.

The asset directory and definition file must exist. Invalid definition content is reported in Problems and remains openable. Opening does not compile, index or validate every referenced resource.

## Existing games

Choose **Project → Associate Existing Game**, select the game definition and confirm its asset root. Review the proposed descriptor path before accepting. Only the descriptor is written.

The included `Applications/ActorDemo/ActorDemo.schuimm-project.json` already points to `Assets` and `ActorDemo.game.json`. Open that file directly with **File → Open Project**. For a different arrangement write a descriptor by hand using the relative paths above.

The new project folder must be absent. Creation reserves each directory exclusively and publishes files without replacement. The descriptor is written last. On failure cleanup only attempts the paths this operation created, in reverse order. A crash or failed cleanup can leave a partial directory. Inspect it before retrying. Association refuses an existing descriptor. Later descriptor updates use the engine's atomic replacement API. See [removable media and recovery](Export.md#removable-media) for exclusive copy publication when native exclusive rename is unavailable.

Open Recent removes missing entries on startup and after an unsuccessful open. A failed replacement leaves the current project open.

## Portable names for new files

Use Editor Core's `validatePortableFilename` for each new directory or file component.
Validate generated names including extensions before creating anything. Project creation
checks the folder, game definition and descriptor. Association checks the new descriptor.
Keep the designer's spelling, Unicode, internal spaces and permitted punctuation intact.

Components must be valid UTF-8 of 1–255 bytes. This byte limit accommodates common Linux
filesystems. The complete path is still subject to the destination filesystem's limits.
Reject dot and dot-dot, separators, control characters, trailing spaces or periods and
the characters `< > : " / \ | ? *`. Follow the [Windows filename rules](https://learn.microsoft.com/en-us/windows/win32/fileio/naming-a-file)
for reserved device names, even with extensions or mixed case. These include CON, PRN,
AUX, NUL, COM1–9 and LPT1–9, including superscript ¹, ² and ³. Also reserve the console
aliases CONIN$ and CONOUT$. A space before the first dot cannot hide a device name.

This policy applies when authoring new names. Opening existing projects, decoding game
resources and resolving runtime AssetPaths retain their existing rules.

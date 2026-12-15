# Game build and distribution roadmap

This roadmap defines the work from incremental JSON compilation to a branded desktop release.
Designers edit the existing JSON resource files. **Compile Game** produces a complete playable
build while reusing compiled outputs for inputs that have stayed the same. The release contains
one portable game file and a branded launcher for each target platform. The game file is separate
from the executable, including when both are shipped inside a macOS application bundle.

Today, [the game build](Adventure.md#the-game-build) validates resources and compiles scripts to
`.schb`. ActorDemo deploys the remaining assets as loose files, and
[`GameSession` builds the content manifest at startup](Snapshots.md#the-content-manifest).

## Phase 1. Compile keyframe clips incrementally

- Add an opt-in compiled asset output to the existing `schuimmc --game` workflow. Start with
  `*.clip.json`. Reuse the JSON loader for validation and source-field diagnostics, and write a
  versioned binary that loads into the existing `KeyframeClip` type. Keep [rig binding](Rigs.md#binding-clips-to-rigs)
  at its current boundary so one compiled clip can serve multiple rigs.
- Keep one compiled output per logical asset in a cache under the build directory. Reuse it when
  the source bytes, resource compiler version, relevant build options and dependency inputs used
  by conversion match. If the binary embeds a rectangle from a sprite sheet, a change to that
  rectangle invalidates the clip. A rig edit can require revalidating the binding while reusing
  the clip binary.
- Keep the loose JSON launch workflow available. Generated readers validate versions and
  structural bounds according to the [format policy](ResourceFormats.md#generated-binary-formats).

**Acceptance.** A repeat build converts zero resources. Editing a keyframe rebuilds only its
clip, and a dependency edit invalidates the affected output. Clean and incremental builds
produce identical binaries for identical inputs. Compare first-load time in a Release build
with ActorDemo and a dense clip, and verify playback, interpolation and event order against
the JSON path.

**Status.** Implemented. `schuimmc --game … --compiled-assets DIR` converts clips into
`DIR/Output/*.clipb` with a record per clip in `DIR/Records`, and ActorDemo runs them with
`-DSCHUIMM_ACTORDEMO_COMPILED_ASSETS=ON` ([Adventure.md](Adventure.md#compiled-resources),
[ResourceFormats.md](ResourceFormats.md#compiled-keyframe-clips)).

Decisions that carry into Phase 2:
- **Output and records.** `Output/` is already a runtime-readable root keyed by logical path,
  and `Records/` holds each output's key and dependencies. Publishing and pruning can build on
  this split.
- **Dependencies.** Spritesheets are fingerprinted by their resolved content and images by their
  header size. Compiled sheets should keep that granularity.
- **Version bumps.** Bump `clipCompilerVersion` when conversion changes, and bump the binary
  format version when the layout changes.
- **The manifest.** It still walks the authored tree and needs the source files. Compiled clips
  only skip the JSON clip decoder. (Phase 2 stage D replaced this with the runtime manifest.)

## Phase 2. Run a fully compiled game from a directory

- Extend compilation to sprite animations, rigs and sprite sheets, followed by actors, rooms,
  interfaces, items and the game definition. Reuse dependency discovery and validation in
  `GameBuild` and `GameManifest`. Stage the bytecode and media with the generated resources.
- Generate a runtime manifest during the build. Include the game ID, room IDs, normalized asset
  paths, resource types and content fingerprints. Use the manifest at startup so the runtime
  can register rooms and obtain save compatibility data without walking and hashing the
  authored asset tree. Preserve the existing source-based fingerprints so repackaging the
  same inputs preserves [save compatibility](Snapshots.md#compatibility).
- Publish a complete output directory from the current manifest after validation succeeds.
  Remove obsolete entries from the published build and retain the previous playable build on
  failure. Keep the existing loose JSON workflow for development.

**Acceptance.** ActorDemo starts, changes rooms and restores a save with only the generated
directory available. Removing an unused asset reference removes its orphaned asset from the
next successful output. A failed build leaves the last successful output playable.

**Status.** In stages, each read by the runtime in compiled mode
([Adventure.md](Adventure.md#compiled-resources)):
- **Stage A** (rooms and interfaces): `*.room.json` and `*.interface.json` compile to typed binary
  records (`*.roomb`, `*.interfaceb`,
  [ResourceFormats.md](ResourceFormats.md#compiled-rooms-and-interfaces)) through the same cache
  as clips.
- **Stage B** (spritesheets, rigs and sprite animations): `*.sprites.json`, `*.rig.json` and
  `*.anim.json` compile to `*.spritesb`, `*.rigb` and `*.animb`
  ([ResourceFormats.md](ResourceFormats.md#compiled-spritesheets-rigs-and-animation-resources)),
  with resolved sprites and the clip's dependency model. The build now loads every animation
  resource a scene, an item or a cursor names, and items and cursors load theirs through the same
  sources.
- **Stage C** (actors, items and the game definition): `*.actor.json`, `*.item.json` and
  `*.game.json` compile to `*.actorb`, `*.itemb` and `*.gameb`
  ([ResourceFormats.md](ResourceFormats.md#compiled-actors-items-and-game-definitions)). Every
  authored resource kind now has a compiled form; the program, fonts, images and audio were still
  read from the asset root until stage E.

- **Stage D** (the runtime manifest): a successful build writes the game's content manifest to
  `<game>.manifestb` ([ResourceFormats.md](ResourceFormats.md#runtime-manifest)): the game id,
  every referenced file with its kind and authored digest, the rooms' ids and paths, and the
  source-based fingerprints, its program entry from the bytecode the build compiled. A compiled
  session reads it instead of walking and hashing the authored tree and registers the rooms from
  it, so a compiled game no longer needs any authored resource; a stale program, a mismatched
  room list or a room whose id changed is refused.

- **Stage E** (staging the program and media): a successful build copies the program (its own
  bytecode) and every media file of the manifest into the output at their logical paths, before
  it writes the manifest; files already there with the manifest's digest are not written again.
  The output is now a complete game: a compiled session reads everything from it, and ActorDemo
  runs from a deployed `CompiledAssets` without `Assets`.

- **Stage F** (publishing): the cache's objects moved to `DIR/Objects`, and only a build that
  succeeds completely publishes `DIR/Output`: exactly the manifest's files (objects, program,
  media) and the manifest, written to `DIR/Output.next` and swapped in by two renames, skipped
  when the output is already identical. Orphans (files the game no longer uses, and anything
  else in the output) are gone from the new output; a failed build publishes nothing; opening the
  cache repairs an interrupted swap. `fs::rename` is new in the file system layer.
- **Review fixes** (after stage F):
  - **Commit point.** The build prepares `Output.next`; schuimmc swaps it in only after `-o` is
    written and verified (`CompiledAssetCache::prepare`, `commit`, `abandon`). Removing
    `Output.old` after a successful swap is recovery work for the next build, not a failure.
  - **Links.** A link or Windows junction at `Output`, `Output.next` or `Output.old` is never
    followed: cleanup removes the link itself, recovery never restores a link, and publishing
    refuses a linked `Output`.
  - **One output plan.** `planGameOutput` (`Adventure/GameOutput.h`) lists every published file
    and fails the build when two would share a path, differ only in case, or need a path to be
    both a file and a folder. The error names the path and both inputs.
  - **Scene animations.** The build resolves every layer's and object's animation mappings with
    `resolveObjectAnimations`, on reused rooms too, so a missing clip fails the build instead of
    room entry.
  - **ActorDemo.** The compiled game is an always-run step (`ActorDemoCompiledAssets`), so files
    missing from the output or the deployed `CompiledAssets` come back without a relink.
  - **Shared limits.** Each collection limit of the compiled records is a public constant that
    the JSON loader checks too (`objects[8].animations: at most 4096 animations are supported`),
    and `RecordWriter` refuses to write past it.

Phase 2 is complete: ActorDemo starts, changes rooms and restores a save from the generated
directory alone (its deployed `CompiledAssets`, without `Assets`); an asset the game stops using
leaves the next output; a failed build leaves the last output playable
(`CompiledAssets_PublishRemovesOrphansAndKeepsTheLastGoodOutput`). The hand play with sound in
compiled mode is still open (ManualTesting.md).

Decisions so far:
- **Typed records, not a generic document.** The higher-level resources are stored as the
  validated, normalized definitions the JSON loaders produce, field by field, so the runtime
  skips the JSON tree, the schema walk and the defaults. Each record type describes its fields
  once, as a template over a shared writer and reader (`Resource/RecordIO.h`); rooms and
  interfaces share the scene codecs (layers, objects, appearance, text, speech, hit areas,
  animation configurations). Authoring diagnostics stay in the JSON path; the reader checks
  counts, lengths, enumerators and ranges as it reads and the cross-field rules after.
- **References stay references.** Records store asset paths and clip names; the runtime resolves
  them through the existing loaders after decoding. Actors, items and cursors follow the same
  rule.
- **One seam.** `room::ResourceSources` replaces the clip-only source. It extends
  `room::ActorLibrarySources` (actors, spritesheets, animation resources, rigs, clips: what an
  `ActorLibrary` loads) with rooms and interfaces, and `adventure::GameResourceSources` extends it
  with the game definition and items.
- **Resolution is shared, not stored.** A compiled actor, item or game definition decodes to the
  same unresolved definition the JSON decoder produces and runs the same resolution: the actor's
  resources and rig binding, the item's sprite size, the game's fonts and cursors. So these
  records have no dependencies besides their source, and a reused actor still fails the build
  when a resource it names changes under it. The items' and game's JSON loaders were split into
  decoding (`decodeItemDefinition`, `decodeGameResource`) and resolution for this.
- **Resolved sprites, stored paths.** Like clips, rigs and animation resources store resolved
  sprites (image, rectangle, pivot), so they load without sheets or image headers; they keep the
  paths of the sheets and images they were made from (`AnimationResource::images` is new) for
  dependencies and the manifest. Derived fields (rig depths and evaluation order, clip lengths
  and frame starts) are rebuilt on reading, not stored.
- **Build checks against other files run on every build**, on reused outputs too (rig binding,
  `verifyRoomAssets`, placements). A room depends only on its source bytes.
- **Shared container.** All compiled formats use the 32-byte header of
  `Resource/CompiledResource.h` with their own magic and version.
- **Names.** The ActorDemo option is now `SCHUIMM_ACTORDEMO_COMPILED_ASSETS`, its flag
  `--json-resources`, and schuimmc prints `compiled resources: N converted, M reused`.
- **The runtime manifest is the content manifest.** It is `GameManifest` written as a record,
  not a second structure: entries gained a kind (the resource type) and the manifest the rooms'
  ids, and the JSON mode builds the same value at startup. It is rebuilt on every successful
  build, which reads each referenced file once to hash it (the program from memory), and is
  written whole; it records authored digests only. The compiled file of an entry follows from
  its path and kind, so publishing (stage F) can list the output from it.
- **Publish whole directories, not files.** The output is rebuilt beside the old one and swapped
  in, rather than updated in place, so it is never a mix of two builds and orphans need no
  bookkeeping: the new output simply lacks them. The cost is copying every file when anything
  changed, which the Phase 3 archive (written whole anyway) makes moot. Objects stay in a cache
  of their own, so a failed build or an interrupted publish never touches what is published.
- **Publish at the caller's success point.** The game build only prepares the new output; the
  tool that runs it commits once its own work (the program file) succeeded too. A failure
  anywhere leaves the previous game.
- **The output plan is checked as a whole.** Destinations come from one list
  (`planGameOutput`), validated before anything is read or written, so a media file can never
  silently replace a compiled resource or the manifest. Case-only differences count as
  collisions, because the game must run from case-insensitive file systems and the archive.
- **One limit per collection.** The authored and compiled formats share each bound. The values
  are the compiled readers' (far above any real game), and the JSON loaders now enforce them.
- **Staging copies, it does not convert.** Media are used as authored (no image or audio
  conversion), compared by the manifest's SHA-256 against what is already in the output, and
  the manifest is written last, so a new manifest always lists files that are present. A
  compiled session uses the output as its only asset root; `GameSessionEnvironment::assets` is
  for the JSON mode.
- **Startup trusts the build, and checks what can go stale cheaply.** Rooms are registered from
  the manifest and loaded when entered; the program is hashed (it is read anyway) and compared
  with the manifest; a room's id is compared when it loads.

**Future script-only assets.** When a script API can use assets that have no authored
placement or reference, declare those assets by stable ID in the game resource, as for
audio and interfaces. For example, a future actor spawning API would select a declared
actor ID. The build treats each declaration as a dependency root, compiles any associated
behaviour script into the game program, and includes the resource and its transitive
dependencies in the content manifest. Check literal IDs at build time and resolve computed IDs
against the same declarations at runtime. The compiled directory and archive both use
the resulting manifest.

## Phase 3. Package one portable game file

- Define a versioned game archive, provisionally `MyGame.schuimm`. Write a deterministic index
  keyed by normalized `AssetPath`, and store entries uncompressed initially so the runtime can
  read them independently. Include the manifest, `.schb`, compiled resources and media.
- Mount the archive through [`AssetLocator`](Resources.md#asset-root-and-path-resolution-assetlocator).
  Preserve logical paths and the byte-reading and metadata operations used by existing loaders.
  Validate the archive version, index and entry bounds when opening the file. Read entries on
  demand.
- Assemble the archive from the current manifest and cached outputs, and publish it when complete.
  Take its entries from `planGameOutput` (the list the output directory is published from), so the
  archive gets the same collision checks.
  A one-clip edit recompiles one clip and produces a complete replacement game file.

**Acceptance.** The same game file runs on Windows, macOS and Linux from an explicit path,
without a loose asset tree. The generated directory and archive return the same save fingerprints.
An unsupported version or truncated archive produces a clear launch error.

**Status.**
- **Format:** the game archive (`Resource/GameArchive.h`,
  [ResourceFormats.md](ResourceFormats.md#game-archive)) has a 64-byte header, the entry data
  uncompressed and back to back, and a sorted index at the end with each entry's offset, size and
  CRC-32.
- **Building it:** `schuimmc --archive FILE` (with `--compiled-assets`) writes it from the files
  `planGameOutput` lists, the same bytes as `DIR/Output`. It is encoded in `prepare()` and
  written atomically by `commit()` after the output swap, only when its bytes changed. A failed
  or abandoned build leaves it.
- **Mounting it:** `AssetLocator::openArchive` validates the header and index when opening and
  reads entries on demand. ActorDemo runs a game file with `--game FILE`, and the ActorDemo build
  writes `<cache>/ActorDemo.schuimm`.
- **Acceptance, checked by tests:**
  - every platform's CLI test produces the same archive bytes;
  - `CompiledAssets_ArchiveSessionMatchesTheDirectory`: equal manifests and save fingerprints;
    saves move both ways between the directory and the file;
  - `GameArchive_RefusesDamagedFiles`: every truncation and an unsupported version fail at open.
- **Decisions:**
  - **Index at the end:** the writer can stream the data first.
  - **CRC-32 per entry, checked on read:** cheap enough for media, and it catches a damaged
    entry without reading the whole file at launch.
  - **No compression yet.**
  - **The archive is not deployed:** branded packaging is Phase 4.

## Phase 4. Export a branded launcher

- Add project export settings for the application name, application identifier, icon and game
  filename. Build a reusable launcher target with the developer's branding and a distinct
  platform package for each operating system.
- Resolve the configured game file relative to the launcher or app bundle, regardless of the
  working directory. Retain an explicit game-file argument for testing.

| Platform | Release layout |
|---|---|
| Windows | Branded `MyGame.exe` with the developer's icon and a sibling `MyGame.schuimm`. Ship both in a ZIP or installer. Set the executable resources before signing. |
| macOS | Branded `MyGame.app` with its icon and `MyGame.schuimm` in `Contents/Resources`. Assemble the application bundle before signing and notarization. |
| Linux | Launcher and sibling game file, with an installed `.desktop` entry and project icon for desktop integration. |

**Acceptance.** A developer can export ActorDemo under a different name with their own icon,
move the release to another folder and launch it from the desktop without arguments. On Windows,
a content-only update can replace the game file while reusing the signed launcher. On macOS,
the release process signs the updated app bundle.

**Status.**
- **Export settings:** `"export"` in the game definition (name, identifier, icon, file) and
  `"resolution"` (the virtual screen a generic player needs), both in the JSON and the compiled
  record (`.gameb` 2.0). Every game build checks the icon: a square PNG of at least 256 pixels.
- **Icons:** `Resource/Image/IconSet.h` scales the one PNG to 16 to 1024 pixels (integer area
  averaging, so the bytes are the same on every platform) and writes `.ico`, `.icns` and
  hicolor PNGs; `schuimmc --export-icons DIR` writes them when they change.
- **Launcher:** the game player (`Applications/GamePlayer`), with no debugging tools, finds its
  game file beside itself (in the bundle on macOS). A launch error goes to an error dialog
  (`Platform::showErrorMessage`: Windows and macOS), the console and `Launcher.log`.
- **Export:** `schuimm_export_game` (`cmake/SchuimmExport.cmake`) builds the branded launcher
  and the release folder: on Windows the icon and version resources and no console window; on
  macOS the bundle with its Info.plist and icon; on Linux the icons, a desktop entry and its
  install script. ActorDemo is exported as `ActorDemoExport`. [Releasing.md](Releasing.md).
- **Acceptance, checked:**
  - `ExportedGameSmoke` (macOS and Linux) copies the release to another folder, starts the
    launcher there without a game argument, and checks the launch errors and their log; on
    Linux it installs the desktop entry and checks its `Exec`, `Icon` and `StartupWMClass`.
  - A content-only change rewrites only the game file: the launcher is not relinked.
  - Signing is documented ([Releasing.md](Releasing.md#signing-and-notarization)), not
    automated: the developer's certificates sign the exported launcher and bundle.
- **Decisions:**
  - **One generic player,** branded per game by CMake, rather than a renamed ActorDemo.
  - **The icon is no game content:** not in the game file or the fingerprints.
  - **The Linux desktop entry is installed by a script** in the release, not at build time, so
    its `Exec` names wherever the folder is.

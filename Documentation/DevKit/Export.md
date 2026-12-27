# Export a game

A complete SCHUIMM DevKit for Windows, macOS or Linux includes every release
target. You can produce the same four releases from any of those hosts. No
SDK, compiler installation, network access or command line is required.

1. Open a project. Try **File → New Project → Starter Adventure** for a
   playable example. **Empty Game** contains no artwork or branding.
2. Open **Build → Export Settings**. Set a display name (up to 64 UTF-8 bytes),
   a unique reverse-DNS identifier such as `org.example.harbour`, a filename
   stem such as `Harbour` and a square PNG of at least 256 × 256 pixels. Use
   a 1024 × 1024 image for the largest Mac icon. Choose an indexed project
   image. Replace the starter's example identifier before distribution.
3. Choose **Apply**. The four fields belong to the game definition's
   `export` object. Undo, Redo and Save work as for other property edits.
   The filename uses ASCII letters and digits, with hyphens and underscores
   permitted after the first character. Avoid Windows device names and
   `icons`. The game ID still controls save storage. Choose it carefully.
4. Choose **Build → Export Game**, select one or more targets and an existing,
   writable folder outside the project, installation and development data.
   Use a local directory without links or junctions. The dialog previews
   launchers and disables unavailable targets. Only target choices and the
   destination are remembered locally. If a target is missing, restore the
   complete DevKit installation.
5. Choose **Save and Export**. Confirm any replacements. The editor saves
   modified documents and builds once. Resolve document conflicts and
   compiler errors in **Problems**. **Output** lists the published targets,
   retained previous releases and any unfinished work. **Cancel Build or
   Export** stops further work at a safe boundary. Use **Open Export Folder**
   after success.

## What to give players

Each target folder includes `Notices.txt` and a `Release.json` inventory
used to verify safe replacements. Keep the entire folder together. All four
archives contain identical bytes. The release player uses ordinary game saves
and the application identifier's launcher log. Development saves, configuration
and logs stay in [Playtesting](Playtesting.md).

| Target | Contents | Requirements |
| --- | --- | --- |
| Windows-x64 | Harbour.exe, Harbour.schuimm | x86-64, Windows 7 API target, static CRT in distributed players, OpenGL 3.3 driver |
| macOS-x64 | Harbour.app | Intel, macOS 10.13 target |
| macOS-arm64 | Harbour.app | Apple Silicon, macOS 11 target |
| Linux-x64 | Harbour, Harbour.schuimm, icons/hicolor, desktop template and helper | x86-64 Linux, X11 or Xwayland, GLX and OpenGL 3.3, glibc 2.38 and GLIBCXX 3.4.31, CXXABI 1.3.15 and GCC_3.0 or newer for the tested player |

Treat these as build baselines. Test on your intended hardware and OS
versions. CI uses Ubuntu 24.04 with GCC 14. Other Linux toolchains can
require newer runtime libraries. Check the dependencies of a rebuilt player
before distributing it.

Windows exports have an embedded icon and Unicode version information.
The branding template is unsigned. Apply Authenticode to the finished
executable if desired. Sign a separate distribution copy because signing
changes the bytes recorded in the release inventory.

Each Mac bundle has `Contents/Info.plist`, `Contents/MacOS/Harbour` and
`Contents/Resources/Harbour.schuimm` and `Harbour.icns`. Intel and ARM64
use separate players so their deployment targets and native binary signatures
are preserved. The ARM64 executable has a linker signature. Its bytes remain
unchanged. This does not sign the enclosing app or seal its new resources.
A structurally valid bundle may be blocked by Gatekeeper. For local testing,
restore permissions and, if required, ad hoc sign the complete app on Mac
with `codesign --force --sign - Harbour.app`. For public distribution, follow
the [release signing instructions](../Architecture/Releasing.md) for Developer
ID signing, notarization and stapling. No credentials are needed to export.

Windows filesystems and transfers can lose Unix executable permissions. In
the copied target folder, substitute your filename for Harbour and run the
appropriate command before launching or signing.

```sh
# Mac
chmod +x Harbour.app/Contents/MacOS/Harbour
# Linux
chmod +x Harbour install-desktop-entry.sh
```

On Linux the optional `./install-desktop-entry.sh` installs the application's
menu entry and icons for the current user. Run it again after moving the
game. Use `./install-desktop-entry.sh --uninstall` to remove them. Export
never installs a desktop entry. Include all applicable engine and game
asset notices in your distribution.

## Recovery

Preparation uses new `.preparing-<target>-<token>` folders beside the
destinations. An exclusive `.schuimm-export.lock` protects this directory.
The empty lock file can remain after a run. Regular single-link .DS_Store, Thumbs.db and desktop.ini files are
permitted inside existing release folders. They remain in the previous copy.
Additional directories and other unexpected files block replacement.
Every selected target is
prepared and verified before publishing begins. A modified release, unknown
file, redirected path or missing receipt prevents replacement. Choose a
fresh destination for releases that have been signed or edited.

Replacement moves the previous folder to `<target>.previous-<token>` before
renaming its verified replacement into place. A failed second rename attempts
to restore the old folder. Each move is independent. See [removable media](#removable-media) for non-atomic publication. A crash or cancellation
can leave some targets published and others unchanged. Check Output and the
actual folders. After stopping all exporters, if a target is absent, rename
its last known good previous folder back to the original target name. Keep
the previous releases until you have tested the new ones. Discard only the
specific staging folders you recognise. The editor retains them after
interruption and never recursively deletes a destination.

## Implementation and package contract

`editor::Build` keeps the Part IV project lease across archive checking,
preparation and publication. A worker handles runtime checking, rendering
icons, streaming copies and verification. It receives immutable values and
reports progress to the GUI thread. The compiler must report the same source
compatibility ID as the editor. The compiled game record must agree with the
selected branding. The PNG is read through the fingerprint-restricted asset
locator. The session refreshes again before publication. Avoid simultaneous
external writers. The filesystem is live and these checks assume a trusted
local installation and destination.

`Runtimes/<target>/Package.json` format 2 identifies the exact target,
minimum runtime, engine version, archive and game record major versions and
a SHA-256 compatibility identifier over the engine, compiler and player source
paths, contents and vendored dependency inputs, including patches. The
source fingerprint also covers the build recipes and source revision when
supplied. Each package has its own build fingerprint over this provenance,
target, configuration, toolchain, minimum and runtime requirements. This
allows target toolchains to differ. SHA-256 file digests protect the actual
payloads independently. Rebuild all packages together after source changes.
The only permitted files beside the manifest are `Player` (launcher role,
0755) and `Notices.txt` (notices role, 0644). Both have SHA-256 digests.
Package permissions describe the output roles. The installed player is data
and is never launched during export. Checksums detect damage and do not
authenticate a third-party package.

ReleasePlayer uses the executable stem to locate exactly one matching
archive. It requires a single compiled game definition and a matching
export filename, then delegates to GamePlayer. No separate game metadata
or source files are needed. The compiler, development player and wxWidgets
are absent from the game.

The Windows exporter checks the unsigned GUI PE32+ header, section bounds
and read-only resource layout. The build-time Slots helper reserves seven
PNG resources, one group and one version resource. The exporter adjusts
only their payloads and length fields in a private copy. It retains the
application manifest, code and loader data. Unexpected layouts fail closed.
The Mac exporter checks the Mach-O CPU, deployment command and presence of
the ARM signature, then creates the plist and ICNS. The Linux exporter
checks ELF64 and emits the desktop files and hicolor sizes. These exporters
reuse the engine icon code and the CMake export templates. To add a target,
define its package contract, architecture check, layout function, native
package CI job and transferred launch tests. No plugin loading is involved.

## Removable media

Use a local filesystem with native exclusive rename when possible. The
POSIX backend tries native exclusive rename first and can publish regular
files by hard link. On volumes lacking both capabilities, such as the tested
macOS exFAT volume, it creates destination files and directories exclusively,
checks the new tree and compares file contents in chunks before retiring
the source entries. Collisions and ordinary I/O or permission errors stop
the operation. Updates of an existing document continue to use ordinary
atomic replacement of a flushed temporary file.

The exclusive copy fallback needs space for both trees. Other readers can
see an incomplete destination. An interruption can leave a partial copy,
both trees, or a complete copy with part of the source still present.
Stop all writers, preserve both paths and inspect the release receipts,
previous folders, temporary files and transaction journal before moving
anything. If the previous release was being backed up, use the intact
original or verified backup. If the new release was being published, move
the incomplete destination aside first. Restore a verified copy to a fresh
destination. Never combine partial trees blindly. No multi-file operation
guarantees power-loss durability. Eject removable media cleanly.

On macOS exFAT the filesystem backend recognises a kernel-generated
AppleDouble sibling only when its entire layout matches the empty resource
fork and the owner's provenance attribute. Other hidden files remain subject
to validation. Check for additional metadata after copying between systems.

Windows and some mounted volumes cannot persist Unix modes. Follow the
per-target chmod command in Output on the destination Mac or Linux machine
before signing or distributing. Use a filesystem that supports execution.

The tested Linux release imports libX11.so.6, libGLX.so.0, libstdc++.so.6,
libgcc_s.so.1, libm.so.6 and libc.so.6. Package.json records actual maximum
symbol versions and direct dependencies. The release build checks the
agreed ABI ceilings. Compatible drivers, GLX and X11 or Xwayland remain
necessary. Verify the intended distribution independently.

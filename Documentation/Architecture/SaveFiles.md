# Save files

A save file keeps a whole game session on disk: the detached `SessionSnapshot` of
[Snapshots.md](Snapshots.md), encoded, compressed and wrapped in a small container with metadata
and an optional thumbnail. Loading reads it back, checks it and restores it through the same
prepare–validate–commit path as an in-memory snapshot.

Persistence has four parts, each with one job:

| Part | Where | Job |
|---|---|---|
| Snapshot encoding | `Script/Runtime/ScriptSnapshotCodec`, `Adventure/SessionSnapshotCodec` | `SessionSnapshot` ⇄ bytes; no live objects |
| Save container | `Adventure/SaveContainer`, `Resource/Image/PngEncoder` | header, metadata, thumbnail, compressed snapshot, checksums |
| Save repository | `Adventure/SaveRepository`, `fs::writeFileAtomically` | save directory, file names, atomic replacement, catalogue, deletion |
| Coordinator and natives | `GameSession`, `Adventure/SaveNatives` | requests from scripts, safe boundaries, session replacement |

The snapshot validator of Part II stays the judge of whether a snapshot can be restored: the
encoding only guarantees that the bytes describe well-formed records.

## Development compatibility

SCHUIMM has no public save compatibility guarantee yet. During development the encoding, the
container and the snapshot records may change, and a save made by another engine build or for
other game content (program, resources, media, native API) is refused, never migrated. The
version fields exist so that an incompatible file is recognised and refused instead of being
misread; they are raised only when the meaning of bytes changes.

## Snapshot encoding

`encodeSessionSnapshot` writes every field of every record explicitly, in declaration order;
`decodeSessionSnapshot` reads it back. The version of this encoding is `snapshotEncodingVersion`
(1); the container stores it.

**Primitives.** All multibyte values are little-endian (`Core/Common/BinaryIO.h`, shared with the
bytecode reader and writer).

| Kind | Bytes |
|---|---|
| bool | 1 byte, 0 or 1 (anything else is refused) |
| u8 … u64, i32, i64 | 1–8 bytes, two's complement for signed values |
| float, double | the IEEE 754 binary32/binary64 bit pattern (NaN payloads, −0 and infinities survive) |
| string | u32 byte length, then UTF-8 (validated) |
| list | u32 count, then the elements |
| optional | a bool, then the value when it is true |
| enum | 1 byte, the enumerator's position; values past the last enumerator are refused |
| digest | 32 raw bytes |
| reference | domain (1 byte), state (1 byte: null, live, stale), id (u32; 0 for null) |

No `size_t`, pointers, padding or library layouts are written. `MovementState::nextWaypoint`
(a `size_t`) is a u64 that must fit the platform's size on reading.

**Values.** A `ValueRecord` is its type byte (the script type's fixed number) followed only by
the payload that type uses: bool → bool; int → i64; float → double; vec2 → two doubles; string
→ string; enum → u16 enum index and u32 ordinal; actor, object, item, interface, sound, room,
coroutine, operation, array and image → a reference. `any` and `entity` are declared types, never
value types, and are refused.

**Records.** In this order: the compatibility record; the script state (globals, arrays, images,
tokens, behaviours, coroutines, the stale coroutine count, the scheduler clock); the world; the
operations; the audio; the lifecycle; the playtime. Images are width and height (i32), a u32
byte count that must equal width × height × 4, and the RGBA bytes. Every image record stays a
record of its own, so two images with equal pixels stay two images, and every reference keeps its
domain, state and id, so shared arrays, shared images and stale references are restored exactly
as Part II restores them.

**Determinism.** Snapshots hold ordered lists only, written in their order, so encoding the same
snapshot gives the same bytes on every platform. Ordered state (inventory order, coroutine order,
interface order, array elements) keeps its order.

### Decoding limits

Decoding treats its input as untrusted and refuses, with an `InvalidData` error naming the
problem and its byte offset:

* truncated data, unexpected trailing bytes, invalid booleans, unknown types, enum values, tags,
  domains or reference states, and null references with an id;
* a string over 1 MiB (`maxEncodedString`) or with invalid UTF-8;
* a list longer than `maxRecordsPerDomain` (1,000,000), or than the rest of the input can hold at
  the element's smallest encoded size (checked before anything is reserved);
* an image side over 32,768 pixels, or a pixel count that does not match its size;
* more than `maxDecodedBytes` (768 MiB) of decoded data. Each list, string and image is charged
  to this budget *before* it is allocated, with a fixed estimate per element that is the same on
  every platform.

These are structural checks. A decoded snapshot is then compatibility-checked and validated
exactly like an in-memory one before anything is restored.

## Save container

`writeSaveContainer` wraps a snapshot in a file of three sections after a fixed header; the
reading functions in `Adventure/SaveContainer.h` read each section on its own, so a save menu
can list names, dates and thumbnails without decompressing or decoding any snapshot.

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | magic `SCHUIMMS` |
| 8 | 2 | container version (`saveContainerVersion`, 1) |
| 10 | 2 | header size (96) |
| 12 | 4 | snapshot encoding version (`snapshotEncodingVersion`) |
| 16 | 4 | snapshot schema version (`snapshotSchemaVersion`) |
| 20 | 1 | compression: 0 stored, 1 DEFLATE (zlib format) |
| 21 | 1 | flags: bit 0 = a thumbnail is present; other bits must be 0 |
| 22 | 2 | reserved, 0 |
| 24, 32 | 8 + 8 | metadata offset and length |
| 40, 48 | 8 + 8 | thumbnail offset and length (both 0 without a thumbnail) |
| 56, 64 | 8 + 8 | snapshot offset and stored (compressed) length |
| 72 | 8 | snapshot length after decompression |
| 80, 84, 88 | 4 each | CRC-32 of the metadata, thumbnail (0 without one) and stored snapshot bytes |
| 92 | 4 | CRC-32 of header bytes 0–91 |

All values are little-endian. The sections follow the header back to back in a fixed order —
metadata at offset 96, then the thumbnail if there is one, then the snapshot — and the file ends
exactly where the snapshot ends. Overlaps, gaps, lengths past the end of the file, arithmetic
overflow, trailing bytes and unknown flags are refused.

**Metadata.** The save id (string), the display name (string, valid UTF-8 of at most 256 bytes),
the save time (i64 nanoseconds since the Unix epoch, UTC), the playtime (i64 nanoseconds, not
negative) and the full compatibility record, in the snapshot encoding's primitives. The section
must be read exactly to its end and is at most 64 KiB.

**Thumbnail.** A PNG (RGBA, straight alpha, written with libpng by `encodePng`), at most 16 MiB.
Its size is read from the PNG header first and must be 1 to `maxThumbnailSize` (4096) pixels a
side before anything is decoded.

**Snapshot.** The snapshot encoding, DEFLATE-compressed by default. Saves are written compressed;
a failure to compress is a failure to save.

### Reading and damage

| Read | Checks | Untouched |
|---|---|---|
| `readSaveHeader` | magic, container version, header CRC, layout against the file size | all sections |
| `readSaveMetadata` | header, metadata CRC and values | thumbnail, snapshot |
| `readSaveThumbnail` | header, thumbnail CRC, PNG size, PNG decode | metadata, snapshot |
| `readSaveSnapshot` | header, metadata, encoding and schema versions, snapshot CRC, decompression, decoding, compatibility | thumbnail |

A container version other than this build's is `Incompatible` for every read; another snapshot
encoding or schema version is `Incompatible` for `readSaveSnapshot` only, so such a save still
lists with its metadata. Everything else wrong is `InvalidData` ("save file damaged: …"). The sections are independent: a damaged
snapshot still lists with its name, date and thumbnail (and fails to load); a damaged thumbnail
reads as unavailable and affects nothing else; damaged metadata makes the whole save unreadable,
since it says what the save is.

Decompression never trusts the declared length for allocation. The output grows in 1 MiB steps
as the stream really produces data, up to the declared length (itself at most 768 MiB); a stream
that would produce more, stops short, lacks its end or leaves input over is refused. A full read
also refuses a snapshot whose compatibility record or playtime differs from the metadata's.

## Save repository

`SaveRepository` keeps one save per file in one directory. It knows nothing about a live game.

**Directory.** A host may name the directory; otherwise it is
`SaveRepository::defaultDirectory(gameId)`, `<user data>/<game id>/Saves`:

| Platform | User data directory |
|---|---|
| Windows | the Local AppData known folder (`%LOCALAPPDATA%`) |
| macOS | `~/Library/Application Support` |
| Linux | `$XDG_DATA_HOME` when it is an absolute path, else `~/.local/share` |

The game id names a directory, so it must follow the save identifier rules below, case aside (a
game called `Con` is refused). The directory is created by the first save.

**Identifiers and file names.** A save identifier is 1 to 64 characters of `a`–`z`, `0`–`9`, `_`
and `-`, and none of the names Windows reserves for devices (`con`, `prn`, `aux`, `nul`,
`com1`–`com9`, `lpt1`–`lpt9`), refused on every platform so that saves move between systems. The
file is `<id>.sav`. Lowercase only, so two saves never differ by case alone on a case-insensitive
file system. Every operation refuses an invalid identifier (`InvalidArgument`) before touching the
disk.

**Writing.** `write` builds the container in memory, then replaces `<id>.sav` atomically
(`fs::writeFileAtomically`, [Platform.md](Platform.md)): a temporary `.<id>.sav.tmp-<random>` in
the same directory is written, flushed to the device, closed, read back and compared byte for
byte, and renamed over the old file. Any failure before the rename leaves the previous save
byte-identical and removes the temporary file; the save then fails with the reason. A failed
directory sync after the rename is reported as a warning; the save counts as written. `write`
refuses to replace a link, directory or device named `<id>.sav`.

**Reading.** `readMetadata`, `readThumbnail` and `readSnapshot` check that `<id>.sav` is a regular
file of its own (links are never followed), read the header and then only the sections they need
(`fs::readFileRange`), and check that the metadata names the same id as the file. A snapshot is
not validated against the running game here: that is the session's job.

**Catalogue.** `list` reads the directory and returns the saves newest first (by save time; equal
times by id) plus the files it skipped, with reasons:

| Entry | Result |
|---|---|
| not `<valid id>.sav` (other files, temporary files, upper case) | ignored |
| `<id>.sav` that is a link, directory or device | skipped, with a reason |
| unreadable header or metadata, or metadata naming another id | skipped, with a reason |
| readable metadata, damaged snapshot | listed (loading it fails) |
| readable metadata, another snapshot encoding, schema or game content | listed (loading it fails) |

A missing directory is an empty catalogue.

**Deleting.** `remove` deletes `<id>.sav` without reading it: `true` when deleted, `false` when
there was none. A link, directory or device of that name is refused and left alone.

## Saving and loading during play

Scripts save and load with two suspending natives; the session (`GameSession`) carries the
requests out between frames.

| Function | Category | Notes |
|---|---|---|
| `save_game(id: string) -> bool` | suspending | saves as `id`, named `id`; `True` once the save is on disk |
| `save_game(id: string, name: string) -> bool` | suspending | with a display name (UTF-8, at most 256 bytes) |
| `save_game(id: string, thumbnail: image) -> bool` | suspending | with this image as the thumbnail |
| `save_game(id: string, name: string, thumbnail: image) -> bool` | suspending | both |
| `load_game(id: string) -> bool` | suspending | replaces the game by the save; returns (`False`) only when it fails |

```python
func quicksave():
	if save_game("quicksave", "Quicksave"):
		say("Saved.")

func quickload():
	if not load_game("quicksave"):
		say("There is nothing to load.")
```

An invalid id (see "Identifiers and file names"), a name over 256 bytes or a `None` thumbnail
is an error of the caller. Both suspend, so a synchronous `init()` or `exit()` cannot call them.

### Requests

* **One of each.** At most one save and one load wait at a time. A second `save_game()` (or
  `load_game()`) while one waits returns `False` at once and leaves the first alone: there is no
  queue.
* **They belong to the session.** Cancelling or destroying the caller (a room change destroys
  its room's coroutines) does not withdraw the request: the save is still made, without a
  caller to tell. A restart, a quit or a load that works ends the old game together with any
  request still waiting in it; requests are never part of a save.
* **Precedence.** At each update the session looks at the requests in this order: quit, restart,
  load, save. A load that fails is answered (`False`) before a waiting save is carried out; the
  save then goes ahead.

### When the game is saved

A save waits for the first safe moment, the same boundary a snapshot needs
([Snapshots.md](Snapshots.md), "The session API"). It is made at once in ordinary play, while
actors walk, animations play, speech runs, interactions and fades go on, during cutscenes and
while the game is paused. It waits while a room transition (or its fade) runs, an interface
unloads, a `capture_thumbnail()` waits for its frame, or a lifecycle handler runs
synchronously. A paused transition keeps the save waiting until the game resumes: saving never
resumes the game. The save shows the state at the moment it is made, not when it was asked
for; its time and playtime are that moment's.

### Save continuation

A save holds the successful continuation of its own `save_game()` call. In the copy that is
saved, the caller's call has completed with `True` but not yet been told; when the save is
loaded, the caller continues as after a successful save:

```python
func save_progress():
	if save_game("slot_1"):
		say("Game saved.")   # Runs after saving, and again after loading slot_1.
```

This is the whole execution state being restored, not a special case: whatever follows the call
runs after the save and again after each load of it. There is no `game_loaded()` event and no
flag to tell the two apart. The copy is made through a capture of its own
(`AdventureRuntime::captureSaveSnapshot`): the save's completion token is recorded as completed
and undelivered, like any outcome waiting for delivery, so the snapshot passes the usual
validation (every pending token has a producer) without exceptions. A caller that is gone by the
time of the save has no continuation in it. The live caller hears the real outcome only after the
file is written: `True`, or `False` when anything failed; a failed save writes nothing and the
prepared copy is dropped.

### Loading

The save is read, checked and validated completely before the running game is touched
(container, metadata, checksums, decompression, decoding, compatibility, then the snapshot
validator); then it replaces the game as `restoreSnapshot()` does ([Snapshots.md](Snapshots.md),
"Restoring"). A load that works never returns to its caller: the loaded game continues with its
own coroutines at the next update, without `start_game()`, `init()`, `ready()`, `exit()` or any
other event, unpaused, with the player's preferences kept. A load that fails returns `False` and
changes nothing else: no restart, no handler, nothing cancelled. A load may happen during a room
transition or while the game is paused; it does not wait for them.

### Thumbnails of saves

* `save_game(id, thumbnail)` keeps the given image as it is (for instance a
  `capture_thumbnail()` taken before a save menu opened).
* Otherwise the save gets the frame at the moment of saving. When a save is waiting and the game
  can be saved, `serviceCaptures()` (called by `draw()`) renders the game as `capture_thumbnail()`
  does (room, interfaces, speech and fades; no cursor, nothing the host draws on top), fitted in
  the game's `"thumbnail"` size; the next update saves with it. Nothing changes between that
  render and the next update, so the picture shows exactly the saved state. Interfaces are not
  hidden for it: the designer decides what is visible.
* A save made without a frame drawn at its boundary (a headless session, or a minimised window)
  has no thumbnail. So has a save whose frame or PNG encoding fails; that is logged and the
  save itself still succeeds.

### Time

Saving and loading run synchronously inside `GameSession::update`. Afterwards the session calls
the host's `GameSessionEnvironment::discardElapsedTime` (ActorDemo: `Application::
discardElapsedTime`, which makes the next frame's delta 0), so the time the save or load took
does not move actors, expire waits, finish fades or add playtime. Audio keeps playing on its
own thread meanwhile, so a sound may be a little further along than the game after a long save.

### Errors

The reason of the last failure is kept as `AdventureContext::lastPersistenceError()` and logged
by the session. (Per-coroutine errors for scripts, `get_save_error()`, come with the immediate
natives.)

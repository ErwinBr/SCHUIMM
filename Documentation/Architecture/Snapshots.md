# Session snapshots

A **session snapshot** is a detached, typed, in-memory copy of the logical state of a running
game session. The engine can capture one, destroy the session, rebuild it from the snapshot
without running lifecycle handlers, and continue exactly where it was. Milestone 4.8 Part II
builds this in stages; Part III adds save files and the designer-facing `save_game()` /
`load_game()` functions. Nothing in this document is visible to scripts yet.

This document grows with each stage. Implemented so far: **Stage A** (compatibility, identities,
diagnostics and limits).

## Representation

`SessionSnapshot` (`Adventure/SessionSnapshot.h`) holds plain values only: no runtime pointers,
handles, callbacks, caches, GPU textures, audio voices or decoder state. A snapshot is never
changed by later gameplay or by being restored, so it can be restored any number of times, and
it stays valid after its session is gone. Part III encodes the records field by field; there is
no reflection or general persistence framework.

## Compatibility

A snapshot can only be restored into the same game content and the same engine. Every component
of `SnapshotCompatibility` must match; a difference is an `Incompatible` error that names every
differing component (`snapshot incompatible: compatibility: differs: compiled program, media
assets`). There is no migration and no relaxed policy.

| Component | What it identifies |
|---|---|
| game id | the game resource's `"id"` |
| snapshot schema version | `snapshotSchemaVersion`: the layout of the snapshot records |
| engine compatibility version | `engineCompatibilityVersion`: raised by hand when the engine interprets the same content or state differently |
| native API | SHA-256 of `NativeRegistry::describeApi()`: every native function's signature and category, every engine enum with its members, the external resolver types; sorted, so registration order does not matter |
| compiled program | SHA-256 of the `.schb` without its compiler version (header bytes 12–15, informational) and its CRC (bytes 28–31) |
| authored resources | SHA-256 over the game's JSON resources |
| media assets | SHA-256 over the game's images, fonts and audio recordings |

The `.schb` CRC-32 still checks the file's integrity when it is loaded; it is not the
compatibility identity. The program's debug positions and source paths are deterministic and
relative to the asset root, so they are part of the fingerprint: recompiling the same sources
gives the same fingerprint on every platform, while an edited script (even a comment that moves
lines) gives another one. Editing a script source without rebuilding the program changes
nothing.

### The content manifest

`buildGameManifest` (`Adventure/GameManifest.h`) lists every file the game references, whether
or not it is loaded at the moment, by its normalised asset path with the SHA-256 of its raw
bytes:

* **program:** the compiled program;
* **resources:** the game resource, its rooms, the actors placed in them, the animation
  resources of actors and objects, the interfaces and the items;
* **media:** room backgrounds, prop and object sprites, animation frame images, item sprites,
  cursor artwork, fonts and audio recordings.

Script sources, unreferenced files, documentation, preferences, saves, caches, absolute paths and
file times are not part of it. Entries are deduplicated and sorted by path; each component's
fingerprint is the SHA-256 of its entries' `path NUL hex-digest LF` lines. So moving the game
to another directory or platform keeps every fingerprint, and any byte changed in a referenced
file changes exactly its own component. The manifest uses the engine's own loaders, so a
missing or broken referenced resource is an error.

`GameSession::create` builds the manifest once and keeps it, with the resulting
`snapshotCompatibility()`, across restarts; nothing is hashed again for a capture or a restore.
The game's raw bytes are hashed, not a canonical form of the JSON: reformatting a resource is a
change. A future DevKit can supply the manifest instead of walking the resources.

## Identities

Runtime handles are never stored as the handles to restore: entity, sound and pause-key handles
come from a process-wide counter that is never reused, coroutines are slot and generation. A
snapshot gives each logical object a dense id in its **domain**, in discovery order: arrays,
images, completion tokens, behaviour instances, coroutines, execution owners, actors, objects
(room and interface objects), interfaces, items, sounds, rooms, pause keys and movement requests.

A **reference** in a snapshot is one of three things (`script::snapshot::Reference`):

* **null;**
* **live:** a record of its domain in this snapshot;
* **stale:** an object that no longer existed when the snapshot was taken. Stale identities have
  an id space of their own per domain, so two references to the same destroyed actor stay
  equal after a restore and references to two different ones stay distinct.

`CaptureIdentities` assigns the ids while capturing. `RestoreIdentities` binds every live id to
the handle of the object restoration created, and gives every stale id a handle of its own on
first use, from the domain's allocator: for entities, sounds and interfaces a fresh handle that
nothing ever owns, so it can never resolve and never collide with a later handle. A stale
reference is never resolved through authored identifiers, and it never becomes null.

## Diagnostics and limits

Every rejection is a `script::snapshot::Diagnostic` carried as an `Error`: its kind, the
subsystem, the record, the field and the reason, e.g. `snapshot invalid: audio: sound 0: handle:
a reference of domain actor where sound is expected`.

| Kind | Error code | Meaning |
|---|---|---|
| ineligible | `InvalidState` | the session is not at a stable boundary now |
| invalid | `InvalidData` | malformed or inconsistent snapshot data |
| incompatible | `Incompatible` | made for other content or another engine |
| resource failure | the resource's | a resource the snapshot needs could not be prepared |
| fatal | `InvalidState` | reconstruction failed after the old session was gone |

A snapshot is treated as untrusted input. Limits: at most 1,000,000 records per domain and
512 MiB of image data in all; sizes are computed with checked arithmetic before anything is
allocated.

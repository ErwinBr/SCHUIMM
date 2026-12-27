# schuimmc build events, version 1

Use the host compiler as a child process with the following argument vector.
Pass each path as a single argument. `--events` is the first option. The four required
option/value pairs may follow in any order, exactly once each.

```text
schuimmc --events --game Harbour.game.json --assets /project/Assets --compiled-assets /cache/CompiledAssets --archive /cache/Game.schuimm
```

The DevKit adds a fifth pair, `--inputs /cache/Inputs.json`. This optional
UTF-8 JSON object maps exact asset-relative paths to unsigned 64-bit FNV-1a
fingerprints of their original bytes. For example, an empty script has the
entry `{"Scripts/Empty.sch":14695981039346656037}`. When supplied, the
compiler rejects unlisted dependencies, links, non-regular inputs and content
mismatches. Keep the manifest private to the build. Omit this option for
ordinary standalone builds.

The game name is an asset-relative path. The other paths are absolute.
Use a private cache and archive per project. This mode performs an optimised
full game build through the same discovery, compilation, validation, conversion,
manifest and publication operations as [the CLI](Compiler.md). It does not
accept debug dumps, individual source arguments or icon export. Without
`--events` the human-readable interface is unchanged.

## Framing and ordering

Read stdout and stderr concurrently until both have drained. Stdout carries
one UTF-8 JSON object per line, flushed immediately. Accept LF or CRLF and
buffer partial lines, including split UTF-8 sequences. Stderr is unstructured
supplementary output. Every event has integer `version` 1 and string `event`.
A single process makes one build. The caller associates the stream with its
own project and build identity. An example sequence follows.

```jsonl
{"version":1,"event":"start"}
{"version":1,"event":"info","message":"Opening incremental cache"}
{"version":1,"event":"phase","message":"Discovering resources and compiling scripts"}
{"version":1,"event":"progress","message":"Converted Harbour.game.json"}
{"version":1,"event":"progress","message":"Resources ready","count":2}
{"version":1,"event":"phase","message":"Publishing runtime manifest and archive"}
{"version":1,"event":"statistics","scripts":1,"converted":2,"reused":0,"removed":0,"published":true,"bytes":3917,"fingerprint":123456789}
{"version":1,"event":"complete","success":true}
```

* `start` is first and occurs once. `info`, `phase` and `progress` carry a
  message. An optional count is work completed. No total or percentage is implied.
* `diagnostic` events may arrive before completion. Preserve earlier diagnostics
  from the same process, including when a later event or the process itself fails.
* On success, one `statistics` event gives script count, converted and reused
  resources, obsolete output files removed, whether the archive was published
  (false means identical bytes reused), archive byte length and the FNV-1a 64
  fingerprint of the encoded archive. Counts and fingerprints are unsigned JSON
  integers. Use a parser that preserves 64 bits.
* `complete` is last. Require a true boolean success, no error diagnostics,
  statistics, a clean protocol end, exit status 0 and a validated matching
  archive. Exit 1 indicates build failure, 2 invalid invocation. A tool crash
  or cancellation can leave the stream incomplete. Never launch on that basis.

## Diagnostic fields

```jsonl
{"version":1,"event":"diagnostic","severity":"error","phase":"semantic","message":"Undefined function 'sail'.","notes":["Check the declaration."],"path":"Scripts/Game.sch","line":2,"column":2,"length":4,"revision":123456789}
{"version":1,"event":"diagnostic","severity":"error","code":"InvalidData","path":"Harbour.game.json","property":"resolution.width","message":"Invalid width","revision":987654321}
{"version":1,"event":"diagnostic","severity":"error","message":"Cannot publish the game archive"}
```

Severity is `info`, `warning` or `error`. A message is required. Other fields
are optional. `code` names an engine error category and `phase` a compiler stage.
`notes` contains strings. The current compiler has no separate structured
related-location list. Context can also appear in messages and notes.

A missing or empty `path` means a project report. Otherwise treat the path as
an asset name, never a command or arbitrary host filename. The asset may be
missing. JSON decoder paths such as `objects[2].position` go in `property`.
The editor resolves them against the matching field tree to JSON pointers.
Syntax and script positions use one-based lines and one-based UTF-8 byte columns.
A tab contributes one byte. `length` is the byte count of a half-open range.
A missing length permits caret navigation. Displayed columns can differ after
tabs and multibyte characters.

`revision` is the FNV-1a 64 fingerprint of the input bytes actually consumed,
including line endings. Only select a range if this matches and byte boundaries
are valid. Keep unversioned reports visible without claiming a current position.
A matching location does not establish semantic freshness across scripts.
Fingerprints detect ordinary changes and provide no authentication.

The DevKit rejects unknown versions, malformed or out-of-order framing,
objects nested more than 16 levels, lines over 64 KiB before the terminator,
more than 512 diagnostic events or more than 1 MiB of diagnostic payloads.
A compiler event too large to transmit becomes an error diagnostic. Avoid
inferring any protocol state from stderr.


For release export the bundled compiler includes a string `compatibility`
on the start event. The editor requires the exact source contract of the
installed release packages before using the archive for export. See
[Export](../DevKit/Export.md#implementation-and-package-contract).

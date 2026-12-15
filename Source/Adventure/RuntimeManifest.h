#pragma once

// The runtime manifest (Milestone 5, Phase 2): the game's content manifest (GameManifest.h),
// written by the game build to the compiled output next to the compiled game definition
// ("ActorDemo.game.json" -> "ActorDemo.manifestb") and read by a compiled game at startup instead
// of walking and hashing the authored tree (GameSession.h). It holds the game id, every file the
// game references by its normalised asset path with its kind and the SHA-256 of its authored
// bytes, the rooms' ids and paths in the game definition's order, and the content fingerprints.
// The fingerprints are those of the authored sources, so a save moves freely between the JSON
// and the compiled game (Snapshots.md, "Compatibility").
//
// Container: the shared 32-byte header (Resource/CompiledResource.h), magic "SCMF", format 1.0.
// The body is a typed record (Resource/RecordIO.h):
//
//   game_id            identifier
//   program            digest (the program fingerprint)
//   resources, media   digest each (the component fingerprints)
//   entries            list of (path, kind u8, digest), strictly increasing by path
//   rooms              list of (id identifier, path)
//
// The reader checks counts, lengths and enumerators as it reads, then: one entry of kind game
// and one of kind program; each room an entry of kind room, every room entry a room, ids and
// paths unique; the component fingerprints those of the entries. Errors: InvalidData
// "<game>: runtime manifest: <field>: <reason>".

#include "Adventure/GameManifest.h"
#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace schuimm::adventure {

inline constexpr std::uint16_t runtimeManifestFormatMajor = 1;
inline constexpr std::uint16_t runtimeManifestFormatMinor = 0;
inline constexpr std::uint64_t maxRuntimeManifestBytes = 16u << 20;

// The bytes of a manifest buildGameManifest returned. Deterministic.
[[nodiscard]] std::vector<std::byte> encodeRuntimeManifest(const GameManifest& manifest);
// Errors name `sourceName`, the logical path of the game definition.
[[nodiscard]] Result<GameManifest> decodeRuntimeManifest(std::span<const std::byte> data, std::string_view sourceName);

// "ActorDemo.game.json" -> "ActorDemo.manifestb" (any other "X.json" -> "X.manifestb").
[[nodiscard]] Result<AssetPath> runtimeManifestPath(const AssetPath& game);

// Reads and decodes the runtime manifest of `game` below the compiled root, and checks that it
// is this game's: its game entry is `game`. NotFound when it is missing (rebuild the compiled
// assets), the reader's errors when it is damaged.
[[nodiscard]] Result<GameManifest> readRuntimeManifest(const AssetLocator& compiled, const AssetPath& game);

} // namespace schuimm::adventure

#pragma once

// The content manifest of a game and its compatibility fingerprints (Snapshots.md,
// "Compatibility"): every file the game references, whether or not it is loaded now, by its
// normalised asset path, with the SHA-256 of its raw contents.
//
//   program    the compiled program (.schb)
//   resource   the authored JSON resources: the game, rooms, actors, animations, interfaces,
//              items
//   media      the images (layer and object sprites, animation frames, item sprites, cursor
//              artwork), fonts and audio recordings
//
// Script sources, documentation, preferences, saves and caches are not part of it, and nothing
// depends on the asset root's location or on file times. Entries are deduplicated and sorted
// by path, so the fingerprints depend on the content only.
//
// Fingerprints: the program's is the SHA-256 of the .schb without its informational compiler
// version (header bytes 12-15) and its CRC (bytes 28-31), so recompiling the same scripts with
// another build of the compiler keeps it. The resources' and media's are the SHA-256 of their
// sorted "path NUL hex-digest LF" lines.

#include "Core/Common/Error.h"
#include "Core/Common/Sha256.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Adventure/GameResourceSources.h"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace schuimm::adventure {

enum class ManifestRole : std::uint8_t { Program, Resource, Media };

struct ManifestEntry {
    AssetPath path;
    ManifestRole role = ManifestRole::Resource;
    Sha256Digest digest{};
};

struct ContentFingerprints {
    std::string gameId;
    Sha256Digest program{};
    Sha256Digest resources{};
    Sha256Digest media{};
};

struct GameManifest {
    std::vector<ManifestEntry> entries; // Sorted by path, each path once.
    ContentFingerprints fingerprints;
};

// Reads the game resource and everything it references with the engine's own loaders (a broken
// resource fails), then hashes every file once. The locator's or loaders' errors. `sources` is
// where the game definition, items, rooms, interfaces, actors and animations are read from to find
// what they reference (empty: the JSON files); either way each entry hashes its authored file, so
// compiled resources keep the fingerprints of their sources.
[[nodiscard]] Result<GameManifest> buildGameManifest(const AssetLocator& locator, const AssetPath& game,
                                                     GameResourceSources sources = {});

// The program fingerprint of .schb bytes (see above). Bytes shorter than the header are hashed
// as they are (the program loader rejects them anyway).
[[nodiscard]] Sha256Digest programFingerprint(std::span<const std::byte> bytecode) noexcept;

} // namespace schuimm::adventure

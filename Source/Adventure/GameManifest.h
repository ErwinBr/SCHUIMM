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
// Each entry also has its kind (the resource type: game, room, actor, ..., image, font, audio).
// The manifest also keeps the rooms' ids and paths in the game definition's order. The game build writes all of it to the compiled output as the runtime
// manifest (RuntimeManifest.h), which a compiled game reads at startup instead of walking and
// hashing the authored tree.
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
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace schuimm::adventure {

// Media files can be large (music); a game file larger than this is not a supported asset.
inline constexpr std::uint64_t maxManifestFileBytes = 1ull << 30;

enum class ManifestRole : std::uint8_t { Program, Resource, Media };

// What a manifest entry is. The authored resource kinds compile to their own binaries
// (CompiledAssets.h); the program and the media are used as they are.
enum class ManifestKind : std::uint8_t {
    Game,
    Program,
    Room,
    Interface,
    Actor,
    Item,
    Animation,   // *.anim.json
    SpriteSheet, // *.sprites.json
    Rig,         // *.rig.json
    Clip,        // *.clip.json
    Image,
    Font,
    Audio,
};
inline constexpr std::size_t manifestKindCount = 13;

[[nodiscard]] constexpr ManifestRole manifestRole(ManifestKind kind) noexcept
{
    switch (kind) {
    case ManifestKind::Program: return ManifestRole::Program;
    case ManifestKind::Image:
    case ManifestKind::Font:
    case ManifestKind::Audio: return ManifestRole::Media;
    default: return ManifestRole::Resource;
    }
}

struct ManifestEntry {
    AssetPath path;
    ManifestKind kind = ManifestKind::Game;
    Sha256Digest digest{};

    [[nodiscard]] ManifestRole role() const noexcept { return manifestRole(kind); }
    friend bool operator==(const ManifestEntry&, const ManifestEntry&) = default;
};

// A room of the game: its authored id and its resource, as the game definition lists it.
struct ManifestRoom {
    std::string id;
    AssetPath path;
    friend bool operator==(const ManifestRoom&, const ManifestRoom&) = default;
};

struct ContentFingerprints {
    std::string gameId;
    Sha256Digest program{};
    Sha256Digest resources{};
    Sha256Digest media{};
    friend bool operator==(const ContentFingerprints&, const ContentFingerprints&) = default;
};

struct GameManifest {
    std::vector<ManifestEntry> entries; // Sorted by path, each path once.
    ContentFingerprints fingerprints;
    // In the game definition's order. (The game definition and the program are the entries of
    // kind Game and Program, one each.)
    std::vector<ManifestRoom> rooms;
    friend bool operator==(const GameManifest&, const GameManifest&) = default;
};

// Reads the game resource and everything it references with the engine's own loaders (a broken
// resource fails), then hashes every file once. The locator's or loaders' errors. `sources` is
// where the game definition, items, rooms, interfaces, actors and animations are read from to find
// what they reference (empty: the JSON files); either way each entry hashes its authored file, so
// compiled resources keep the fingerprints of their sources. `program`, when given, is hashed as
// the program's bytes instead of the file at its path (the game build hashes the program it is
// about to write).
[[nodiscard]] Result<GameManifest> buildGameManifest(const AssetLocator& locator, const AssetPath& game,
                                                     GameResourceSources sources = {},
                                                     std::optional<std::span<const std::byte>> program = std::nullopt);

// The resources' and media's fingerprints of `entries` (sorted by path; see above).
[[nodiscard]] std::pair<Sha256Digest, Sha256Digest> componentFingerprints(std::span<const ManifestEntry> entries);

// The program fingerprint of .schb bytes (see above). Bytes shorter than the header are hashed
// as they are (the program loader rejects them anyway).
[[nodiscard]] Sha256Digest programFingerprint(std::span<const std::byte> bytecode) noexcept;

} // namespace schuimm::adventure

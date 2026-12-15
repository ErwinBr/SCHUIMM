#pragma once

// The files of a published game (Milestone 5): what the game build's output directory holds, and
// what the game archive (Phase 3) will hold. One plan, validated as a whole before anything is
// read or written, so no file can silently replace another. Tools only (schuimm_game_build).

#include "Core/Common/Error.h"
#include "Resource/AssetPath.h"
#include "Adventure/GameManifest.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace schuimm::adventure {

enum class GameOutputSource : std::uint8_t {
    Object,          // The compiled file of a resource entry (CompiledAssets.h).
    Program,         // The build's bytecode.
    Media,           // An image, font or audio file, as authored.
    RuntimeManifest, // <game>.manifestb (RuntimeManifest.h).
};

struct GameOutputFile {
    std::string path; // In the output, '/'-separated.
    GameOutputSource source = GameOutputSource::Media;
    ManifestKind kind = ManifestKind::Image; // Of the manifest entry (Game for the runtime manifest).
    AssetPath input;                         // The entry's logical path, or the game's.
};

// Every file of the game `manifest` describes, sorted by path: each resource entry's compiled
// file (`objectOf` maps a resource's logical path to its compiled path; a resource missing there
// is InvalidState), the program and media at their logical paths, and the runtime manifest of
// `game`. Fails with InvalidData when two files would share a path, when two paths differ only in
// letter case (one file on Windows and macOS, and in the archive) or when one path is a folder of
// another; the error names the path and both inputs.
[[nodiscard]] Result<std::vector<GameOutputFile>> planGameOutput(const GameManifest& manifest, const AssetPath& game,
                                                                 const std::map<AssetPath, AssetPath>& objectOf);

// "the image Interface/x.png", "the compiled room Rooms/Hall.room.json", "the runtime manifest
// of ActorDemo.game.json", for messages.
[[nodiscard]] std::string describeOutputInput(const GameOutputFile& file);

} // namespace schuimm::adventure

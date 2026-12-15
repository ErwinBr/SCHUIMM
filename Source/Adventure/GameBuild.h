#pragma once

// The project-wide compilation of a game: the build step (schuimmc --game, and later a DevKit)
// that turns a game's script sources into its one compiled program. Not part of the shipped
// runtime: it reads sources, which a game does not ship.
//
//   1. Discovery: the game resource's global scripts (role global, in listed order), then for
//      each listed room, in order, its room script (role room) and the script of each actor
//      placement's actor resource (role actor). Each source takes part once, whatever number of
//      rooms and placements refer to it; a source cannot have two roles. The resources are read
//      and validated with the engine's own loaders, so a broken resource fails the build.
//      Each room's actor placements are checked against their actor resources (their initial
//      animation and facing resolve), as RoomLibrary does at run time.
//      Discovery also collects the authored identities (GameSources::identities) and rejects two
//      entities with the same id.
//   2. Compilation: compileProject over all sources, with the adventure interface and the
//      authored identities as external symbols (Language.md, "Authored identifiers"), into one
//      linked program (Compiler.md, "Project compilation"). Every source is named by its asset
//      path, the identity resources refer to it by.
//   3. Relationships: every object a room script declares must be an object of each room using
//      that script. Each mismatch is a compile error at the declaration ("Room 'kitchen'
//      (Rooms/Kitchen.room.json) has no object 'coffee_mug'"), all of them in one run, so a
//      designer finds them before entering the room. (An actor script's role needs no check:
//      discovery gives it.) The runtime still checks the same when it loads a room.
//
//   who checks what:  the compiler, the language and types; the resource loaders, each resource;
//                     the game build, the relationships between resources and scripts; the
//                     runtime, defensively, what it loads.
//
// The library depends on the compiler and the resource loaders, never on graphics, audio or a
// live game; the compiler library itself depends on none of those.

#include "Adventure/CompiledAssets.h"
#include "Adventure/GameManifest.h"
#include "Adventure/GameResource.h"
#include "Adventure/GameResourceSources.h"
#include "Adventure/ItemResource.h"
#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Room/ActorResource.h"
#include "Room/RoomLibrary.h"
#include "Script/Compiler/Compiler.h"

#include <memory>
#include <optional>
#include <vector>

namespace schuimm::adventure {

// The participating sources of a game (step 1). The SourceFiles own the text the compile result
// refers to.
// A room of the game as discovery loaded it: its resource and its placements' actor resources
// (no images, textures or navigation).
struct GameRoom {
    AssetPath path;
    std::shared_ptr<const room::RoomResource> resource;
    std::vector<std::shared_ptr<const room::ActorResource>> actors; // actors[i] for resource->actors[i].
};

struct GameSources {
    GameResource game;
    std::vector<std::unique_ptr<script::SourceFile>> files;
    std::vector<script::ProjectSource> sources; // One per file, with its role.
    std::vector<GameRoom> rooms;                // In the game resource's order.
    std::vector<room::LoadedInterface> interfaces{};
    std::vector<std::shared_ptr<const ItemResource>> items{}; // In the game resource's order.
    // The authored identities, one per id: the actors, room objects, interfaces, interface
    // objects and items. The scripts name them directly (step 2).
    std::vector<script::ExternalSymbol> identities{};
};

// Errors: the locator's for a missing resource or source, the loaders' for an invalid one, and
// InvalidData for a source used in two roles or for two entities with the same id. Authored ids
// are unique in the whole game; the only exception is a recurring actor: placements in several
// rooms with the same id and the same actor resource are one identity. `sources`: where the game
// definition, items, rooms, interfaces, actors and animations come from (empty: the JSON files; a
// CompiledAssetCache's sources convert or reuse them, and every check of the build runs on what
// they return).
[[nodiscard]] Result<GameSources> discoverGameSources(const AssetLocator& locator, const AssetPath& game,
                                                      GameResourceSources sources = {});

struct GameBuild {
    GameSources sources;
    script::CompileResult result; // result.success and result.module: the game's program.
    // With compiled assets and a successful compilation: the runtime manifest written to the
    // compiled output (RuntimeManifest.h), its program entry hashing result.module's bytecode.
    std::optional<GameManifest> manifest{};
};

// Discovery, compilation and the relationship checks (steps 1 to 3). An Error for a discovery
// failure; compile and relationship errors are diagnostics in result (formatDiagnostics(result)
// prints them with their files), and result.success is false then. With `compiledAssets`, the
// game's resources are converted or reused through that cache (CompiledAssets.h; its report()
// counts them), a resource that does not convert is a discovery failure, and a successful
// compilation prepares the complete game beside the cache's output (CompiledAssetCache::prepare;
// an Error when it cannot). It is not published yet: the caller calls the cache's commit() once
// everything else it does with the build (writing the program file, say) has succeeded too, or
// abandon(). A build that fails in any way leaves the previous output as it was.
[[nodiscard]] Result<std::unique_ptr<GameBuild>> compileGame(const AssetLocator& locator, const AssetPath& game,
                                                             bool optimize = true,
                                                             CompiledAssetCache* compiledAssets = nullptr);

} // namespace schuimm::adventure

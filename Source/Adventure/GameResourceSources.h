#pragma once

// Where a game session takes its authored resources from (Milestone 5, Phase 2): the room
// layer's sources (actors, animations, rooms, interfaces: Room/ResourceSources.h) and the game's
// own, its definition and its items. Each is a function of the resource's logical *.json path; an
// empty one means the JSON. The runtime reads compiled resources with compiledGameResourceSources,
// the game build goes through its compiled asset cache (CompiledAssets.h).

#include "Adventure/GameResource.h"
#include "Adventure/ItemResource.h"
#include "Resource/AssetLocator.h"
#include "Room/ResourceSources.h"

namespace schuimm::adventure {

struct GameResourceSources : room::ResourceSources {
    GameDefinitionSource game;  // *.game.json
    ItemDefinitionSource items; // *.item.json
};

// Every kind from the compiled asset root `compiled` (room::compiledResourceSources, plus
// compiledGamePath and compiledItemPath of GameRecords.h), with no fallback to the JSON.
[[nodiscard]] GameResourceSources compiledGameResourceSources(AssetLocator compiled);

// The game definition `game` as decoded, before the session starts (a host needs its resolution
// and export settings to create the window): from its compiled record below a compiled root
// (`compiled`), or its JSON. Unresolved: nothing it refers to is read.
[[nodiscard]] Result<GameResource> readGameDefinition(const AssetLocator& root, const AssetPath& game, bool compiled);

} // namespace schuimm::adventure

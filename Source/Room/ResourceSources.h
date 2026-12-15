#pragma once

// Where the room layer takes its authored resources from (Milestone 5, Phase 2). Each source is
// a function of the resource's logical path (its authored *.json path, which identifies it in
// every mode); an empty one means the JSON loader. The runtime can read compiled resources
// instead (CompiledResources.h) and the game build its compiled asset cache
// (Adventure/CompiledAssets.h).

#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Room/ActorLibrary.h"
#include "Room/InterfaceResource.h"
#include "Room/RoomResource.h"

#include <functional>

namespace schuimm::room {

using RoomResourceSource = std::function<Result<RoomResource>(const AssetPath& room)>;
using InterfaceResourceSource = std::function<Result<InterfaceResource>(const AssetPath& scene)>;

// The actor library's sources (actors, spritesheets, animation resources, rigs, keyframe clips:
// ActorLibrary.h) and the scenes. An ActorLibrary takes the ActorLibrarySources part; the game's
// own kinds extend this in Adventure/GameResourceSources.h.
struct ResourceSources : ActorLibrarySources {
    RoomResourceSource rooms;           // Empty: loadRoomResource (decoded and its assets verified).
    InterfaceResourceSource interfaces; // Empty: loadInterfaceResource.

    [[nodiscard]] Result<RoomResource> loadRoom(const AssetLocator& locator, const AssetPath& room) const;
    [[nodiscard]] Result<InterfaceResource> loadInterface(const AssetLocator& locator, const AssetPath& scene) const;
};

} // namespace schuimm::room

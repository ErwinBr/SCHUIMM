#include "Room/ResourceSources.h"

#include "Room/RoomResourceLoader.h"

namespace schuimm::room {

Result<RoomResource> ResourceSources::loadRoom(const AssetLocator& locator, const AssetPath& room) const
{
    return rooms ? rooms(room) : loadRoomResource(locator, room);
}

Result<InterfaceResource> ResourceSources::loadInterface(const AssetLocator& locator, const AssetPath& scene) const
{
    return interfaces ? interfaces(scene) : loadInterfaceResource(locator, scene);
}

} // namespace schuimm::room

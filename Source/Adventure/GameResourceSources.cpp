#include "Adventure/GameResourceSources.h"

#include "Adventure/GameRecords.h"
#include "Room/CompiledResources.h"

#include <utility>

namespace schuimm::adventure {

GameResourceSources compiledGameResourceSources(AssetLocator compiled)
{
    GameResourceSources sources;
    static_cast<room::ResourceSources&>(sources) = room::compiledResourceSources(compiled);
    sources.game = [compiled](const AssetPath& game) {
        return room::readCompiledResource(compiled, game, compiledGamePath(game), maxCompiledGameBytes, "compiled game",
                                          "JSON", decodeGameRecord);
    };
    sources.items = [compiled = std::move(compiled)](const AssetPath& item) {
        return room::readCompiledResource(compiled, item, compiledItemPath(item), maxCompiledGameBytes, "compiled item",
                                          "JSON", decodeItemRecord);
    };
    return sources;
}

} // namespace schuimm::adventure

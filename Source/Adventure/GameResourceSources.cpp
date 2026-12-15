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

Result<GameResource> readGameDefinition(const AssetLocator& root, const AssetPath& game, bool compiled)
{
    if (compiled) return compiledGameResourceSources(root).game(game);
    auto bytes = root.readBytes(game, maxGameDefinitionBytes);
    if (!bytes) return std::unexpected(bytes.error());
    return decodeGameResource(*bytes, game.view());
}

} // namespace schuimm::adventure

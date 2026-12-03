#pragma once

#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Room/SpeechStyle.h"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace schuimm {
struct ImageInfo;
template <typename T> class ResourceCache;
}

namespace schuimm::adventure {

struct ItemResource {
    std::string id;
    std::string name;
    AssetPath sprite;
    Vec2 hotspot;
    Extent2D size;
    std::optional<AssetPath> script;
    room::SpeechStyle speech{};
    bool pauseable = true; // Whether the item's handlers freeze while the game is paused.
};

[[nodiscard]] Result<ItemResource> loadItemResource(const AssetLocator& locator, const AssetPath& asset,
                                                    ResourceCache<ImageInfo>& images);
[[nodiscard]] Result<std::vector<std::shared_ptr<const ItemResource>>> loadGameItems(
    const AssetLocator& locator, std::span<const AssetPath> items);

} // namespace schuimm::adventure

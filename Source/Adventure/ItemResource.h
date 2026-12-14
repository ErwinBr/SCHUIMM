#pragma once

#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Room/ActorLibrary.h"
#include "Room/ObjectAnimation.h"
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

namespace schuimm::room { class ActorLibrary; }

namespace schuimm::adventure {

// An inventory item: a static sprite (`sprite`, with `hotspot` and the image's `size`), or
// animations like a room object's (`animations`: each frame's pivot is the hotspot and its
// source rectangle the size; `sprite` empty and `hotspot`/`size` unused).
struct ItemResource {
    std::string id;
    std::string name;
    std::optional<AssetPath> sprite;
    Vec2 hotspot;
    Extent2D size;
    std::shared_ptr<const room::ObjectAnimationSet> animations;
    std::optional<AssetPath> script;
    room::SpeechStyle speech{};
    bool pauseable = true; // Whether the item's handlers freeze while the game is paused.
    Vec2 scale{1.0f, 1.0f}; // The manual scale the item starts with ("scale": a number or [x, y]).
};

[[nodiscard]] Result<ItemResource> loadItemResource(const AssetLocator& locator, const AssetPath& asset,
                                                    ResourceCache<ImageInfo>& images, room::ActorLibrary& animations);
// The game's items; their animation resources come from `animationSources` (empty: the JSON
// loaders; room/ActorLibrary.h).
[[nodiscard]] Result<std::vector<std::shared_ptr<const ItemResource>>> loadGameItems(
    const AssetLocator& locator, std::span<const AssetPath> items, room::AnimationSources animationSources = {});

} // namespace schuimm::adventure

#pragma once

#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Room/ActorLibrary.h"
#include "Room/ObjectAnimation.h"
#include "Room/RoomResource.h"
#include "Room/SpeechStyle.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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

// An item resource as authored (*.item.json), validated and normalized (the name defaults to the
// id) but not yet resolved: what the JSON decoder and a compiled item (GameRecords.h) produce.
// Exactly one of `sprite` and `animation`; an animated item has no `hotspot`.
struct ItemDefinition {
    std::string id;
    std::string name;
    std::optional<AssetPath> sprite;
    std::optional<Vec2> hotspot; // Default: the centre of the sprite's image.
    std::optional<room::ObjectAnimationConfig> animation;
    std::optional<AssetPath> script;
    room::SpeechStyle speech;
    bool pauseable = true;
    Vec2 scale{1.0f, 1.0f};

    friend bool operator==(const ItemDefinition&, const ItemDefinition&) = default;
};

// Where an item's definition comes from; empty: its JSON (decodeItemDefinition).
using ItemDefinitionSource = std::function<Result<ItemDefinition>(const AssetPath& item)>;

[[nodiscard]] Result<ItemDefinition> decodeItemDefinition(std::span<const std::byte> data, std::string_view sourceName);

// The definition of `asset` from `source` (or its JSON, at most 1 MiB), resolved: the sprite's
// image size and the hotspot inside it, or the animation resources and their clips.
[[nodiscard]] Result<ItemResource> loadItemResource(const AssetLocator& locator, const AssetPath& asset,
                                                    ResourceCache<ImageInfo>& images, room::ActorLibrary& animations,
                                                    const ItemDefinitionSource& source = {});
// The game's items: their definitions from `items` (empty: the JSON), their animation resources
// from `librarySources` (empty: the JSON loaders; room/ActorLibrary.h).
[[nodiscard]] Result<std::vector<std::shared_ptr<const ItemResource>>> loadGameItems(
    const AssetLocator& locator, std::span<const AssetPath> items, room::ActorLibrarySources librarySources = {},
    const ItemDefinitionSource& source = {});

} // namespace schuimm::adventure

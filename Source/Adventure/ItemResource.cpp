#include "Adventure/ItemResource.h"

#include "Resource/ResourceName.h"
#include "Room/ActorLibrary.h"
#include "Room/AnimationEndLoader.h"
#include "Room/AppearanceLoader.h"
#include "Room/SpeechStyleLoader.h"

#include "Core/Common/StringBuilder.h"
#include "Resource/Image/ImageLoader.h"
#include "Resource/Json/JsonDecoder.h"
#include "Resource/ResourceCache.h"

#include <map>

namespace schuimm::adventure {
namespace {

using json::Json;

class Decoder : public json::Decoder {
public:
    using json::Decoder::Decoder;

    Result<ItemDefinition> decodeRoot(const Json& root) const
    {
        int version = 0;
        SCHUIMM_JSON_TRY(readVersion(root, "item resource", 1, 1, version));
        SCHUIMM_JSON_TRY(onlyKnown(root, "", {"version", "id", "name", "sprite", "hotspot", "animation_resources", "animations",
                                               "default_animation", "channels", "script", "speech", "pauseable",
                                               "scale"}));
        ItemDefinition item;
        const Json* field = nullptr;
        SCHUIMM_JSON_TRY(required(root, "", "id", field));
        SCHUIMM_JSON_TRY(readIdentifier(*field, "id", item.id));
        item.name = item.id;
        if (const Json* name = optional(root, "name")) {
            SCHUIMM_JSON_TRY(readString(*name, "name", item.name));
        }
        // Artwork: a sprite or animations, like a room object's.
        const bool animated = optional(root, "animation_resources") != nullptr || optional(root, "animations") != nullptr ||
                              optional(root, "default_animation") != nullptr || optional(root, "channels") != nullptr;
        if (const Json* sprite = optional(root, "sprite")) {
            if (animated) {
                return fail("sprite", "an item has either a static sprite or animations "
                                      "(animation_resources, animations, default_animation), not both");
            }
            SCHUIMM_JSON_TRY(readAssetPath(*sprite, "sprite", item.sprite));
        } else if (animated) {
            if (optional(root, "hotspot") != nullptr) {
                return fail("hotspot", "an animated item takes its hotspot from the pivot of each animation frame");
            }
            SCHUIMM_JSON_TRY(room::readObjectAnimation(*this, root, "", item.animation.emplace()));
        } else {
            return fail("", "an item needs artwork: a sprite or animations (animation_resources, animations, default_animation)");
        }
        if (const Json* hotspot = optional(root, "hotspot")) {
            item.hotspot.emplace();
            SCHUIMM_JSON_TRY(readPoint(*hotspot, "hotspot", *item.hotspot));
        }
        if (const Json* script = optional(root, "script")) {
            SCHUIMM_JSON_TRY(readAssetPath(*script, "script", item.script));
            if (item.script->extension() != ".sch") return fail("script", "must name a script source (.sch)");
        }
        if (const Json* speech = optional(root, "speech")) {
            SCHUIMM_JSON_TRY(room::readSpeechStyle(*this, *speech, "speech", false, item.speech));
        }
        if (const Json* pauseable = optional(root, "pauseable")) {
            SCHUIMM_JSON_TRY(readBool(*pauseable, "pauseable", item.pauseable));
        }
        if (const Json* scale = optional(root, "scale")) {
            SCHUIMM_JSON_TRY(room::readManualScale(*this, *scale, "scale", item.scale));
        }
        return item;
    }
};

} // namespace

Result<ItemDefinition> decodeItemDefinition(std::span<const std::byte> data, std::string_view sourceName)
{
    if (!hasResourceSuffix(sourceName, ".item.json"))
        return makeError(ErrorCode::InvalidData, std::string(sourceName) + ": expected a .item.json filename");
    const Decoder decoder(sourceName);
    return json::decodeDocument<ItemDefinition>(decoder, data, [&decoder](const Json& root) { return decoder.decodeRoot(root); });
}

Result<ItemResource> loadItemResource(const AssetLocator& locator, const AssetPath& asset,
                                      ResourceCache<ImageInfo>& images, room::ActorLibrary& animations,
                                      const ItemDefinitionSource& source)
{
    const auto definition = [&]() -> Result<ItemDefinition> {
        if (source) return source(asset);
        auto bytes = locator.readBytes(asset, 1u << 20);
        if (!bytes) return makeError(bytes.error().code, concat(asset.view(), ": ", bytes.error().message));
        return decodeItemDefinition(*bytes, asset.view());
    }();
    if (!definition) return std::unexpected(definition.error());
    if (definition->animation) {
        const room::AnimationLoader load = [&animations](const AssetPath& path) { return animations.loadAnimation(path); };
        auto set = room::resolveObjectAnimations(*definition->animation, load);
        if (!set) return makeError(set.error().code, concat(asset.view(), ": ", set.error().message));
        return ItemResource{definition->id, definition->name, std::nullopt, {}, {}, std::move(*set),
                            definition->script, definition->speech, definition->pauseable, definition->scale};
    }
    auto image = images.load(ResourceId<ImageInfo>(*definition->sprite));
    if (!image) {
        return makeError(image.error().code, concat(asset.view(), ": sprite: ", image.error().message));
    }
    const float width = static_cast<float>((*image)->size.width);
    const float height = static_cast<float>((*image)->size.height);
    const Vec2 hotspot = definition->hotspot.value_or(Vec2{width * 0.5f, height * 0.5f});
    if (hotspot.x < 0 || hotspot.y < 0 || hotspot.x >= width || hotspot.y >= height) {
        return makeError(ErrorCode::InvalidData, concat(asset.view(), ": hotspot: must lie inside its ",
                                                        (*image)->size.width, "x", (*image)->size.height, " image"));
    }
    return ItemResource{definition->id, definition->name, *definition->sprite, hotspot, (*image)->size, nullptr,
                        definition->script, definition->speech, definition->pauseable, definition->scale};
}

Result<std::vector<std::shared_ptr<const ItemResource>>> loadGameItems(const AssetLocator& locator,
                                                                      std::span<const AssetPath> items,
                                                                      room::ActorLibrarySources librarySources,
                                                                      const ItemDefinitionSource& source)
{
    ResourceCache<ImageInfo> images(locator, loadImageInfo);
    room::ActorLibrary animations(locator, std::move(librarySources));
    std::map<std::string_view, std::size_t, std::less<>> ids;
    std::vector<std::shared_ptr<const ItemResource>> resources;
    resources.reserve(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        auto item = loadItemResource(locator, items[i], images, animations, source);
        if (!item) return std::unexpected(item.error());
        auto resource = std::make_shared<const ItemResource>(std::move(*item));
        const auto [first, inserted] = ids.try_emplace(resource->id, i);
        if (!inserted) {
            return makeError(ErrorCode::InvalidData, concat(items[i].view(), ": duplicate item id '", resource->id,
                                                            "' already declared by ", items[first->second].view()));
        }
        resources.push_back(std::move(resource));
    }
    return resources;
}

} // namespace schuimm::adventure

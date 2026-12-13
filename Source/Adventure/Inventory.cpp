#include "Adventure/Inventory.h"

#include "Adventure/AdventureContext.h"
#include "Adventure/InterfaceScene.h"
#include "Core/Common/StringBuilder.h"
#include "Room/RoomInstance.h"
#include "Room/RoomLibrary.h"
#include "Script/Runtime/EntityHandles.h"

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace schuimm::adventure {

namespace {

// An item starts with its resource's manual scale (opacity and tint as default).
room::Appearance startAppearance(const ItemResource& resource)
{
    room::Appearance appearance;
    appearance.scale = resource.scale;
    return appearance;
}

} // namespace

Status Inventory::initialize(std::span<const std::shared_ptr<const ItemResource>> resources,
                             const std::shared_ptr<script::GlobalState>& globals, room::RoomLibrary& assets)
{
    std::vector<ItemInstance> instances;
    instances.reserve(resources.size());
    for (const auto& resource : resources) {
        const auto handle = script::allocateEntityHandle();
        std::shared_ptr<script::BehaviourInstance> state;
        if (resource->script) {
            using script::BehaviourKind;
            const auto behaviour = globals->program()->findBehaviour(BehaviourKind::Item, resource->script->view());
            if (!behaviour) {
                return makeError(ErrorCode::InvalidData, concat("Item '", resource->id, "' requires an 'item:' declaration in '",
                                                                resource->script->view(), "'. Recompile the game."));
            }
            auto instance = script::BehaviourInstance::create(globals, *behaviour, script::Value::fromItem(handle));
            if (!instance) return std::unexpected(instance.error());
            state = std::move(*instance);
        }
        if (resource->animations) {
            // Every image its frames use, for picking; each frame's rectangle lies inside it.
            std::map<AssetPath, std::shared_ptr<const room::AlphaMask>> masks;
            for (const auto& [path, animations] : resource->animations->resources) {
                for (const auto& clip : animations->clips) {
                    for (const auto& frame : clip.frames) {
                        const AssetPath& image = frame.sprite.image;
                        if (!masks.contains(image)) {
                            auto mask = assets.loadAlphaMask(image);
                            if (!mask) return std::unexpected(mask.error());
                            masks.emplace(image, std::move(*mask));
                        }
                        const Extent2D size = masks.at(image)->size();
                        const RectI& source = frame.sprite.source;
                        if (source.x + source.width > size.width || source.y + source.height > size.height) {
                            return makeError(ErrorCode::InvalidData, concat("item '", resource->id, "': animation source rectangle exceeds '",
                                                                            image.view(), "'"));
                        }
                    }
                }
            }
            instances.push_back({.resource = resource, .handle = handle, .behaviour = std::move(state),
                                 .name = resource->name, .pauseable = resource->pauseable,
                                 .appearance = startAppearance(*resource),
                                 .animation = room::ArtworkAnimation(resource->animations), .masks = std::move(masks)});
            continue;
        }
        auto mask = assets.loadAlphaMask(*resource->sprite);
        if (!mask) return std::unexpected(mask.error());
        if ((*mask)->size() != resource->size) return makeError(ErrorCode::InvalidData, "item image size changed while loading");
        instances.push_back({.resource = resource, .handle = handle, .behaviour = std::move(state),
                             .name = resource->name, .pauseable = resource->pauseable,
                             .appearance = startAppearance(*resource), .mask = std::move(*mask)});
    }
    items_ = std::move(instances);
    contents_.clear();
    changed_ = false;
    return {};
}

ItemInstance* Inventory::find(std::string_view id) noexcept
{
    const auto found = std::ranges::find_if(items_, [id](const ItemInstance& item) { return item.resource->id == id; });
    return found == items_.end() ? nullptr : &*found;
}

ItemInstance* Inventory::find(script::ObjectRef handle) noexcept
{
    // Items are stored in allocation order and handles are strictly increasing.
    const auto found = std::ranges::lower_bound(items_, handle.id, {}, [](const ItemInstance& item) {
        return item.handle.id;
    });
    return found != items_.end() && found->handle == handle ? &*found : nullptr;
}

Result<ItemInstance*> Inventory::resolve(const script::Value& item)
{
    if (!item.is(script::ScriptType::Item)) {
        return makeError(ErrorCode::InvalidArgument, "expected an inventory item reference");
    }
    if (item.asReference().isNull()) return makeError(ErrorCode::InvalidArgument, "the item reference is null");
    if (auto* instance = find(item.asReference())) return instance;
    return makeError(ErrorCode::NotFound, concat(script::toDisplayString(item), " has expired: it is not in this game session"));
}

bool Inventory::contains(script::ObjectRef handle) const noexcept
{
    return std::ranges::find(contents_, handle) != contents_.end();
}

void Inventory::add(script::ObjectRef handle)
{
    if (!contains(handle)) {
        contents_.push_back(handle);
        changed_ = true;
    }
}

void Inventory::remove(script::ObjectRef handle)
{
    if (std::erase(contents_, handle) != 0) changed_ = true;
}

Status Inventory::replace(std::span<const script::Value> items)
{
    std::unordered_set<std::uint64_t> seen;
    seen.reserve(items.size());
    std::vector<script::ObjectRef> replacement;
    replacement.reserve(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        auto resolved = resolve(items[i]);
        if (!resolved) {
            return makeError(resolved.error().code, concat("Inventory index ", i, ": ", resolved.error().message));
        }
        const auto handle = (*resolved)->handle;
        if (!seen.insert(handle.id).second) {
            return makeError(ErrorCode::InvalidArgument, concat("Inventory index ", i, ": duplicate item '",
                                                               (*resolved)->resource->id, "'"));
        }
        replacement.push_back(handle);
    }
    if (contents_ != replacement) {
        contents_ = std::move(replacement);
        changed_ = true;
    }
    return {};
}

void Inventory::setName(ItemInstance& item, std::string_view name)
{
    if (item.name == name) return;
    item.name = name;
    if (contains(item.handle)) changed_ = true;
}

bool Inventory::takeChange() noexcept { return std::exchange(changed_, false); }

void Inventory::detachScene(script::ObjectRef scene) noexcept
{
    for (ItemInstance& item : items_) {
        if (item.scene != scene) continue;
        item.scene = {};
        item.position = {};
        item.visible = true;
    }
}

std::vector<ItemInstance*> Inventory::presentedItems(script::ObjectRef scene)
{
    std::vector<ItemInstance*> result;
    for (const auto handle : contents_) {
        if (auto* item = find(handle); item != nullptr && item->visible && item->scene == scene) result.push_back(item);
    }
    return result;
}

std::optional<room::RoomSprite> ItemInstance::spriteAt(Vec2 hotspotPosition) const
{
    std::optional<room::RoomSprite> shown;
    if (isAnimated()) {
        shown = animation.frameSprite(hotspotPosition);
    } else {
        const auto size = resource->size;
        const auto topLeft = hotspotPosition - resource->hotspot;
        shown = room::RoomSprite{*resource->sprite, {0, 0, size.width, size.height},
                                 {topLeft.x, topLeft.y, static_cast<float>(size.width), static_cast<float>(size.height)}, false,
                                 nullptr};
    }
    // Scaled about the hotspot: in an interface, and as the cursor on the pointer.
    if (shown) shown->destination = room::scaledAbout(shown->destination, hotspotPosition, appearance.scale);
    return shown;
}

bool ItemInstance::covers(const room::RoomSprite& shown, Vec2 point) const
{
    return isAnimated() ? room::sceneSpriteCovers(shown, point, masks) : room::sceneSpriteCovers(shown, point, *mask);
}

Status ItemInstance::prepareTexture(TextureCache& cache)
{
    if (isAnimated()) {
        if (textures) return {};
        room::SceneArtwork artwork;
        artwork.objectAnimations.push_back(resource->animations);
        auto prepared = room::RoomTextures::prepareScene(cache, artwork);
        if (!prepared) return std::unexpected(prepared.error());
        textures = std::make_shared<const room::RoomTextures>(std::move(*prepared));
        return {};
    }
    if (texture) return {};
    auto loaded = cache.load(ResourceId<Image>(*resource->sprite));
    if (!loaded) return std::unexpected(loaded.error());
    if ((*loaded)->size() != resource->size) return makeError(ErrorCode::InvalidData, "item texture size differs from its artwork");
    texture = std::move(*loaded);
    return {};
}

const Texture* ItemInstance::textureOf(const room::RoomSprite& shown) const
{
    if (!isAnimated()) return texture.get();
    return textures != nullptr && shown.image ? textures->find(*shown.image) : nullptr;
}

void Inventory::updateAnimations(std::uint64_t flicks, const std::function<bool(const ItemInstance&)>& frozen) noexcept
{
    for (ItemInstance& item : items_) {
        if (item.isAnimated() && !frozen(item)) item.animation.update(flicks, reporter(item));
    }
}

Result<script::DispatchResult> Inventory::dispatch(const ItemInstance& item, std::string_view event,
                                                    std::vector<script::Value> arguments,
                                                    script::CompletionRef completion)
{
    if (!item.behaviour) return script::DispatchResult{};
    return host_.dispatch(item.behaviour, event, std::move(arguments), owner_, std::move(completion), item.handle.id);
}

void AdventureContext::addInventoryNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    using script::NativeContext;
    using script::NativeResult;
    using script::ScriptType;
    using script::Value;
    using Arguments = std::span<const Value>;
    natives["get_item"] = [this](NativeContext&, Arguments args) {
        const auto* item = inventory_ != nullptr ? inventory_->find(args[0].asString()) : nullptr;
        return NativeResult::returnValue(Value::fromItem(item != nullptr ? item->handle : script::ObjectRef{}));
    };
    const auto narrow = [this](ScriptType type) {
        return [this, type](NativeContext&, Arguments args) {
            const auto& ref = args[0];
            return NativeResult::returnValue(ref.is(type) && resolve(ref, true) ? ref : script::Program::nullValue(type));
        };
    };
    natives["as_actor"] = narrow(ScriptType::Actor);
    natives["as_object"] = narrow(ScriptType::Object);
    natives["as_item"] = narrow(ScriptType::Item);
    natives["as_layer"] = narrow(ScriptType::Layer);

    natives["get_name"] = [this](NativeContext&, Arguments args) {
        const auto entity = resolve(args[0]);
        if (!entity) return NativeResult::error(entity.error().message);
        const auto& name = entity->item != nullptr ? entity->item->name
                           : entity->actor != nullptr ? entity->actor->name() : entity->object->name();
        return NativeResult::returnValue(Value::fromString(name));
    };
    natives["set_name"] = [this](NativeContext&, Arguments args) {
        const auto entity = resolve(args[0]);
        if (!entity) return NativeResult::error(entity.error().message);
        const auto name = args[1].asString();
        if (entity->item != nullptr) {
            inventory_->setName(*entity->item, name);
        } else if (entity->actor != nullptr) {
            entity->actor->setName(name);
        } else {
            entity->object->setName(name);
        }
        return NativeResult::returnValue();
    };

    natives["set_interface"] = [this](NativeContext&, Arguments args) {
        auto item = resolveItem(args[0]);
        if (!item) return NativeResult::error(item.error().message);
        const auto handle = args[1].asReference();
        if (!handle.isNull()) {
            const auto scene = resolveInterface(args[1]);
            if (!scene) return NativeResult::error(scene.error().message);
        }
        (*item)->scene = handle;
        return NativeResult::returnValue();
    };

    const auto changePossession = [this](void (Inventory::*operation)(script::ObjectRef)) {
        return [this, operation](NativeContext&, Arguments args) {
            const auto item = resolveItem(args[0]);
            if (!item) return NativeResult::error(item.error().message);
            (inventory_->*operation)((*item)->handle);
            return NativeResult::returnValue();
        };
    };
    natives["add_inventory"] = changePossession(&Inventory::add);
    natives["remove_inventory"] = changePossession(&Inventory::remove);
    natives["has_inventory"] = [this](NativeContext&, Arguments args) {
        const auto item = resolveItem(args[0]);
        if (!item) return NativeResult::error(item.error().message);
        return NativeResult::returnValue(Value::fromBool(inventory_->contains((*item)->handle)));
    };
    natives["get_inventory_count"] = [this](NativeContext&, Arguments) {
        if (inventory_ == nullptr) return NativeResult::error("there is no game-session inventory");
        return NativeResult::returnValue(Value::fromInt(static_cast<std::int64_t>(inventory_->contents().size())));
    };
    natives["get_inventory_item"] = [this](NativeContext&, Arguments args) {
        if (inventory_ == nullptr) return NativeResult::error("there is no game-session inventory");
        const auto contents = inventory_->contents();
        const std::int64_t index = args[0].asInt();
        if (index < 0 || static_cast<std::uint64_t>(index) >= contents.size()) {
            return NativeResult::error(concat("Inventory index ", index, " out of bounds for length ", contents.size()));
        }
        return NativeResult::returnValue(Value::fromItem(contents[static_cast<std::size_t>(index)]));
    };
    natives["get_inventory"] = [this](NativeContext&, Arguments) {
        if (inventory_ == nullptr) return NativeResult::error("there is no game-session inventory");
        std::vector<Value> values;
        values.reserve(inventory_->contents().size());
        for (const auto handle : inventory_->contents()) values.push_back(Value::fromItem(handle));
        return NativeResult::returnValue(Value::fromArray(ScriptType::Item, std::move(values)));
    };
    natives["set_inventory"] = [this](NativeContext&, Arguments args) {
        if (inventory_ == nullptr) return NativeResult::error("there is no game-session inventory");
        const auto status = inventory_->replace(args[0].asArray().values());
        return status ? NativeResult::returnValue() : NativeResult::error(status.error().message);
    };
}

} // namespace schuimm::adventure

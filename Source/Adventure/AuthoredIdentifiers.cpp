// Authored identifiers: the external symbols of a game program (Language.md, "Authored
// identifiers"). The game build declares one per authored identity (GameBuild.cpp); the program
// reads them with LoadExternal, which ends here.

#include "Adventure/AdventureContext.h"
#include "Adventure/InterfaceScene.h"
#include "Adventure/Inventory.h"
#include "Core/Common/StringBuilder.h"

namespace schuimm::adventure {

namespace {

using script::ScriptType;

constexpr std::array<ScriptType, 6> externalTypes{ScriptType::Actor, ScriptType::Object, ScriptType::Item,
                                                  ScriptType::Interface, ScriptType::Room, ScriptType::Layer};

std::size_t tableIndex(ScriptType type) noexcept
{
    switch (type) {
    case ScriptType::Actor: return 0;
    case ScriptType::Object: return 1;
    case ScriptType::Item: return 2;
    case ScriptType::Room: return 4;
    case ScriptType::Layer: return 5;
    default: return 3; // Interface (bindExternals registers only these six types).
    }
}

script::Value referenceValue(ScriptType type, script::ObjectRef handle) noexcept
{
    switch (type) {
    case ScriptType::Actor: return script::Value::fromActor(handle);
    case ScriptType::Object: return script::Value::fromObject(handle);
    case ScriptType::Item: return script::Value::fromItem(handle);
    case ScriptType::Room: return script::Value::fromRoom(handle);
    case ScriptType::Layer: return script::Value::fromLayer(handle);
    default: return script::Value::fromInterface(handle);
    }
}

} // namespace

Status AdventureContext::bindExternals(script::NativeRegistry& registry, std::function<bool()> inSession)
{
    for (const ScriptType type : externalTypes) {
        script::ExternalResolver resolver;
        resolver.slot = [this, type](std::string_view id) -> Result<std::uint32_t> { return externalSlot(type, id); };
        resolver.load = [this, type, inSession](std::uint32_t slot) {
            return inSession() ? loadExternal(type, slot) : referenceValue(type, {});
        };
        if (auto status = registry.bindExternals(type, std::move(resolver)); !status) return status;
    }
    return {};
}

std::uint32_t AdventureContext::externalSlot(ScriptType type, std::string_view id)
{
    ExternalTable& table = externals_[tableIndex(type)];
    const std::string key(id);
    if (const auto found = table.slots.find(key); found != table.slots.end()) return found->second;
    const auto slot = static_cast<std::uint32_t>(table.ids.size());
    table.ids.push_back(key);
    table.handles.push_back(findAuthored(type, id));
    table.slots.emplace(key, slot);
    return slot;
}

script::Value AdventureContext::loadExternal(ScriptType type, std::uint32_t slot) const
{
    const ExternalTable& table = externals_[tableIndex(type)];
    return referenceValue(type, slot < table.handles.size() ? table.handles[slot] : script::ObjectRef{});
}

void AdventureContext::refreshExternals()
{
    for (const ScriptType type : externalTypes) {
        ExternalTable& table = externals_[tableIndex(type)];
        for (std::size_t slot = 0; slot < table.ids.size(); ++slot) table.handles[slot] = findAuthored(type, table.ids[slot]);
    }
}

script::ObjectRef AdventureContext::findAuthored(ScriptType type, std::string_view id) const
{
    switch (type) {
    case ScriptType::Actor:
        if (room_ != nullptr) {
            if (const auto* actor = room_->actor(id)) return actor->handle();
        }
        return {};
    case ScriptType::Object:
        if (room_ != nullptr) {
            if (const auto* object = room_->object(id)) return object->handle();
        }
        if (interfaces_ != nullptr) {
            for (const auto& scene : *interfaces_) {
                if (const auto* object = scene->object(id)) return object->handle();
            }
        }
        return {};
    case ScriptType::Layer:
        if (room_ != nullptr) {
            if (const auto* layer = room_->layer(id)) return layer->handle();
        }
        if (interfaces_ != nullptr) {
            for (const auto& scene : *interfaces_) {
                if (const auto* layer = scene->layer(id)) return layer->handle();
            }
        }
        return {};
    case ScriptType::Item:
        if (inventory_ != nullptr) {
            if (const auto* item = inventory_->find(id)) return item->handle;
        }
        return {};
    case ScriptType::Room:
        // A room is an authored definition: it resolves whether or not it is entered.
        if (const SessionRoom* room = findRoom(id)) return room->handle;
        return {};
    default:
        if (const auto* scene = findInterface(id)) return scene->handle();
        return {};
    }
}

const AdventureContext::SessionRoom* AdventureContext::findRoom(script::ObjectRef handle) const noexcept
{
    if (handle.isNull()) return nullptr;
    for (const SessionRoom& room : rooms_) {
        if (room.handle == handle) return &room;
    }
    return nullptr;
}

const AdventureContext::SessionRoom* AdventureContext::findRoom(std::string_view id) const noexcept
{
    for (const SessionRoom& room : rooms_) {
        if (room.id == id) return &room;
    }
    return nullptr;
}

const AdventureContext::SessionRoom* AdventureContext::findRoomByPath(const AssetPath& path) const noexcept
{
    for (const SessionRoom& room : rooms_) {
        if (room.path == path) return &room;
    }
    return nullptr;
}

} // namespace schuimm::adventure

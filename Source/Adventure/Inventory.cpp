#include "Adventure/Inventory.h"

#include "Adventure/AdventureContext.h"
#include "Core/Common/StringBuilder.h"
#include "Script/Runtime/EntityHandles.h"

#include <algorithm>
#include <unordered_set>

namespace schuimm::adventure {

Status Inventory::initialize(std::span<const std::shared_ptr<const ItemResource>> resources,
                             const std::shared_ptr<script::GlobalState>& globals)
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
        instances.push_back({resource, handle, std::move(state), resource->name});
    }
    items_ = std::move(instances);
    contents_.clear();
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
    if (!contains(handle)) contents_.push_back(handle);
}

void Inventory::remove(script::ObjectRef handle)
{
    std::erase(contents_, handle);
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
    contents_ = std::move(replacement);
    return {};
}

Result<script::DispatchResult> Inventory::dispatch(const ItemInstance& item, std::string_view event,
                                                    std::vector<script::Value> arguments,
                                                    script::CompletionRef completion)
{
    if (!item.behaviour) return script::DispatchResult{};
    return host_.dispatch(item.behaviour, event, std::move(arguments), owner_, std::move(completion));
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
            return NativeResult::returnValue(ref.is(type) && resolve(ref) ? ref : script::Program::nullValue(type));
        };
    };
    natives["as_actor"] = narrow(ScriptType::Actor);
    natives["as_object"] = narrow(ScriptType::Object);
    natives["as_item"] = narrow(ScriptType::Item);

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
            entity->item->name = name;
        } else if (entity->actor != nullptr) {
            entity->actor->setName(name);
        } else {
            entity->object->setName(name);
        }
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

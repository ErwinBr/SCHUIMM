// Game pausing (Adventure.md, "Game pausing"): the session's pause state, the pause keys of
// adventure instances and the pause natives.

#include "Adventure/AdventureContext.h"
#include "Adventure/GameAudio.h"
#include "Adventure/InterfaceScene.h"
#include "Adventure/Inventory.h"
#include "Core/Common/StringBuilder.h"
#include "Script/Runtime/ScriptScheduler.h"

namespace schuimm::adventure {

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

} // namespace

bool AdventureContext::isPauseable(script::PauseKey key) const
{
    if (room_ != nullptr) {
        if (key == room_->pauseKey()) return room_->pauseable();
        for (const room::ActorInstance& actor : room_->actors()) {
            if (actor.handle().id == key) return actor.pauseable();
        }
        for (const room::RoomObject& object : room_->objects()) {
            if (object.handle().id == key) return room_->isPauseable(object);
        }
    }
    if (interfaces_ != nullptr) {
        for (const auto& scene : *interfaces_) {
            if (scene->handle().id == key) return scene->pauseable();
            for (const room::RoomObject& object : scene->objects()) {
                if (object.handle().id == key) return scene->isPauseable(object);
            }
        }
    }
    if (inventory_ != nullptr) {
        if (const ItemInstance* item = inventory_->find(script::ObjectRef{key})) return item->pauseable;
    }
    return true; // Unknown (e.g. a destroyed entity's): pauseable.
}

script::PauseKey AdventureContext::roomPauseKey() const noexcept
{
    return room_ != nullptr ? room_->pauseKey() : script::pauseKeyGlobal;
}

script::PauseContext AdventureContext::callerPause(const NativeContext& context) const
{
    if (context.scheduler != nullptr) {
        if (const auto pause = context.scheduler->pauseContext(context.coroutine)) return *pause;
    }
    return {};
}

bool AdventureContext::keyPauseable(script::PauseKey key) const
{
    if (key == script::pauseKeyGlobal) return true;
    if (key == script::pauseKeyGlobalUnpauseable) return false;
    return isPauseable(key);
}

void AdventureContext::addPauseNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    natives["pause_game"] = [this](NativeContext&, Arguments) {
        gamePaused_ = true;
        if (audio_ != nullptr) audio_->syncFrozen(); // Voices are held from the call on.
        return NativeResult::returnValue();
    };
    natives["resume_game"] = [this](NativeContext&, Arguments) {
        gamePaused_ = false;
        if (audio_ != nullptr) audio_->syncFrozen();
        return NativeResult::returnValue();
    };
    natives["is_game_paused"] = [this](NativeContext&, Arguments) { return NativeResult::returnValue(Value::fromBool(gamePaused_)); };

    // The target of set_pauseable/is_pauseable: the room must be the active one; an entity or
    // interface reference follows resolve(); a coroutine that has ended is not an error.
    const auto pauseable = [this](NativeContext& context, const Value& target, std::optional<bool> value) -> NativeResult {
        using script::ScriptType;
        if (target.is(ScriptType::Coroutine)) {
            if (context.scheduler == nullptr) return NativeResult::error("no scheduler");
            const script::CoroutineHandle handle = target.asCoroutine();
            if (value) {
                (void)context.scheduler->setPauseOverride(handle, *value); // Ended: nothing to change.
                return NativeResult::returnValue();
            }
            return NativeResult::returnValue(Value::fromBool(context.scheduler->isPauseable(handle).value_or(false)));
        }
        if (target.is(ScriptType::Room)) {
            const script::ObjectRef handle = target.asReference();
            if (handle.isNull()) return NativeResult::error("the room reference is null");
            const SessionRoom* entered = findRoom(handle);
            if (entered == nullptr) return NativeResult::error("the room reference is not a room of this game session");
            if (room_ == nullptr || handle != currentRoom_) {
                return NativeResult::error(concat("the room '", entered->id, "' is not the active room"));
            }
            if (value) room_->setPauseable(*value);
            return value ? NativeResult::returnValue() : NativeResult::returnValue(Value::fromBool(room_->pauseable()));
        }
        auto entity = resolveEventTarget(target, true);
        if (!entity) return NativeResult::error(entity.error().message);
        bool result = true;
        if (entity->layer != nullptr) {
            if (value) entity->layer->setPauseable(*value);
            result = entity->scene != nullptr ? entity->scene->isPauseable(*entity->layer) : room_->isPauseable(*entity->layer);
        } else if (entity->item != nullptr) {
            if (value) entity->item->pauseable = *value;
            result = entity->item->pauseable;
        } else if (entity->actor != nullptr) {
            if (value) entity->actor->setPauseable(*value);
            result = entity->actor->pauseable();
        } else if (entity->object != nullptr) {
            if (value) entity->object->setPauseable(*value);
            result = entity->scene != nullptr ? entity->scene->isPauseable(*entity->object) : room_->isPauseable(*entity->object);
        } else if (entity->scene != nullptr) {
            if (value) entity->scene->setPauseable(*value);
            result = entity->scene->pauseable();
        }
        return value ? NativeResult::returnValue() : NativeResult::returnValue(Value::fromBool(result));
    };
    natives["set_pauseable"] = [this, pauseable](NativeContext& context, Arguments a) {
        NativeResult result = pauseable(context, a[0], a[1].asBool());
        if (audio_ != nullptr) audio_->syncFrozen();
        return result;
    };
    natives["is_pauseable"] = [pauseable](NativeContext& context, Arguments a) { return pauseable(context, a[0], std::nullopt); };
}

} // namespace schuimm::adventure

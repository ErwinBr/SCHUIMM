// Room identities and interaction queries (Adventure.md, "Rooms" and "Interaction positions"):
// get_room, get_current_room, get_previous_room, is_transitioning and the interaction-position
// and -direction queries that entry points build on.

#include "Adventure/AdventureContext.h"
#include "Core/Common/StringBuilder.h"

namespace schuimm::adventure {

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

Value vec2Value(Vec2 v) { return Value::fromVec2(static_cast<double>(v.x), static_cast<double>(v.y)); }

} // namespace

void AdventureContext::addRoomNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    natives["get_room"] = [this](NativeContext&, Arguments a) {
        const SessionRoom* room = findRoom(a[0].asString());
        return NativeResult::returnValue(Value::fromRoom(room != nullptr ? room->handle : script::ObjectRef{}));
    };
    natives["get_current_room"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(Value::fromRoom(currentRoom_));
    };
    natives["get_previous_room"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(Value::fromRoom(previousRoom_));
    };
    natives["is_transitioning"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(Value::fromBool(transitioning_));
    };
    natives["get_entry_point"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(Value::fromObject(entryObject_));
    };
    // change_room(room[, entry]): the transition belongs to the session. The caller waits for it
    // (and resumes after the new room's ready() has been scheduled), but cancelling the caller
    // does not stop it.
    natives["change_room"] = [this](NativeContext& context, Arguments a) {
        if (inRoomInit_ || (exitCoroutine_.isValid() && context.coroutine == exitCoroutine_)) {
            return NativeResult::error("a room's init() and exit() cannot change rooms: they are part of the transition in progress");
        }
        if (a[0].asReference().isNull()) return NativeResult::error("the room reference is null");
        const SessionRoom* target = findRoom(a[0].asReference());
        if (target == nullptr) return NativeResult::error("the room reference is not a room of this game session");
        if (!requestTransition_) return NativeResult::error("no game session is running");
        auto token = requestTransition_(*target, a.size() > 1 ? std::string(a[1].asString()) : std::string());
        if (!token) return NativeResult::error(token.error().message);
        if (!*token) return NativeResult::returnValue(); // Ignored: a transition is in progress.
        return NativeResult::await(std::move(*token), false);
    };

    // The interaction pose of interact(): an actor's for its current facing (no fallback), an
    // object's as authored. Interface objects and items have none.
    const auto pose = [this](const Value& target) -> Result<ApproachTarget> {
        auto entity = resolve(target);
        if (!entity) return std::unexpected(entity.error());
        return approachTarget(*entity);
    };
    natives["has_interaction_position"] = [pose](NativeContext&, Arguments a) {
        auto found = pose(a[0]);
        if (!found) return NativeResult::error(found.error().message);
        return NativeResult::returnValue(Value::fromBool(found->position.has_value()));
    };
    natives["get_interaction_position"] = [pose](NativeContext&, Arguments a) {
        auto found = pose(a[0]);
        if (!found) return NativeResult::error(found.error().message);
        if (!found->position) {
            return NativeResult::error("the entity has no interaction position (check has_interaction_position, or use get_position)");
        }
        return NativeResult::returnValue(vec2Value(*found->position));
    };
    natives["has_interaction_direction"] = [pose](NativeContext&, Arguments a) {
        auto found = pose(a[0]);
        if (!found) return NativeResult::error(found.error().message);
        return NativeResult::returnValue(Value::fromBool(found->direction.has_value()));
    };
    natives["get_interaction_direction"] = [pose](NativeContext&, Arguments a) {
        auto found = pose(a[0]);
        if (!found) return NativeResult::error(found.error().message);
        if (!found->direction) {
            return NativeResult::error("the entity has no interaction direction (check has_interaction_direction first)");
        }
        return NativeResult::returnValue(Value::fromEnum(0, directionFromFacing(*found->direction)));
    };
}

} // namespace schuimm::adventure

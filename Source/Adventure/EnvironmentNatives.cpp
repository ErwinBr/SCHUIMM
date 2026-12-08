// The environmental natives (Rooms.md, "Light maps"): the active room's light map selection and
// which room actors, objects and layers it lights. Interface entities and items are not lit:
// the compiler rejects items (the natives are typed per entity kind) and these functions reject
// interface objects and layers. Each change is checked first and changes nothing on failure.

#include "Adventure/AdventureContext.h"
#include "Core/Common/StringBuilder.h"

namespace schuimm::adventure {

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

NativeResult error(const Error& e) { return NativeResult::error(e.message); }

} // namespace

Result<AdventureContext::Entity> AdventureContext::environmentTarget(const Value& reference, std::string_view what) const
{
    auto e = resolve(reference, true);
    if (!e) return e;
    if (e->item != nullptr || e->scene != nullptr) {
        return makeError(ErrorCode::InvalidArgument,
                         concat(what, " belong to room actors, objects and layers, not to interface scenes and items"));
    }
    return e;
}

void AdventureContext::addEnvironmentNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    natives["get_light_map"] = [this](NativeContext&, Arguments) {
        if (room_ == nullptr) return NativeResult::error("get_light_map(): there is no active room");
        return NativeResult::returnValue(Value::fromString(room_->lightMap()));
    };
    natives["set_light_map"] = [this](NativeContext&, Arguments a) {
        if (room_ == nullptr) return NativeResult::error("set_light_map(): there is no active room");
        if (auto status = room_->setLightMap(a[0].asString()); !status) return error(status.error());
        return NativeResult::returnValue();
    };
    natives["is_light_map_enabled"] = [this](NativeContext&, Arguments a) {
        auto e = environmentTarget(a[0], "light maps");
        if (!e) return error(e.error());
        const bool enabled = e->actor != nullptr   ? e->actor->lightMapEnabled()
                             : e->layer != nullptr ? e->layer->lightMapEnabled()
                                                   : e->object->lightMapEnabled();
        return NativeResult::returnValue(Value::fromBool(enabled));
    };
    natives["set_light_map_enabled"] = [this](NativeContext&, Arguments a) {
        auto e = environmentTarget(a[0], "light maps");
        if (!e) return error(e.error());
        const bool enabled = a[1].asBool();
        if (e->actor != nullptr) {
            e->actor->setLightMapEnabled(enabled);
        } else if (e->layer != nullptr) {
            e->layer->setLightMapEnabled(enabled);
        } else {
            e->object->setLightMapEnabled(enabled);
        }
        return NativeResult::returnValue();
    };
}

} // namespace schuimm::adventure

// The projection and appearance natives (Rooms.md, "Projection and appearance"): parallax and
// zoom factor for room actors, objects and layers; opacity, tint and the manual scale for every
// entity; rotation and flipping for objects and layers (typed: the compiler rejects items).
// Each change is checked first and changes nothing on failure.

#include "Adventure/AdventureContext.h"
#include "Adventure/InterfaceScene.h"
#include "Adventure/Inventory.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Text/ColorCode.h"

#include <cmath>
#include <limits>

namespace schuimm::adventure {

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

NativeResult error(const Error& e) { return NativeResult::error(e.message); }

// A script float as a float, or NaN when it does not fit (every check rejects NaN).
float narrow(double value) noexcept
{
    return std::isfinite(value) && std::fabs(value) <= 1e30 ? static_cast<float>(value) : std::numeric_limits<float>::quiet_NaN();
}

Value floatValue(float value) { return Value::fromFloat(static_cast<double>(value)); }

} // namespace

Result<AdventureContext::AppearanceTarget> AdventureContext::appearanceTarget(const Value& reference, bool projection) const
{
    auto e = resolve(reference, true);
    if (!e) return std::unexpected(e.error());
    AppearanceTarget target;
    if (e->actor != nullptr) {
        room::ActorInstance* actor = e->actor;
        target.current = actor->appearance();
        target.set = [actor](const room::Appearance& a) { return actor->setAppearance(a); };
    } else if (e->layer != nullptr) {
        room::SceneryLayer* layer = e->layer;
        target.current = layer->appearance();
        target.set = [layer](const room::Appearance& a) { return layer->setAppearance(a); };
    } else if (e->object != nullptr) {
        room::RoomObject* object = e->object;
        target.current = object->appearance();
        target.text = object->hasText();
        target.set = [object](const room::Appearance& a) { return object->setAppearance(a); };
    } else {
        ItemInstance* item = e->item;
        target.current = item->appearance;
        target.set = [item](const room::Appearance& a) -> Status {
            if (auto status = room::checkAppearance(a, {}, concat("item '", item->resource->id, "'")); !status) return status;
            item->appearance = a;
            return {};
        };
    }
    if (projection && (e->item != nullptr || e->scene != nullptr)) {
        return makeError(ErrorCode::InvalidArgument, "parallax and zoom factors belong to room actors, objects and layers: "
                                                     "the camera does not move interface scenes and items");
    }
    return target;
}

void AdventureContext::addAppearanceNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    // Reads one property; `projection` says whether only room entities have it.
    const auto getter = [this](bool projection, auto read) {
        return [this, projection, read](NativeContext&, Arguments a) {
            auto target = appearanceTarget(a[0], projection);
            if (!target) return error(target.error());
            return NativeResult::returnValue(read(target->current));
        };
    };
    // Changes one property of a copy, checks it with `check`, then applies it. Setting an animated
    // property ends its operation (Adventure.md, "Animated properties").
    const auto setter = [this](bool projection, auto change, std::optional<AnimatedProperty> animated = std::nullopt) {
        return [this, projection, change, animated](NativeContext&, Arguments a) {
            auto target = appearanceTarget(a[0], projection);
            if (!target) return error(target.error());
            room::Appearance next = target->current;
            if (auto status = change(next, a[1], *target); !status) return error(status.error());
            if (auto status = target->set(next); !status) return error(status.error());
            if (animated) cancelPropertyOperation(a[0].asReference(), *animated, "replaced");
            return NativeResult::returnValue();
        };
    };

    natives["get_parallax"] = getter(true, [](const room::Appearance& a) {
        return Value::fromVec2(static_cast<double>(a.parallax.x), static_cast<double>(a.parallax.y));
    });
    natives["set_parallax"] = setter(true, [](room::Appearance& next, const Value& v, const AppearanceTarget&) -> Status {
        next.parallax = {narrow(v.vec2X()), narrow(v.vec2Y())};
        return room::checkParallax(next.parallax);
    });
    natives["get_zoom_factor"] = getter(true, [](const room::Appearance& a) { return floatValue(a.zoomFactor); });
    natives["set_zoom_factor"] = setter(true, [](room::Appearance& next, const Value& v, const AppearanceTarget&) -> Status {
        next.zoomFactor = narrow(v.asFloat());
        return room::checkZoomFactor(next.zoomFactor);
    });
    const auto entityOpacity = getter(false, [](const room::Appearance& a) { return floatValue(a.opacity); });
    natives["get_opacity"] = [this, entityOpacity](NativeContext& context, Arguments a) {
        if (!a[0].is(script::ScriptType::Interface)) return entityOpacity(context, a);
        auto scene = resolveInterface(a[0]);
        if (!scene) return error(scene.error());
        return NativeResult::returnValue(floatValue((*scene)->opacity()));
    };
    const auto setEntityOpacity = setter(false, [](room::Appearance& next, const Value& v, const AppearanceTarget&) -> Status {
        next.opacity = narrow(v.asFloat());
        return room::checkOpacity(next.opacity);
    }, AnimatedProperty::Opacity);
    // An interface's group opacity: its visibility stays as it is.
    natives["set_opacity"] = [this, setEntityOpacity](NativeContext& context, Arguments a) {
        if (!a[0].is(script::ScriptType::Interface)) return setEntityOpacity(context, a);
        auto scene = resolveInterface(a[0]);
        if (!scene) return error(scene.error());
        const float opacity = narrow(a[1].asFloat());
        if (auto status = room::checkOpacity(opacity); !status) return error(status.error());
        (*scene)->setOpacity(opacity);
        cancelPropertyOperation(a[0].asReference(), AnimatedProperty::Opacity, "replaced");
        return NativeResult::returnValue();
    };
    natives["get_tint"] = getter(false, [](const room::Appearance& a) { return Value::fromString(formatColorCode(a.tint)); });
    natives["set_tint"] = setter(false, [](room::Appearance& next, const Value& v, const AppearanceTarget&) -> Status {
        const auto parsed = parseColorCode(v.asString());
        if (!parsed) {
            return makeError(ErrorCode::InvalidArgument, concat("'", v.asString(), "' is not a colour: write \"#RRGGBB\""));
        }
        next.tint = *parsed;
        return room::checkTint(next.tint);
    }, AnimatedProperty::Tint);
    natives["get_scale"] = getter(false, [](const room::Appearance& a) {
        return Value::fromVec2(static_cast<double>(a.scale.x), static_cast<double>(a.scale.y));
    });
    // A number scales both axes; a vec2 each one.
    natives["set_scale"] = setter(false, [](room::Appearance& next, const Value& v, const AppearanceTarget&) -> Status {
        next.scale = v.is(script::ScriptType::Vec2) ? Vec2{narrow(v.vec2X()), narrow(v.vec2Y())} : Vec2{narrow(v.asFloat()), narrow(v.asFloat())};
        return room::checkScale(next.scale);
    }, AnimatedProperty::Scale);
    natives["get_rotation"] = getter(false, [](const room::Appearance& a) { return floatValue(a.rotation); });
    natives["set_rotation"] = setter(false, [](room::Appearance& next, const Value& v, const AppearanceTarget&) -> Status {
        auto degrees = room::normalizeRotation(narrow(v.asFloat()));
        if (!degrees) return std::unexpected(degrees.error());
        next.rotation = *degrees;
        return {};
    }, AnimatedProperty::Rotation);
    const auto flip = [](bool horizontal) {
        return [horizontal](room::Appearance& next, const Value& v, const AppearanceTarget& target) -> Status {
            if (target.text) return makeError(ErrorCode::InvalidArgument, "a text object cannot be flipped (it can be rotated)");
            (horizontal ? next.flipX : next.flipY) = v.asBool();
            return {};
        };
    };
    natives["set_flip_x"] = setter(false, flip(true));
    natives["set_flip_y"] = setter(false, flip(false));
    natives["is_flipped_x"] = getter(false, [](const room::Appearance& a) { return Value::fromBool(a.flipX); });
    natives["is_flipped_y"] = getter(false, [](const room::Appearance& a) { return Value::fromBool(a.flipY); });
}

} // namespace schuimm::adventure

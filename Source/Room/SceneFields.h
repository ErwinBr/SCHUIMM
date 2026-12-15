#pragma once

// The record field layouts (Resource/RecordIO.h) shared by the compiled scenes (SceneRecords.h),
// actors (ActorRecords.h) and items (Adventure/GameRecords.h): appearances, rectangles, polygons,
// hit areas, speech styles, text, object animation sets and interaction points. Each function
// describes one type's fields once, for RecordWriter (a const value) and RecordReader (a fresh
// value). Checks that need only the field being read sit in `if constexpr (Io::reading)`; rules
// across fields are the record type's own checks after reading.

#include "Core/Common/Error.h"
#include "Navigation/Polygon.h"
#include "Resource/RecordIO.h"
#include "Room/AnimationEnd.h"
#include "Room/EntityAppearance.h"
#include "Room/Facing.h"
#include "Room/HitArea.h"
#include "Room/InteractionPoint.h"
#include "Room/RoomResource.h"
#include "Room/SpeechStyle.h"
#include "Room/TextAppearance.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <variant>
#include <vector>

namespace schuimm::room {

// The cross-field rules of an object animation set (layers, objects, items): resources and
// animations present, each mapping's resource declared, the default animation and the channels
// valid. `prefix` is prepended to the field names ("objects[2].animation.", or "" for an item).
[[nodiscard]] Status checkObjectAnimationRecord(const RecordReader& reader, const ObjectAnimationConfig& config,
                                                std::string_view prefix);

namespace codec {

// Animation resources and animations of one object animation set: far above any authored scene,
// low enough to bound a damaged file's allocations.
inline constexpr std::size_t maxAnimationEntries = 4096;

template <class Io, class A>
Status appearanceFields(Io& io, A& a)
{
    SCHUIMM_RECORD_TRY(io.point("parallax", a.parallax));
    SCHUIMM_RECORD_TRY(io.number("zoom_factor", a.zoomFactor, 0.0, static_cast<double>(maxZoomFactor)));
    SCHUIMM_RECORD_TRY(io.number("opacity", a.opacity, 0.0, 1.0));
    SCHUIMM_RECORD_TRY(io.integer("tint", a.tint));
    SCHUIMM_RECORD_TRY(io.point("scale", a.scale));
    SCHUIMM_RECORD_TRY(io.number("rotation", a.rotation, 0.0, 360.0));
    SCHUIMM_RECORD_TRY(io.boolean("flip_x", a.flipX));
    return io.boolean("flip_y", a.flipY);
}

template <class Io, class R>
Status rectangleFields(Io& io, R& rectangle)
{
    Vec2 position{rectangle.x, rectangle.y};
    Vec2 size{rectangle.width, rectangle.height};
    SCHUIMM_RECORD_TRY(io.point("position", position));
    SCHUIMM_RECORD_TRY(io.point("size", size));
    if constexpr (Io::reading) {
        if (!(size.x > 0.0f) || !(size.y > 0.0f)) return io.fail("size", "width and height must be positive");
        rectangle = RectF{position.x, position.y, size.x, size.y};
    }
    return {};
}

template <class Io, class P>
Status polygonFields(Io& io, std::string_view name, P& points)
{
    SCHUIMM_RECORD_TRY(io.list(name, points, navigation::maxPolygonVertices));
    if constexpr (Io::reading) {
        if (const auto defect = navigation::findPolygonDefect(points)) {
            return io.fail(name, navigation::describe(*defect, points.size()));
        }
    }
    return {};
}

template <class Io, class H>
Status hitAreaFields(Io& io, H& area)
{
    std::uint8_t kind = std::holds_alternative<RectF>(area) ? 0 : 1;
    SCHUIMM_RECORD_TRY(io.tag("type", kind, 2));
    if constexpr (Io::reading) {
        if (kind == 0) area = RectF{};
        else area = std::vector<Vec2>{};
    }
    if (kind == 0) return rectangleFields(io, std::get<RectF>(area));
    return polygonFields(io, "points", std::get<std::vector<Vec2>>(area));
}

template <class Io, class S>
Status speechFields(Io& io, S& speech)
{
    const auto identifier = [](auto& io2, auto& value) -> Status { return io2.identifier({}, value); };
    const auto color = [](auto& io2, auto& value) -> Status { return io2.integer({}, value); };
    SCHUIMM_RECORD_TRY(io.optional("font", speech.font, identifier));
    SCHUIMM_RECORD_TRY(io.optional("color", speech.color, color));
    SCHUIMM_RECORD_TRY(io.optional("outline_color", speech.outlineColor, color));
    SCHUIMM_RECORD_TRY(io.optional("outline_width", speech.outlineWidth,
                                   [](auto& io2, auto& value) -> Status { return io2.integer({}, value, 0, maxTextOutlineWidth); }));
    SCHUIMM_RECORD_TRY(io.optional("offset", speech.offset));
    SCHUIMM_RECORD_TRY(io.optional("animation", speech.animation, identifier));
    return io.optional("channel", speech.channel, identifier);
}

template <class Io, class T>
Status textFields(Io& io, T& text)
{
    SCHUIMM_RECORD_TRY(io.text("value", text.value));
    SCHUIMM_RECORD_TRY(io.identifier("font", text.font));
    SCHUIMM_RECORD_TRY(io.integer("color", text.color));
    SCHUIMM_RECORD_TRY(io.integer("outline_color", text.outlineColor));
    SCHUIMM_RECORD_TRY(io.integer("outline_width", text.outlineWidth, 0, maxTextOutlineWidth));
    SCHUIMM_RECORD_TRY(io.enumeration("horizontal_alignment", text.horizontal, 3));
    SCHUIMM_RECORD_TRY(io.enumeration("vertical_alignment", text.vertical, 3));
    SCHUIMM_RECORD_TRY(io.number("max_width", text.maxWidth, 0.0, static_cast<double>(maxTextWidth)));
    return io.number("line_spacing", text.lineSpacing, 0.0, static_cast<double>(maxLineSpacing));
}

template <class Io, class C>
Status animationFields(Io& io, C& config)
{
    SCHUIMM_RECORD_TRY(io.map("animation_resources", config.resources, maxAnimationEntries));
    SCHUIMM_RECORD_TRY(io.map("animations", config.animations, maxAnimationEntries, [](auto& io2, auto& mapping) -> Status {
        SCHUIMM_RECORD_TRY(io2.text("resource", mapping.resource));
        SCHUIMM_RECORD_TRY(io2.text("clip", mapping.clip));
        return io2.enumeration("on_finish", mapping.end, 2);
    }));
    SCHUIMM_RECORD_TRY(io.identifier("default_animation", config.defaultAnimation));
    return io.list("channels", config.channels, maxAnimationChannels);
}

template <class Io, class P>
Status interactionFields(Io& io, P& point)
{
    SCHUIMM_RECORD_TRY(io.optional("offset", point.offset));
    return io.optional("direction", point.direction,
                       [](auto& io2, auto& facing) -> Status { return io2.enumeration({}, facing, facingCount); });
}

} // namespace codec

} // namespace schuimm::room

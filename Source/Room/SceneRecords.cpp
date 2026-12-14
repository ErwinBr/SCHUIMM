#include "Room/SceneRecords.h"

#include "Core/Common/StringBuilder.h"
#include "Navigation/NavigationMap.h"
#include "Navigation/Polygon.h"
#include "Resource/CompiledResource.h"
#include "Resource/RecordIO.h"
#include "Room/ActorResource.h"
#include "Room/SceneComposition.h"

#include <cstdint>
#include <set>
#include <string>
#include <utility>

namespace schuimm {

// An actor placement names its actor resource: a placeholder until the record's path is read.
template <>
struct RecordBlank<room::ActorPlacement> {
    static room::ActorPlacement make() { return {{}, RecordBlank<AssetPath>::make(), {}, {}, {}, {}, {}, {}}; }
};

} // namespace schuimm

namespace schuimm::room {

namespace {

constexpr CompiledFormat roomFormat{{'S', 'C', 'R', 'M'}, compiledRoomFormatMajor, compiledRoomFormatMinor,
                                    maxCompiledSceneBytes, "compiled room"};
constexpr CompiledFormat interfaceFormat{{'S', 'C', 'I', 'F'}, compiledInterfaceFormatMajor, compiledInterfaceFormatMinor,
                                         maxCompiledSceneBytes, "compiled interface"};

// Collection limits beyond those of the JSON format (which has none for these): far above any
// authored scene, low enough to bound a damaged file's allocations.
constexpr std::size_t maxSceneObjects = 65536;
constexpr std::size_t maxAnimationEntries = 4096;
constexpr std::size_t maxRegions = 65536;
constexpr std::size_t maxPlacements = 65536;
constexpr std::size_t maxScaleMapPoints = 65536;
constexpr double coordinate = recordMaxCoordinate;

// --- Fields shared by rooms and interfaces ------------------------------------------------------
//
// Each function describes one type's fields once, for RecordWriter (a const value) and
// RecordReader (a fresh value). Checks that need only the field being read sit in
// `if constexpr (Io::reading)`; rules across fields are in the check functions below.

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

// Depth, depth line and the environment flags: present in both scenes' layouts (interfaces keep
// them at their defaults, which checkInterfaceItem verifies).
template <class Io, class E>
Status depthFields(Io& io, E& entity)
{
    SCHUIMM_RECORD_TRY(io.optional("depth", entity.depth,
                                   [](auto& io2, auto& depth) -> Status { return io2.number({}, depth, -coordinate, coordinate); }));
    return io.list("depth_line", entity.depthLine, maxDepthLinePoints);
}

template <class Io, class L>
Status layerFields(Io& io, L& layer)
{
    SCHUIMM_RECORD_TRY(io.identifier("id", layer.id));
    SCHUIMM_RECORD_TRY(io.optional("sprite", layer.sprite));
    SCHUIMM_RECORD_TRY(io.optional("animation", layer.animation, [](auto& io2, auto& c) -> Status { return animationFields(io2, c); }));
    SCHUIMM_RECORD_TRY(io.point("position", layer.position));
    SCHUIMM_RECORD_TRY(io.point("pivot", layer.pivot));
    SCHUIMM_RECORD_TRY(io.boolean("visible", layer.visible));
    SCHUIMM_RECORD_TRY(io.optional("pauseable", layer.pauseable));
    SCHUIMM_RECORD_TRY(io.boolean("blocks_picking", layer.blocksPicking));
    SCHUIMM_RECORD_TRY(depthFields(io, layer));
    SCHUIMM_RECORD_TRY(io.group("appearance", [&](auto& io2) -> Status { return appearanceFields(io2, layer.appearance); }));
    SCHUIMM_RECORD_TRY(io.boolean("light_map_enabled", layer.lightMapEnabled));
    return io.boolean("perspective_scale", layer.perspectiveScale);
}

template <class Io, class O>
Status objectFields(Io& io, O& object)
{
    SCHUIMM_RECORD_TRY(io.identifier("id", object.id));
    SCHUIMM_RECORD_TRY(io.optional("name", object.name));
    SCHUIMM_RECORD_TRY(io.optional("sprite", object.sprite));
    SCHUIMM_RECORD_TRY(io.optional("animation", object.animation, [](auto& io2, auto& c) -> Status { return animationFields(io2, c); }));
    SCHUIMM_RECORD_TRY(io.optional("text", object.text, [](auto& io2, auto& t) -> Status { return textFields(io2, t); }));
    SCHUIMM_RECORD_TRY(io.group("speech", [&](auto& io2) -> Status { return speechFields(io2, object.speech); }));
    SCHUIMM_RECORD_TRY(io.point("position", object.position));
    SCHUIMM_RECORD_TRY(io.point("pivot", object.pivot));
    SCHUIMM_RECORD_TRY(io.boolean("interactive", object.interactive));
    SCHUIMM_RECORD_TRY(io.optional("hit_area", object.hitArea, [](auto& io2, auto& a) -> Status { return hitAreaFields(io2, a); }));
    SCHUIMM_RECORD_TRY(io.group("interaction", [&](auto& io2) -> Status { return interactionFields(io2, object.interaction); }));
    SCHUIMM_RECORD_TRY(io.optional("pauseable", object.pauseable));
    SCHUIMM_RECORD_TRY(depthFields(io, object));
    SCHUIMM_RECORD_TRY(io.group("appearance", [&](auto& io2) -> Status { return appearanceFields(io2, object.appearance); }));
    SCHUIMM_RECORD_TRY(io.boolean("light_map_enabled", object.lightMapEnabled));
    return io.boolean("perspective_scale", object.perspectiveScale);
}

template <class Io, class Layers, class Objects>
Status sceneFields(Io& io, Layers& layers, Objects& objects)
{
    SCHUIMM_RECORD_TRY(io.list("layers", layers, maxSceneryLayers, [](auto& io2, auto& l) -> Status { return layerFields(io2, l); }));
    return io.list("objects", objects, maxSceneObjects, [](auto& io2, auto& o) -> Status { return objectFields(io2, o); });
}

// --- Room-only fields -----------------------------------------------------------------------------

template <class Io, class C>
Status cameraFields(Io& io, C& camera)
{
    SCHUIMM_RECORD_TRY(io.point("position", camera.position));
    SCHUIMM_RECORD_TRY(io.number("zoom", camera.zoom, static_cast<double>(minRoomCameraZoom),
                                 static_cast<double>(maxRoomCameraZoom)));
    SCHUIMM_RECORD_TRY(io.number("smoothing", camera.smoothing, 0.0, static_cast<double>(maxCameraSmoothing)));
    SCHUIMM_RECORD_TRY(io.point("dead_zone", camera.deadZone));
    if constexpr (Io::reading) {
        for (const float half : {camera.deadZone.x, camera.deadZone.y}) {
            if (!(half >= 0.0f) || half > maxCameraDeadZone) {
                return io.fail("dead_zone", "half extents must be from 0 to 1000000 virtual-screen pixels");
            }
        }
    }
    return {};
}

template <class Io, class M>
Status scaleMapFields(Io& io, M& map, Extent2D size)
{
    SCHUIMM_RECORD_TRY(io.enumeration("type", map.type, 2));
    SCHUIMM_RECORD_TRY(io.list("points", map.points, maxScaleMapPoints, [size](auto& io2, auto& point) -> Status {
        SCHUIMM_RECORD_TRY(io2.number("y", point.y, 0.0, static_cast<double>(size.height)));
        return io2.number("scale", point.scale, minScaleMapScale, maxScaleMapScale);
    }));
    SCHUIMM_RECORD_TRY(io.optional("image", map.image));
    SCHUIMM_RECORD_TRY(io.number("min_scale", map.minScale, minScaleMapScale, maxScaleMapScale));
    return io.number("max_scale", map.maxScale, minScaleMapScale, maxScaleMapScale);
}

template <class Io, class R>
Status regionFields(Io& io, R& region)
{
    SCHUIMM_RECORD_TRY(io.identifier("id", region.id));
    SCHUIMM_RECORD_TRY(io.enumeration("type", region.shape, 2));
    if (region.shape == RoomRegion::Shape::Rectangle) {
        return io.group("", [&](auto& io2) -> Status { return rectangleFields(io2, region.rectangle); });
    }
    return polygonFields(io, "points", region.points);
}

template <class Io, class P>
Status placementFields(Io& io, P& placement)
{
    const auto flag = [](auto& io2, auto& value) -> Status { return io2.boolean({}, value); };
    SCHUIMM_RECORD_TRY(io.identifier("id", placement.id));
    SCHUIMM_RECORD_TRY(io.optional("name", placement.name));
    SCHUIMM_RECORD_TRY(io.path("actor", placement.actor));
    SCHUIMM_RECORD_TRY(io.point("position", placement.position));
    SCHUIMM_RECORD_TRY(io.optional("facing", placement.facing,
                                   [](auto& io2, auto& facing) -> Status { return io2.enumeration({}, facing, facingCount); }));
    SCHUIMM_RECORD_TRY(io.optional("animation", placement.animation,
                                   [](auto& io2, auto& name) -> Status { return io2.identifier({}, name); }));
    SCHUIMM_RECORD_TRY(io.optional("scale", placement.scale));
    SCHUIMM_RECORD_TRY(io.optional("visible", placement.visible, flag));
    SCHUIMM_RECORD_TRY(io.optional("walk_speed", placement.walkSpeed,
                                   [](auto& io2, auto& speed) -> Status { return io2.number({}, speed, minWalkSpeed, maxWalkSpeed); }));
    SCHUIMM_RECORD_TRY(io.optional("interactive", placement.interactive, flag));
    SCHUIMM_RECORD_TRY(io.optional("hit_area", placement.hitArea, [](auto& io2, auto& a) -> Status { return hitAreaFields(io2, a); }));
    SCHUIMM_RECORD_TRY(io.optional("depth", placement.depth,
                                   [](auto& io2, auto& depth) -> Status { return io2.number({}, depth, -coordinate, coordinate); }));
    SCHUIMM_RECORD_TRY(io.group("appearance", [&](auto& io2) -> Status { return appearanceFields(io2, placement.appearance); }));
    return io.optional("light_map_enabled", placement.lightMapEnabled, flag);
}

template <class Io, class R>
Status roomFields(Io& io, R& room)
{
    SCHUIMM_RECORD_TRY(io.identifier("id", room.id));
    SCHUIMM_RECORD_TRY(io.group("size", [&](auto& io2) -> Status {
        SCHUIMM_RECORD_TRY(io2.integer("width", room.size.width, 1, maxRoomSize));
        return io2.integer("height", room.size.height, 1, maxRoomSize);
    }));
    SCHUIMM_RECORD_TRY(io.group("camera", [&](auto& io2) -> Status { return cameraFields(io2, room.camera); }));
    SCHUIMM_RECORD_TRY(io.optional("script", room.script));
    SCHUIMM_RECORD_TRY(io.boolean("pauseable", room.pauseable));
    SCHUIMM_RECORD_TRY(sceneFields(io, room.layers, room.objects));
    const Extent2D size = room.size;
    SCHUIMM_RECORD_TRY(io.optional("scale_map", room.scaleMap, [size](auto& io2, auto& map) -> Status { return scaleMapFields(io2, map, size); }));
    SCHUIMM_RECORD_TRY(io.map("light_maps", room.lightMaps, maxLightMaps));
    SCHUIMM_RECORD_TRY(io.optional("light_map", room.lightMap, [](auto& io2, auto& name) -> Status { return io2.identifier({}, name); }));
    SCHUIMM_RECORD_TRY(io.list("navigation.walkable_areas", room.walkableAreas, navigation::maxNavigationPolygons,
                               [](auto& io2, auto& area) -> Status {
                                   SCHUIMM_RECORD_TRY(io2.identifier("id", area.id));
                                   return polygonFields(io2, "points", area.points);
                               }));
    SCHUIMM_RECORD_TRY(io.list("regions", room.regions, maxRegions, [](auto& io2, auto& r) -> Status { return regionFields(io2, r); }));
    return io.list("actors", room.actors, maxPlacements, [](auto& io2, auto& p) -> Status { return placementFields(io2, p); });
}

template <class Io, class S>
Status interfaceFields(Io& io, S& scene)
{
    SCHUIMM_RECORD_TRY(io.identifier("id", scene.id));
    SCHUIMM_RECORD_TRY(io.optional("script", scene.script));
    SCHUIMM_RECORD_TRY(io.point("position", scene.position));
    SCHUIMM_RECORD_TRY(io.boolean("visible", scene.visible));
    SCHUIMM_RECORD_TRY(io.boolean("modal", scene.modal));
    SCHUIMM_RECORD_TRY(io.boolean("persistent", scene.persistent));
    SCHUIMM_RECORD_TRY(io.integer("order", scene.order));
    SCHUIMM_RECORD_TRY(io.boolean("pauseable", scene.pauseable));
    return sceneFields(io, scene.layers, scene.objects);
}

// --- Rules across fields, after reading -----------------------------------------------------------

class Checks {
public:
    explicit Checks(const RecordReader& reader)
        : reader_(reader)
    {
    }

    std::unexpected<Error> fail(std::string_view field, std::string_view reason) const { return reader_.fail(field, reason); }

    // Ids of one namespace: the first use wins, a second one is an error.
    Status unique(std::set<std::string, std::less<>>& ids, const std::string& id, const std::string& field) const
    {
        if (!ids.insert(id).second) return fail(field, concat("duplicate id '", id, "'"));
        return {};
    }

    Status animation(const ObjectAnimationConfig& config, const std::string& field) const
    {
        const std::string path = concat(field, ".animation");
        if (config.resources.empty()) return fail(concat(path, ".animation_resources"), "needs at least one animation resource");
        if (config.animations.empty()) return fail(concat(path, ".animations"), "needs at least one animation");
        for (const auto& [name, mapping] : config.animations) {
            if (!config.resources.contains(mapping.resource)) {
                return fail(concat(path, ".animations.", name, ".resource"),
                            concat("no animation resource '", mapping.resource, "' in animation_resources"));
            }
        }
        if (!config.animations.contains(config.defaultAnimation)) {
            return fail(concat(path, ".default_animation"), concat("no animation '", config.defaultAnimation, "'"));
        }
        if (auto status = checkChannelNames(config.channels); !status) {
            return fail(concat(path, ".channels"), status.error().message);
        }
        return {};
    }

    Status depthLine(std::span<const Vec2> line, const std::string& field) const
    {
        if (line.empty()) return {};
        if (line.size() < 2) return fail(concat(field, ".depth_line"), "a depth line has 2 or more points");
        for (std::size_t i = 1; i < line.size(); ++i) {
            if (!(line[i].x > line[i - 1].x)) {
                return fail(concat(field, ".depth_line[", i, "]"),
                            "the x coordinates of a depth line must increase strictly from point to point");
            }
        }
        return {};
    }

    Status appearance(const Appearance& a, AppearanceCapabilities allowed, const std::string& field) const
    {
        if (auto status = checkAppearance(a, allowed, "it"); !status) {
            return fail(concat(field, ".appearance"), status.error().message);
        }
        return {};
    }

    // What interfaces leave at the defaults: depth, light maps, perspective (and, for objects,
    // the interaction approach).
    template <class Entity>
    Status interfaceItem(const Entity& entity, const std::string& field) const
    {
        if (entity.depth || !entity.depthLine.empty()) return fail(field, "depth belongs to rooms: interface scenes are ordered by y");
        if (entity.lightMapEnabled) return fail(field, "light maps belong to rooms: interface scenes are not lit");
        if (entity.perspectiveScale) return fail(field, "perspective belongs to rooms: interface scenes have no scale map");
        return {};
    }

    Status scene(std::span<const SceneryLayerDefinition> layers, std::span<const RoomObjectDefinition> objects,
                 bool interfaceScene) const
    {
        std::set<std::string, std::less<>> ids; // Layers and objects share one namespace.
        const AppearanceCapabilities scenery{.projection = !interfaceScene, .rotation = true, .flip = true};
        for (std::size_t i = 0; i < layers.size(); ++i) {
            const SceneryLayerDefinition& layer = layers[i];
            const std::string field = concat("layers[", i, "]");
            SCHUIMM_RECORD_TRY(unique(ids, layer.id, concat(field, ".id")));
            if (layer.sprite.has_value() == layer.animation.has_value()) {
                return fail(field, "a layer has either a static sprite or animations");
            }
            if (layer.animation) SCHUIMM_RECORD_TRY(animation(*layer.animation, field));
            SCHUIMM_RECORD_TRY(depthLine(layer.depthLine, field));
            SCHUIMM_RECORD_TRY(appearance(layer.appearance, scenery, field));
            if (interfaceScene) SCHUIMM_RECORD_TRY(interfaceItem(layer, field));
        }
        for (std::size_t i = 0; i < objects.size(); ++i) {
            const RoomObjectDefinition& object = objects[i];
            const std::string field = concat("objects[", i, "]");
            SCHUIMM_RECORD_TRY(unique(ids, object.id, concat(field, ".id")));
            const int kinds = int{object.sprite.has_value()} + int{object.animation.has_value()} + int{object.text.has_value()};
            if (kinds > 1) return fail(field, "an object shows text, a static sprite or animations, only one of them");
            if (object.animation) SCHUIMM_RECORD_TRY(animation(*object.animation, field));
            if (object.speech.animation || object.speech.channel) {
                return fail(concat(field, ".speech"), "only actors have a speech animation and channel");
            }
            SCHUIMM_RECORD_TRY(depthLine(object.depthLine, field));
            AppearanceCapabilities allowed = scenery;
            allowed.flip = !object.text.has_value(); // A text object can be rotated, not flipped.
            SCHUIMM_RECORD_TRY(appearance(object.appearance, allowed, field));
            if (interfaceScene) {
                SCHUIMM_RECORD_TRY(interfaceItem(object, field));
                if (object.interaction != InteractionPoint{}) {
                    return fail(concat(field, ".interaction"), "interface objects have no interaction approach");
                }
            }
        }
        return {};
    }

    Status script(const std::optional<AssetPath>& script) const
    {
        if (script && script->extension() != ".sch") return fail("script", "must name a script source (.sch)");
        return {};
    }

    Status room(const RoomResource& room) const
    {
        SCHUIMM_RECORD_TRY(script(room.script));
        SCHUIMM_RECORD_TRY(scene(room.layers, room.objects, false));
        if (const auto& map = room.scaleMap) {
            if (map->type == ScaleMap::Type::Linear) {
                if (map->points.size() < 2) return fail("scale_map.points", "a scale map needs at least 2 points");
                for (std::size_t i = 1; i < map->points.size(); ++i) {
                    if (!(map->points[i].y > map->points[i - 1].y)) {
                        return fail(concat("scale_map.points[", i, "].y"), "must be greater than the previous point's y");
                    }
                }
                if (map->image) return fail("scale_map.image", "a linear scale map has no image");
            } else {
                if (!map->image) return fail("scale_map.image", "a texture scale map needs an image");
                if (!map->points.empty()) return fail("scale_map.points", "a texture scale map has no points");
                if (map->minScale > map->maxScale) return fail("scale_map.max_scale", "must be at least min_scale");
            }
        }
        if (room.lightMap && !room.lightMaps.contains(*room.lightMap)) {
            return fail("light_map", concat("no light map '", *room.lightMap, "' in light_maps"));
        }
        std::set<std::string, std::less<>> areaIds;
        std::size_t vertices = 0;
        for (std::size_t i = 0; i < room.walkableAreas.size(); ++i) {
            const WalkableArea& area = room.walkableAreas[i];
            const std::string field = concat("navigation.walkable_areas[", i, "]");
            SCHUIMM_RECORD_TRY(unique(areaIds, area.id, concat(field, ".id")));
            for (const Vec2 point : area.points) {
                if (point.x < 0.0f || point.y < 0.0f || point.x > static_cast<float>(room.size.width) ||
                    point.y > static_cast<float>(room.size.height)) {
                    return fail(concat(field, ".points"), concat("(", point.x, ", ", point.y, ") is outside the room"));
                }
            }
            vertices += area.points.size();
            if (vertices > navigation::maxNavigationVertices) {
                return fail(concat(field, ".points"), concat("a room's walkable areas have at most ",
                                                             navigation::maxNavigationVertices, " points in total"));
            }
        }
        std::set<std::string, std::less<>> regionIds;
        for (std::size_t i = 0; i < room.regions.size(); ++i) {
            const RoomRegion& region = room.regions[i];
            const std::string field = concat("regions[", i, "]");
            SCHUIMM_RECORD_TRY(unique(regionIds, region.id, concat(field, ".id")));
        }
        std::set<std::string, std::less<>> actorIds; // Their own namespace: an actor may share an id with an object.
        for (std::size_t i = 0; i < room.actors.size(); ++i) {
            const ActorPlacement& placement = room.actors[i];
            const std::string field = concat("actors[", i, "]");
            SCHUIMM_RECORD_TRY(unique(actorIds, placement.id, concat(field, ".id")));
            if (placement.scale) {
                if (auto status = checkScale(*placement.scale); !status) return fail(concat(field, ".scale"), status.error().message);
            }
            // Projected and turned, never flipped; its scale is the placement's own `scale`.
            SCHUIMM_RECORD_TRY(appearance(placement.appearance, {.projection = true, .rotation = true}, field));
            if (placement.appearance.scale != Vec2{1.0f, 1.0f}) {
                return fail(concat(field, ".appearance.scale"), "a placement's scale is its own \"scale\"");
            }
        }
        return {};
    }

    Status interfaceScene(const InterfaceResource& scene) const
    {
        SCHUIMM_RECORD_TRY(script(scene.script));
        return this->scene(scene.layers, scene.objects, true);
    }

private:
    const RecordReader& reader_;
};

template <class T, class Fields>
std::vector<std::byte> encode(const CompiledFormat& format, const T& value, Fields fields)
{
    ByteWriter out;
    beginCompiledResource(out, format);
    RecordWriter writer(out);
    [[maybe_unused]] const Status status = fields(writer, value);
    return finishCompiledResource(std::move(out));
}

} // namespace

std::vector<std::byte> encodeRoomRecord(const RoomResource& room)
{
    return encode(roomFormat, room, [](RecordWriter& io, const RoomResource& r) { return roomFields(io, r); });
}

std::vector<std::byte> encodeInterfaceRecord(const InterfaceResource& scene)
{
    return encode(interfaceFormat, scene, [](RecordWriter& io, const InterfaceResource& s) { return interfaceFields(io, s); });
}

Result<RoomResource> decodeRoomRecord(std::span<const std::byte> data, std::string_view sourceName)
{
    auto body = openCompiledResource(data, roomFormat, sourceName);
    if (!body) return std::unexpected(body.error());
    RecordReader reader(*body, compiledResourceHeaderSize, sourceName, roomFormat.what);
    RoomResource room;
    SCHUIMM_RECORD_TRY(roomFields(reader, room));
    SCHUIMM_RECORD_TRY(reader.finish());
    SCHUIMM_RECORD_TRY(Checks(reader).room(room));
    return room;
}

Result<InterfaceResource> decodeInterfaceRecord(std::span<const std::byte> data, std::string_view sourceName)
{
    auto body = openCompiledResource(data, interfaceFormat, sourceName);
    if (!body) return std::unexpected(body.error());
    RecordReader reader(*body, compiledResourceHeaderSize, sourceName, interfaceFormat.what);
    InterfaceResource scene;
    SCHUIMM_RECORD_TRY(interfaceFields(reader, scene));
    SCHUIMM_RECORD_TRY(reader.finish());
    SCHUIMM_RECORD_TRY(Checks(reader).interfaceScene(scene));
    return scene;
}

Result<AssetPath> compiledRoomPath(const AssetPath& room)
{
    if (room.view().ends_with(".room.json")) return compiledResourcePath(room, ".room.json", ".roomb", "a room resource");
    return compiledResourcePath(room, ".json", ".roomb", "a room resource");
}

Result<AssetPath> compiledInterfacePath(const AssetPath& scene)
{
    return compiledResourcePath(scene, ".interface.json", ".interfaceb", "an interface resource");
}

} // namespace schuimm::room

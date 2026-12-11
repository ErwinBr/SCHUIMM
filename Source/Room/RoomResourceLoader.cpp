#include "Room/RoomResourceLoader.h"

#include "Core/Common/StringBuilder.h"
#include "Core/Text/ColorCode.h"
#include "Navigation/NavigationMap.h"
#include "Resource/Json/JsonDecoder.h"
#include "Room/ActorResource.h"
#include "Room/AnimationEndLoader.h"
#include "Room/HitAreaLoader.h"
#include "Room/InterfaceResource.h"
#include "Room/InteractionPointLoader.h"
#include "Room/SceneComposition.h"
#include "Room/SpeechStyleLoader.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace schuimm::room {

namespace {

using json::Json;
using json::element;
using json::member;

constexpr int maxRoomSize = 65536;
constexpr std::uint64_t maxRoomFileBytes = 16u << 20;
constexpr std::size_t maxSceneryLayers = 4096;
constexpr std::size_t maxLightMaps = 64;

class Decoder : public json::Decoder {
public:
    using json::Decoder::Decoder;

    Result<RoomResource> decodeRoot(const Json& root) const
    {
        int version = 0;
        SCHUIMM_JSON_TRY(readVersion(root, "room resource", roomResourceVersion, roomResourceVersion, version));
        SCHUIMM_JSON_TRY(onlyKnown(root, "", {"version", "id", "size", "camera", "script", "layers", "objects",
                                              "scale_map", "light_maps", "light_map", "navigation", "regions", "actors",
                                              "pauseable"}));

        RoomResource room;
        const Json* value = nullptr;
        SCHUIMM_JSON_TRY(required(root, "", "id", value));
        SCHUIMM_JSON_TRY(readIdentifier(*value, "id", room.id));

        SCHUIMM_JSON_TRY(required(root, "", "size", value));
        SCHUIMM_JSON_TRY(readSize(*value, "size", room.size));

        if (const Json* camera = optional(root, "camera")) {
            SCHUIMM_JSON_TRY(readJsonObject(*camera, "camera"));
            SCHUIMM_JSON_TRY(onlyKnown(*camera, "camera", {"position", "zoom", "smoothing", "dead_zone"}));
            if (const Json* position = optional(*camera, "position")) {
                SCHUIMM_JSON_TRY(readPoint(*position, "camera.position", room.camera.position));
            }
            if (const Json* zoom = optional(*camera, "zoom")) {
                SCHUIMM_JSON_TRY(readFloatInRange(*zoom, "camera.zoom", static_cast<double>(minRoomCameraZoom),
                                                  static_cast<double>(maxRoomCameraZoom), room.camera.zoom));
            }
            if (const Json* smoothing = optional(*camera, "smoothing")) {
                SCHUIMM_JSON_TRY(readFloatInRange(*smoothing, "camera.smoothing", 0.0, static_cast<double>(maxCameraSmoothing),
                                                  room.camera.smoothing));
            }
            if (const Json* deadZone = optional(*camera, "dead_zone")) {
                SCHUIMM_JSON_TRY(readPoint(*deadZone, "camera.dead_zone", room.camera.deadZone));
                for (const float half : {room.camera.deadZone.x, room.camera.deadZone.y}) {
                    if (!(half >= 0.0f) || half > maxCameraDeadZone) {
                        return fail("camera.dead_zone", "half extents must be from 0 to 1000000 virtual-screen pixels");
                    }
                }
            }
        }
        if (const Json* script = optional(root, "script")) {
            SCHUIMM_JSON_TRY(readAssetPath(*script, "script", room.script));
            if (room.script->extension() != ".sch") {
                return fail("script", concat("must name a script source (.sch), found '", room.script->view(), "'"));
            }
        }
        if (const Json* pauseable = optional(root, "pauseable")) {
            SCHUIMM_JSON_TRY(readBool(*pauseable, "pauseable", room.pauseable));
        }

        SCHUIMM_JSON_TRY(readVisuals(root, room.layers, room.objects));
        if (const Json* scaleMap = optional(root, "scale_map")) {
            ScaleMap map;
            SCHUIMM_JSON_TRY(readScaleMap(*scaleMap, "scale_map", room.size, map));
            room.scaleMap = std::move(map);
        }
        SCHUIMM_JSON_TRY(readLightMaps(root, room));
        if (const Json* navigation = optional(root, "navigation")) {
            SCHUIMM_JSON_TRY(readNavigation(*navigation, "navigation", room.size, room.walkableAreas));
        }
        if (const Json* regions = optional(root, "regions")) {
            SCHUIMM_JSON_TRY(readArray(*regions, "regions"));
            IdMap regionIds;
            for (std::size_t i = 0; i < regions->size(); ++i) {
                SCHUIMM_JSON_TRY(readRegion((*regions)[i], element("regions", i), regionIds, room.regions));
            }
        }
        if (const Json* actors = optional(root, "actors")) {
            SCHUIMM_JSON_TRY(readArray(*actors, "actors"));
            IdMap actorIds; // Their own namespace: an actor may share an id with an object.
            for (std::size_t i = 0; i < actors->size(); ++i) {
                SCHUIMM_JSON_TRY(readActor((*actors)[i], element("actors", i), actorIds, room.actors));
            }
        }
        return room;
    }

    Result<InterfaceResource> decodeInterface(const Json& root) const
    {
        int version = 0;
        SCHUIMM_JSON_TRY(readVersion(root, "interface resource", 1, 1, version));
        SCHUIMM_JSON_TRY(onlyKnown(root, "", {"version", "id", "script", "position", "visible", "modal", "persistent", "order",
                                              "layers", "objects", "pauseable"}));
        InterfaceResource scene;
        const Json* field = nullptr;
        SCHUIMM_JSON_TRY(required(root, "", "id", field));
        SCHUIMM_JSON_TRY(readIdentifier(*field, "id", scene.id));
        if (const Json* script = optional(root, "script")) {
            SCHUIMM_JSON_TRY(readAssetPath(*script, "script", scene.script));
            if (scene.script->extension() != ".sch") return fail("script", "must name a script source (.sch)");
        }
        if (const Json* position = optional(root, "position")) {
            SCHUIMM_JSON_TRY(readPoint(*position, "position", scene.position));
        }
        if (const Json* visible = optional(root, "visible")) {
            SCHUIMM_JSON_TRY(readBool(*visible, "visible", scene.visible));
        }
        if (const Json* persistent = optional(root, "persistent")) {
            SCHUIMM_JSON_TRY(readBool(*persistent, "persistent", scene.persistent));
        }
        if (const Json* modal = optional(root, "modal")) {
            SCHUIMM_JSON_TRY(readBool(*modal, "modal", scene.modal));
        }
        if (const Json* pauseable = optional(root, "pauseable")) {
            SCHUIMM_JSON_TRY(readBool(*pauseable, "pauseable", scene.pauseable));
        }
        if (const Json* order = optional(root, "order")) {
            if (!order->is_number_integer() ||
                (order->is_number_unsigned() && order->get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))) {
                return fail("order", "expected a signed 64-bit integer");
            }
            scene.order = order->get<std::int64_t>();
        }
        SCHUIMM_JSON_TRY(readVisuals(root, scene.layers, scene.objects, true));
        return scene;
    }

private:
    Status readVisuals(const Json& root, std::vector<SceneryLayerDefinition>& layersOut,
                       std::vector<RoomObjectDefinition>& objectsOut, bool interfaceScene = false) const
    {
        IdMap itemIds; // Layers and objects share one namespace.
        if (const Json* layers = optional(root, "layers")) {
            SCHUIMM_JSON_TRY(readArray(*layers, "layers"));
            if (layers->size() > maxSceneryLayers) {
                return fail("layers", concat("at most ", maxSceneryLayers, " layers, found ", layers->size()));
            }
            for (std::size_t i = 0; i < layers->size(); ++i) {
                SCHUIMM_JSON_TRY(readLayer((*layers)[i], element("layers", i), itemIds, layersOut, interfaceScene));
            }
        }
        if (const Json* objects = optional(root, "objects")) {
            SCHUIMM_JSON_TRY(readArray(*objects, "objects"));
            for (std::size_t i = 0; i < objects->size(); ++i) {
                SCHUIMM_JSON_TRY(readObject((*objects)[i], element("objects", i), itemIds, objectsOut, interfaceScene));
            }
        }
        return {};
    }

    // --- Sections --------------------------------------------------------------------------------

    Status readSize(const Json& value, std::string_view path, Extent2D& out) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"width", "height"}));
        const Json* field = nullptr;
        SCHUIMM_JSON_TRY(required(value, path, "width", field));
        SCHUIMM_JSON_TRY(readInteger(*field, member(path, "width"), 1, maxRoomSize, out.width));
        SCHUIMM_JSON_TRY(required(value, path, "height", field));
        SCHUIMM_JSON_TRY(readInteger(*field, member(path, "height"), 1, maxRoomSize, out.height));
        return {};
    }

    Status readPlacement(const Json& value, std::string_view path, Vec2& position, Vec2& pivot) const
    {
        const Json* field = nullptr;
        SCHUIMM_JSON_TRY(required(value, path, "position", field));
        SCHUIMM_JSON_TRY(readPoint(*field, member(path, "position"), position));
        if (const Json* pivotValue = optional(value, "pivot")) {
            SCHUIMM_JSON_TRY(readPoint(*pivotValue, member(path, "pivot"), pivot));
        }
        return {};
    }

    // `depth` and (unless `line` is null) `depth_line`: room entities only.
    Status readDepth(const Json& value, const std::string& path, bool interfaceScene, std::optional<float>& depth,
                     std::vector<Vec2>* line) const
    {
        for (const char* key : {"depth", "depth_line"}) {
            if (interfaceScene && optional(value, key) != nullptr) {
                return fail(member(path, key), "depth belongs to rooms: interface scenes are ordered by y");
            }
        }
        if (const Json* field = optional(value, "depth")) {
            float stored = 0.0f;
            SCHUIMM_JSON_TRY(readFloatInRange(*field, member(path, "depth"), -json::maxCoordinate, json::maxCoordinate, stored));
            depth = stored;
        }
        const Json* field = line != nullptr ? optional(value, "depth_line") : nullptr;
        if (field == nullptr) return {};
        const std::string linePath = member(path, "depth_line");
        if (!field->is_array()) return fail(linePath, "expected an array of points");
        if (field->size() < 2 || field->size() > maxDepthLinePoints) {
            return fail(linePath, concat("a depth line has 2 to ", maxDepthLinePoints, " points, found ", field->size()));
        }
        for (std::size_t i = 0; i < field->size(); ++i) {
            Vec2 point;
            SCHUIMM_JSON_TRY(readPoint((*field)[i], element(linePath, i), point));
            if (!line->empty() && !(point.x > line->back().x)) {
                return fail(element(linePath, i), "the x coordinates of a depth line must increase strictly from point to point");
            }
            line->push_back(point);
        }
        return {};
    }

    // Projection and appearance keys: parallax and zoom_factor (rooms only), opacity, tint, and
    // where `allowed` says so rotation, flip_x and flip_y.
    Status readAppearance(const Json& value, const std::string& path, AppearanceCapabilities allowed, bool interfaceScene,
                          bool text, Appearance& out) const
    {
        const auto check = [&](const char* key, Status status) -> Status {
            if (!status) return fail(member(path, key), status.error().message);
            return {};
        };
        for (const char* key : {"parallax", "zoom_factor"}) {
            if (interfaceScene && optional(value, key) != nullptr) {
                return fail(member(path, key), "parallax and zoom factors belong to rooms: the camera does not move interface scenes");
            }
        }
        if (const Json* field = optional(value, "parallax")) {
            SCHUIMM_JSON_TRY(readPoint(*field, member(path, "parallax"), out.parallax));
            SCHUIMM_JSON_TRY(check("parallax", checkParallax(out.parallax)));
        }
        if (const Json* field = optional(value, "zoom_factor")) {
            SCHUIMM_JSON_TRY(readFloatInRange(*field, member(path, "zoom_factor"), 0.0, static_cast<double>(maxZoomFactor), out.zoomFactor));
        }
        if (const Json* field = optional(value, "opacity")) {
            SCHUIMM_JSON_TRY(readFloatInRange(*field, member(path, "opacity"), 0.0, 1.0, out.opacity));
        }
        if (const Json* field = optional(value, "tint")) {
            std::string code;
            SCHUIMM_JSON_TRY(readString(*field, member(path, "tint"), code));
            const auto parsed = parseColorCode(code);
            if (!parsed) return fail(member(path, "tint"), concat("'", code, "' is not a colour: write \"#RRGGBB\""));
            SCHUIMM_JSON_TRY(check("tint", checkTint(*parsed)));
            out.tint = *parsed;
        }
        if (const Json* field = optional(value, "rotation"); field != nullptr && allowed.rotation) {
            float degrees = 0.0f;
            SCHUIMM_JSON_TRY(readFloatInRange(*field, member(path, "rotation"), -static_cast<double>(maxRotation), static_cast<double>(maxRotation), degrees));
            out.rotation = *normalizeRotation(degrees);
        }
        for (const char* key : {"flip_x", "flip_y"}) {
            const Json* field = optional(value, key);
            if (field == nullptr || !allowed.flip) continue;
            if (text) return fail(member(path, key), "a text object cannot be flipped (it can be rotated)");
            SCHUIMM_JSON_TRY(readBool(*field, member(path, key), key[5] == 'x' ? out.flipX : out.flipY));
        }
        return {};
    }

    Status readLayer(const Json& value, const std::string& path, IdMap& ids,
                     std::vector<SceneryLayerDefinition>& out, bool interfaceScene) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"id", "sprite", "position", "pivot", "animation_resources", "animations",
                                                 "default_animation", "channels", "visible", "pauseable", "blocks_picking", "depth",
                                                 "depth_line", "parallax", "zoom_factor", "opacity", "tint", "rotation",
                                                 "flip_x", "flip_y", "light_map_enabled", "perspective_scale"}));
        SceneryLayerDefinition layer;
        SCHUIMM_JSON_TRY(readUniqueIdentifier(value, path, ids, layer.id));
        const bool animated = optional(value, "animation_resources") != nullptr || optional(value, "animations") != nullptr ||
                              optional(value, "default_animation") != nullptr;
        if (!animated && optional(value, "channels") != nullptr) {
            return fail(member(path, "channels"), "only an animated layer has playback channels");
        }
        if (const Json* sprite = optional(value, "sprite")) {
            if (animated) {
                return fail(member(path, "sprite"), "a layer has either a static sprite or animations "
                                                    "(animation_resources, animations, default_animation), not both");
            }
            SCHUIMM_JSON_TRY(readAssetPath(*sprite, member(path, "sprite"), layer.sprite));
        } else if (animated) {
            if (optional(value, "pivot") != nullptr) {
                return fail(member(path, "pivot"), "an animated layer takes its pivot from its animation frames");
            }
            ObjectAnimationConfig config;
            SCHUIMM_JSON_TRY(readObjectAnimation(value, path, config));
            layer.animation = std::move(config);
        } else {
            return fail(path, "a layer needs artwork: a sprite or animations "
                              "(animation_resources, animations, default_animation)");
        }
        SCHUIMM_JSON_TRY(readPlacement(value, path, layer.position, layer.pivot));
        if (const Json* visible = optional(value, "visible")) {
            SCHUIMM_JSON_TRY(readBool(*visible, member(path, "visible"), layer.visible));
        }
        if (const Json* pauseable = optional(value, "pauseable")) {
            SCHUIMM_JSON_TRY(readBool(*pauseable, member(path, "pauseable"), layer.pauseable.emplace()));
        }
        if (const Json* blocks = optional(value, "blocks_picking")) {
            SCHUIMM_JSON_TRY(readBool(*blocks, member(path, "blocks_picking"), layer.blocksPicking));
        }
        SCHUIMM_JSON_TRY(readDepth(value, path, interfaceScene, layer.depth, &layer.depthLine));
        SCHUIMM_JSON_TRY(readAppearance(value, path, {true, true, true}, interfaceScene, false, layer.appearance));
        SCHUIMM_JSON_TRY(readEnvironment(value, path, interfaceScene, layer.lightMapEnabled, layer.perspectiveScale));
        out.push_back(std::move(layer));
        return {};
    }

    Status readObject(const Json& value, const std::string& path, IdMap& ids, std::vector<RoomObjectDefinition>& out,
                      bool interfaceScene) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"id", "name", "sprite", "position", "pivot", "animation_resources", "animations",
                                                 "default_animation", "channels", "interactive", "hit_area", "interaction", "text",
                                                 "speech", "pauseable", "depth", "depth_line", "parallax", "zoom_factor",
                                                 "opacity", "tint", "rotation", "flip_x", "flip_y", "light_map_enabled", "perspective_scale"}));
        RoomObjectDefinition object;
        SCHUIMM_JSON_TRY(readUniqueIdentifier(value, path, ids, object.id));
        if (const Json* name = optional(value, "name")) {
            SCHUIMM_JSON_TRY(readString(*name, member(path, "name"), object.name.emplace()));
        }
        const bool animated = optional(value, "animation_resources") != nullptr || optional(value, "animations") != nullptr ||
                              optional(value, "default_animation") != nullptr;
        if (!animated && optional(value, "channels") != nullptr) {
            return fail(member(path, "channels"), "only an animated object has playback channels");
        }
        if (const Json* sprite = optional(value, "sprite")) {
            if (animated) {
                return fail(member(path, "sprite"), "an object has either a static sprite or animations "
                                                    "(animation_resources, animations, default_animation), not both");
            }
            SCHUIMM_JSON_TRY(readAssetPath(*sprite, member(path, "sprite"), object.sprite));
        }
        if (const Json* text = optional(value, "text")) {
            if (animated || optional(value, "sprite") != nullptr) {
                return fail(member(path, "text"), "an object shows text, a static sprite or animations, only one of them");
            }
            if (optional(value, "pivot") != nullptr) {
                return fail(member(path, "pivot"), "a text object is placed by its alignment, not by a pivot");
            }
            SCHUIMM_JSON_TRY(readText(*text, member(path, "text"), object.text.emplace()));
        }
        if (animated) {
            if (optional(value, "pivot") != nullptr) {
                return fail(member(path, "pivot"), "an animated object takes its pivot from its animation frames");
            }
            ObjectAnimationConfig config;
            SCHUIMM_JSON_TRY(readObjectAnimation(value, path, config));
            object.animation = std::move(config);
        }
        SCHUIMM_JSON_TRY(readPlacement(value, path, object.position, object.pivot));
        if (const Json* interactive = optional(value, "interactive")) {
            SCHUIMM_JSON_TRY(readBool(*interactive, member(path, "interactive"), object.interactive));
        }
        if (const Json* pauseable = optional(value, "pauseable")) {
            SCHUIMM_JSON_TRY(readBool(*pauseable, member(path, "pauseable"), object.pauseable.emplace()));
        }
        SCHUIMM_JSON_TRY(readDepth(value, path, interfaceScene, object.depth, &object.depthLine));
        SCHUIMM_JSON_TRY(readAppearance(value, path, {true, true, true}, interfaceScene, object.text.has_value(), object.appearance));
        SCHUIMM_JSON_TRY(readEnvironment(value, path, interfaceScene, object.lightMapEnabled, object.perspectiveScale));
        if (const Json* area = optional(value, "hit_area")) {
            SCHUIMM_JSON_TRY(readHitArea(*this, *area, member(path, "hit_area"), object.hitArea));
        }
        if (const Json* speech = optional(value, "speech")) {
            SCHUIMM_JSON_TRY(readSpeechStyle(*this, *speech, member(path, "speech"), false, object.speech));
        }
        if (const Json* interaction = optional(value, "interaction")) {
            if (interfaceScene) return fail(member(path, "interaction"), "interface objects have no interaction approach");
            SCHUIMM_JSON_TRY(readInteractionPoint(*this, *interaction, member(path, "interaction"), object.interaction));
        }
        out.push_back(std::move(object));
        return {};
    }

    // A text appearance: value, font, colours, outline, alignment, wrapping and spacing.
    Status readText(const Json& value, const std::string& path, TextAppearance& text) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"value", "font", "color", "outline_color", "outline_width",
                                                 "horizontal_alignment", "vertical_alignment", "max_width", "line_spacing"}));
        const Json* field = nullptr;
        SCHUIMM_JSON_TRY(required(value, path, "font", field));
        SCHUIMM_JSON_TRY(readIdentifier(*field, member(path, "font"), text.font));
        if (const Json* v = optional(value, "value")) SCHUIMM_JSON_TRY(readString(*v, member(path, "value"), text.value));
        const auto color = [&](const char* key, std::uint32_t& out) -> Status {
            const Json* c = optional(value, key);
            if (c == nullptr) return {};
            std::string code;
            SCHUIMM_JSON_TRY(readString(*c, member(path, key), code));
            const auto parsed = parseColorCode(code);
            if (!parsed) return fail(member(path, key), concat("'", code, "' is not a colour: write \"#RRGGBB\" or \"#RRGGBBAA\""));
            out = *parsed;
            return {};
        };
        SCHUIMM_JSON_TRY(color("color", text.color));
        SCHUIMM_JSON_TRY(color("outline_color", text.outlineColor));
        if (const Json* w = optional(value, "outline_width")) {
            SCHUIMM_JSON_TRY(readInteger(*w, member(path, "outline_width"), 0, maxTextOutlineWidth, text.outlineWidth));
        }
        const auto alignment = [&](const char* key, std::initializer_list<std::string_view> names, int& out) -> Status {
            const Json* a = optional(value, key);
            if (a == nullptr) return {};
            std::string name;
            SCHUIMM_JSON_TRY(readString(*a, member(path, key), name));
            int index = 0;
            for (const std::string_view candidate : names) {
                if (candidate == name) {
                    out = index;
                    return {};
                }
                ++index;
            }
            std::string expected;
            for (const std::string_view candidate : names) expected += concat(expected.empty() ? "" : ", ", "\"", candidate, "\"");
            return fail(member(path, key), concat("unknown alignment '", name, "' (expected ", expected, ")"));
        };
        int horizontal = 0;
        int vertical = 0;
        SCHUIMM_JSON_TRY(alignment("horizontal_alignment", {"left", "center", "right"}, horizontal));
        SCHUIMM_JSON_TRY(alignment("vertical_alignment", {"top", "middle", "bottom"}, vertical));
        text.horizontal = static_cast<HorizontalAlignment>(horizontal);
        text.vertical = static_cast<VerticalAlignment>(vertical);
        const auto length = [&](const char* key, double maximum, float& out) -> Status {
            const Json* n = optional(value, key);
            if (n == nullptr) return {};
            double number = 0;
            SCHUIMM_JSON_TRY(readNumber(*n, member(path, key), number));
            if (number < 0.0 || number > maximum) {
                return fail(member(path, key), concat("must be between 0 and ", static_cast<int>(maximum), " pixels"));
            }
            out = static_cast<float>(number);
            return {};
        };
        SCHUIMM_JSON_TRY(length("max_width", static_cast<double>(maxTextWidth), text.maxWidth));
        SCHUIMM_JSON_TRY(length("line_spacing", static_cast<double>(maxLineSpacing), text.lineSpacing));
        return {};
    }

    // animation_resources {name: path}, animations {name: {resource, clip}} and
    // default_animation, all three required together. Clip names are checked when the room is
    // loaded, against the animation resources.
    Status readObjectAnimation(const Json& value, const std::string& path, ObjectAnimationConfig& out) const
    {
        const Json* field = nullptr;
        const std::string resourcesPath = member(path, "animation_resources");
        SCHUIMM_JSON_TRY(required(value, path, "animation_resources", field));
        SCHUIMM_JSON_TRY(readJsonObject(*field, resourcesPath));
        if (field->empty()) return fail(resourcesPath, "needs at least one animation resource");
        for (const auto& item : field->items()) {
            const std::string itemPath = member(resourcesPath, item.key());
            SCHUIMM_JSON_TRY(checkName(item.key(), itemPath, "animation resource"));
            std::optional<AssetPath> asset;
            SCHUIMM_JSON_TRY(readAssetPath(item.value(), itemPath, asset));
            out.resources.emplace(item.key(), std::move(*asset));
        }
        const std::string animationsPath = member(path, "animations");
        SCHUIMM_JSON_TRY(required(value, path, "animations", field));
        SCHUIMM_JSON_TRY(readJsonObject(*field, animationsPath));
        if (field->empty()) return fail(animationsPath, "needs at least one animation");
        for (const auto& item : field->items()) {
            const std::string itemPath = member(animationsPath, item.key());
            SCHUIMM_JSON_TRY(checkName(item.key(), itemPath, "animation"));
            SCHUIMM_JSON_TRY(readJsonObject(item.value(), itemPath));
            SCHUIMM_JSON_TRY(onlyKnown(item.value(), itemPath, {"resource", "clip", "on_finish"}));
            ObjectClipMapping mapping;
            const Json* part = nullptr;
            SCHUIMM_JSON_TRY(required(item.value(), itemPath, "resource", part));
            SCHUIMM_JSON_TRY(readString(*part, member(itemPath, "resource"), mapping.resource));
            if (!out.resources.contains(mapping.resource)) {
                return fail(member(itemPath, "resource"),
                            concat("no animation resource '", mapping.resource, "' in animation_resources"));
            }
            SCHUIMM_JSON_TRY(required(item.value(), itemPath, "clip", part));
            SCHUIMM_JSON_TRY(readString(*part, member(itemPath, "clip"), mapping.clip));
            if (const Json* end = optional(item.value(), "on_finish")) {
                SCHUIMM_JSON_TRY(readAnimationEnd(*this, *end, member(itemPath, "on_finish"), mapping.end));
            }
            out.animations.emplace(item.key(), std::move(mapping));
        }
        SCHUIMM_JSON_TRY(required(value, path, "default_animation", field));
        SCHUIMM_JSON_TRY(readIdentifier(*field, member(path, "default_animation"), out.defaultAnimation));
        if (!out.animations.contains(out.defaultAnimation)) {
            return fail(member(path, "default_animation"), concat("no animation '", out.defaultAnimation, "'"));
        }
        if (const Json* channels = optional(value, "channels")) {
            SCHUIMM_JSON_TRY(readChannels(*this, *channels, member(path, "channels"), out.channels));
        }
        return {};
    }

    Status checkName(const std::string& name, const std::string& path, std::string_view what) const
    {
        if (!json::isValidIdentifier(name)) {
            return fail(path, concat("invalid ", what, " name '", name,
                                     "' (letters, digits and '_' only, not starting with a digit)"));
        }
        return {};
    }

    // Environmental participation of a room object or layer (rooms only): light_map_enabled and
    // perspective_scale.
    Status readEnvironment(const Json& value, const std::string& path, bool interfaceScene, bool& lightMapEnabled,
                           bool& perspectiveScale) const
    {
        if (const Json* light = optional(value, "light_map_enabled")) {
            if (interfaceScene) {
                return fail(member(path, "light_map_enabled"), "light maps belong to rooms: interface scenes are not lit");
            }
            SCHUIMM_JSON_TRY(readBool(*light, member(path, "light_map_enabled"), lightMapEnabled));
        }
        if (const Json* scale = optional(value, "perspective_scale")) {
            if (interfaceScene) {
                return fail(member(path, "perspective_scale"), "perspective belongs to rooms: interface scenes have no scale map");
            }
            SCHUIMM_JSON_TRY(readBool(*scale, member(path, "perspective_scale"), perspectiveScale));
        }
        return {};
    }

    // "light_maps": {name: image}, and "light_map": the name selected when the room starts.
    Status readLightMaps(const Json& root, RoomResource& room) const
    {
        if (const Json* maps = optional(root, "light_maps")) {
            SCHUIMM_JSON_TRY(readJsonObject(*maps, "light_maps"));
            if (maps->size() > maxLightMaps) {
                return fail("light_maps", concat("a room has at most ", maxLightMaps, " light maps, found ", maps->size()));
            }
            for (const auto& [name, image] : maps->items()) {
                const std::string path = member("light_maps", name);
                if (!json::isValidIdentifier(name)) {
                    return fail(path, concat("invalid light map name '", name,
                                             "' (letters, digits and '_' only, not starting with a digit)"));
                }
                std::optional<AssetPath> asset;
                SCHUIMM_JSON_TRY(readAssetPath(image, path, asset));
                room.lightMaps.emplace(name, std::move(*asset));
            }
        }
        if (const Json* selected = optional(root, "light_map")) {
            std::string name;
            SCHUIMM_JSON_TRY(readString(*selected, "light_map", name));
            if (!room.lightMaps.contains(name)) {
                return fail("light_map", concat("no light map '", name, "' in light_maps"));
            }
            room.lightMap = std::move(name);
        }
        return {};
    }

    Status readScaleMap(const Json& value, std::string_view path, Extent2D size, ScaleMap& out) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        const Json* field = nullptr;
        std::string type;
        SCHUIMM_JSON_TRY(required(value, path, "type", field));
        SCHUIMM_JSON_TRY(readString(*field, member(path, "type"), type));
        if (type == "texture") return readTextureScaleMap(value, path, out);
        if (type != "linear") {
            return fail(member(path, "type"),
                        concat("unsupported scale map type '", type, "' (supported: linear, texture)"));
        }
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"type", "points"}));
        out.type = ScaleMap::Type::Linear;
        SCHUIMM_JSON_TRY(required(value, path, "points", field));
        const std::string pointsPath = member(path, "points");
        SCHUIMM_JSON_TRY(readArray(*field, pointsPath));
        if (field->size() < 2) {
            return fail(pointsPath, concat("a scale map needs at least 2 points, found ", field->size()));
        }
        for (std::size_t i = 0; i < field->size(); ++i) {
            const Json& point = (*field)[i];
            const std::string pointPath = element(pointsPath, i);
            SCHUIMM_JSON_TRY(readJsonObject(point, pointPath));
            SCHUIMM_JSON_TRY(onlyKnown(point, pointPath, {"y", "scale"}));
            const Json* member_ = nullptr;
            double y = 0.0;
            SCHUIMM_JSON_TRY(required(point, pointPath, "y", member_));
            SCHUIMM_JSON_TRY(readNumber(*member_, member(pointPath, "y"), y));
            if (y < 0.0 || y > size.height) {
                return fail(member(pointPath, "y"), concat("must be within the room (0 to ", size.height, "), found ",
                                                           member_->dump()));
            }
            // Compared as stored (float), so the points stay strictly increasing after conversion.
            if (!out.points.empty() && !(static_cast<float>(y) > out.points.back().y)) {
                return fail(member(pointPath, "y"), concat("must be greater than the previous point's y (",
                                                           static_cast<double>(out.points.back().y), ")"));
            }
            SCHUIMM_JSON_TRY(required(point, pointPath, "scale", member_));
            float storedScale = 1.0f;
            SCHUIMM_JSON_TRY(readFloatInRange(*member_, member(pointPath, "scale"), minScaleMapScale, maxScaleMapScale,
                                              storedScale));
            out.points.push_back(ScalePoint{static_cast<float>(y), storedScale});
        }
        return {};
    }

    Status readTextureScaleMap(const Json& value, std::string_view path, ScaleMap& out) const
    {
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"type", "image", "min_scale", "max_scale"}));
        out.type = ScaleMap::Type::Texture;
        const Json* field = nullptr;
        SCHUIMM_JSON_TRY(required(value, path, "image", field));
        SCHUIMM_JSON_TRY(readAssetPath(*field, member(path, "image"), out.image));
        SCHUIMM_JSON_TRY(required(value, path, "min_scale", field));
        SCHUIMM_JSON_TRY(readFloatInRange(*field, member(path, "min_scale"), minScaleMapScale, maxScaleMapScale, out.minScale));
        SCHUIMM_JSON_TRY(required(value, path, "max_scale", field));
        SCHUIMM_JSON_TRY(readFloatInRange(*field, member(path, "max_scale"), minScaleMapScale, maxScaleMapScale, out.maxScale));
        if (out.minScale > out.maxScale) {
            return fail(member(path, "max_scale"), concat("must be at least min_scale (", static_cast<double>(out.minScale),
                                                          "), found ", field->dump()));
        }
        return {};
    }

    // Walkable areas must lie inside the room, and their number and size are limited so that
    // building the navigation map stays cheap (Navigation/NavigationMap.h).
    Status readNavigation(const Json& value, std::string_view path, Extent2D size, std::vector<WalkableArea>& out) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"walkable_areas"}));
        const Json* areas = optional(value, "walkable_areas");
        if (areas == nullptr) return {};
        const std::string areasPath = member(path, "walkable_areas");
        SCHUIMM_JSON_TRY(readArray(*areas, areasPath));
        if (areas->size() > navigation::maxNavigationPolygons) {
            return fail(areasPath, concat("a room has at most ", navigation::maxNavigationPolygons,
                                          " walkable areas, found ", areas->size()));
        }
        IdMap ids;
        std::size_t vertices = 0;
        for (std::size_t i = 0; i < areas->size(); ++i) {
            const Json& area = (*areas)[i];
            const std::string areaPath = element(areasPath, i);
            SCHUIMM_JSON_TRY(readJsonObject(area, areaPath));
            SCHUIMM_JSON_TRY(onlyKnown(area, areaPath, {"id", "points"}));
            WalkableArea walkable;
            SCHUIMM_JSON_TRY(readUniqueIdentifier(area, areaPath, ids, walkable.id));
            const Json* points = nullptr;
            SCHUIMM_JSON_TRY(required(area, areaPath, "points", points));
            const std::string pointsPath = member(areaPath, "points");
            SCHUIMM_JSON_TRY(readSimplePolygon(*this, *points, pointsPath, walkable.points));
            for (std::size_t p = 0; p < walkable.points.size(); ++p) {
                const Vec2 point = walkable.points[p];
                if (point.x < 0.0f || point.y < 0.0f || point.x > static_cast<float>(size.width) ||
                    point.y > static_cast<float>(size.height)) {
                    return fail(element(pointsPath, p), concat("(", point.x, ", ", point.y, ") is outside the room (0 to ",
                                                               size.width, " x 0 to ", size.height, ")"));
                }
            }
            vertices += walkable.points.size();
            if (vertices > navigation::maxNavigationVertices) {
                return fail(pointsPath, concat("a room's walkable areas have at most ", navigation::maxNavigationVertices,
                                               " points in total"));
            }
            out.push_back(std::move(walkable));
        }
        return {};
    }

    Status readActor(const Json& value, const std::string& path, IdMap& ids, std::vector<ActorPlacement>& out) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(onlyKnown(value, path,
                                   {"id", "name", "actor", "position", "facing", "animation", "scale", "visible", "walk_speed",
                                    "interactive", "hit_area", "depth", "parallax", "zoom_factor", "opacity", "tint",
                                    "light_map_enabled"}));
        std::string id;
        SCHUIMM_JSON_TRY(readUniqueIdentifier(value, path, ids, id));
        const Json* field = nullptr;
        std::optional<AssetPath> actor;
        SCHUIMM_JSON_TRY(required(value, path, "actor", field));
        SCHUIMM_JSON_TRY(readAssetPath(*field, member(path, "actor"), actor));
        ActorPlacement placement{std::move(id), std::move(*actor), {}, {}, {}, {}, {}, {}};
        if (const Json* name = optional(value, "name")) {
            SCHUIMM_JSON_TRY(readString(*name, member(path, "name"), placement.name.emplace()));
        }
        SCHUIMM_JSON_TRY(required(value, path, "position", field));
        SCHUIMM_JSON_TRY(readPoint(*field, member(path, "position"), placement.position));
        if (const Json* facing = optional(value, "facing")) {
            std::string name;
            const std::string facingPath = member(path, "facing");
            SCHUIMM_JSON_TRY(readString(*facing, facingPath, name));
            placement.facing = parseFacing(name);
            if (!placement.facing) {
                return fail(facingPath, concat("unknown facing '", name,
                                               "' (north, north_east, east, south_east, south, south_west, west, north_west)"));
            }
        }
        if (const Json* animation = optional(value, "animation")) {
            std::string name;
            SCHUIMM_JSON_TRY(readIdentifier(*animation, member(path, "animation"), name));
            placement.animation = std::move(name);
        }
        if (const Json* scale = optional(value, "scale")) {
            float stored = 1.0f;
            SCHUIMM_JSON_TRY(readFloatInRange(*scale, member(path, "scale"), minActorScale, maxActorScale, stored));
            placement.scale = stored;
        }
        SCHUIMM_JSON_TRY(readDepth(value, path, false, placement.depth, nullptr));
        SCHUIMM_JSON_TRY(readAppearance(value, path, {.projection = true}, false, false, placement.appearance));
        if (const Json* speed = optional(value, "walk_speed")) {
            float stored = 1.0f;
            SCHUIMM_JSON_TRY(readFloatInRange(*speed, member(path, "walk_speed"), minWalkSpeed, maxWalkSpeed, stored));
            placement.walkSpeed = stored;
        }
        if (const Json* visible = optional(value, "visible")) {
            bool stored = true;
            SCHUIMM_JSON_TRY(readBool(*visible, member(path, "visible"), stored));
            placement.visible = stored;
        }
        if (const Json* interactive = optional(value, "interactive")) {
            bool stored = true;
            SCHUIMM_JSON_TRY(readBool(*interactive, member(path, "interactive"), stored));
            placement.interactive = stored;
        }
        if (const Json* area = optional(value, "hit_area")) {
            SCHUIMM_JSON_TRY(readHitArea(*this, *area, member(path, "hit_area"), placement.hitArea));
        }
        if (const Json* light = optional(value, "light_map_enabled")) {
            SCHUIMM_JSON_TRY(readBool(*light, member(path, "light_map_enabled"), placement.lightMapEnabled.emplace()));
        }
        out.push_back(std::move(placement));
        return {};
    }

    Status readRegion(const Json& value, const std::string& path, IdMap& ids, std::vector<RoomRegion>& out) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        RoomRegion region;
        const Json* field = nullptr;
        std::string type;
        SCHUIMM_JSON_TRY(required(value, path, "type", field));
        SCHUIMM_JSON_TRY(readString(*field, member(path, "type"), type));
        if (type == "rectangle") {
            SCHUIMM_JSON_TRY(onlyKnown(value, path, {"id", "type", "position", "size"}));
            SCHUIMM_JSON_TRY(readUniqueIdentifier(value, path, ids, region.id));
            region.shape = RoomRegion::Shape::Rectangle;
            Vec2 position;
            Vec2 size;
            SCHUIMM_JSON_TRY(required(value, path, "position", field));
            SCHUIMM_JSON_TRY(readPoint(*field, member(path, "position"), position));
            SCHUIMM_JSON_TRY(required(value, path, "size", field));
            SCHUIMM_JSON_TRY(readPoint(*field, member(path, "size"), size));
            if (!(size.x > 0.0f) || !(size.y > 0.0f)) {
                return fail(member(path, "size"), concat("width and height must be positive, found [", size.x, ", ",
                                                         size.y, "]"));
            }
            region.rectangle = RectF{position.x, position.y, size.x, size.y};
        } else if (type == "polygon") {
            SCHUIMM_JSON_TRY(onlyKnown(value, path, {"id", "type", "points"}));
            SCHUIMM_JSON_TRY(readUniqueIdentifier(value, path, ids, region.id));
            region.shape = RoomRegion::Shape::Polygon;
            SCHUIMM_JSON_TRY(required(value, path, "points", field));
            SCHUIMM_JSON_TRY(readSimplePolygon(*this, *field, member(path, "points"), region.points));
        } else {
            return fail(member(path, "type"),
                        concat("unsupported region type '", type, "' (supported: rectangle, polygon)"));
        }
        out.push_back(std::move(region));
        return {};
    }

};

} // namespace

bool isValidRoomIdentifier(std::string_view text) noexcept
{
    return json::isValidIdentifier(text);
}

Result<RoomResource> decodeRoomResource(std::span<const std::byte> data, std::string_view sourceName)
{
    const Decoder decoder(sourceName);
    return json::decodeDocument<RoomResource>(decoder, data, [&decoder](const Json& root) { return decoder.decodeRoot(root); });
}

Status verifyRoomAssets(const RoomResource& room, const AssetLocator& locator, std::string_view sourceName)
{
    const auto check = [&](const AssetPath& asset, const std::string& path) -> Status {
        auto info = locator.info(asset);
        if (!info) return makeError(info.error().code, concat(sourceName, ": ", path, ": ", info.error().message));
        if (info->type != fs::FileType::Regular) {
            return makeError(ErrorCode::NotFound,
                             concat(sourceName, ": ", path, ": asset '", asset.view(), "' is not a regular file"));
        }
        return {};
    };
    for (std::size_t i = 0; i < room.layers.size(); ++i) {
        const SceneryLayerDefinition& layer = room.layers[i];
        if (layer.sprite) SCHUIMM_JSON_TRY(check(*layer.sprite, member(element("layers", i), "sprite")));
        if (layer.animation) {
            for (const auto& [name, resource] : layer.animation->resources) {
                SCHUIMM_JSON_TRY(check(resource, member(member(element("layers", i), "animation_resources"), name)));
            }
        }
    }
    for (std::size_t i = 0; i < room.objects.size(); ++i) {
        if (room.objects[i].sprite) {
            SCHUIMM_JSON_TRY(check(*room.objects[i].sprite, member(element("objects", i), "sprite")));
        }
        if (room.objects[i].animation) {
            for (const auto& [name, resource] : room.objects[i].animation->resources) {
                SCHUIMM_JSON_TRY(check(resource, member(member(element("objects", i), "animation_resources"), name)));
            }
        }
    }
    for (std::size_t i = 0; i < room.actors.size(); ++i) {
        SCHUIMM_JSON_TRY(check(room.actors[i].actor, member(element("actors", i), "actor")));
    }
    for (const auto& [name, image] : room.lightMaps) SCHUIMM_JSON_TRY(check(image, member("light_maps", name)));
    if (room.scaleMap && room.scaleMap->image) SCHUIMM_JSON_TRY(check(*room.scaleMap->image, "scale_map.image"));
    return {};
}

Result<RoomResource> loadRoomResource(const AssetLocator& locator, const AssetPath& asset)
{
    auto bytes = locator.readBytes(asset, maxRoomFileBytes);
    if (!bytes) return std::unexpected(bytes.error());
    auto room = decodeRoomResource(*bytes, asset.view());
    if (!room) return room;
    SCHUIMM_JSON_TRY(verifyRoomAssets(*room, locator, asset.view()));
    return room;
}

Result<InterfaceResource> loadInterfaceResource(const AssetLocator& locator, const AssetPath& path)
{
    auto bytes = locator.readBytes(path, maxRoomFileBytes);
    if (!bytes) return std::unexpected(bytes.error());
    const Decoder decoder(path.view());
    return json::decodeDocument<InterfaceResource>(decoder, *bytes, [&decoder](const Json& root) {
        return decoder.decodeInterface(root);
    });
}

} // namespace schuimm::room

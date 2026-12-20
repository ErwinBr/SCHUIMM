// Compiled rooms and interfaces (SceneRecords.h): every authored room and interface decodes from
// its record to the resource the JSON loader returns (defaults, omissions and order included),
// writing is deterministic, and damaged, foreign or invalid records are rejected with the field.

#include "TestFramework.h"

#include "Core/Common/BinaryIO.h"
#include "Core/Common/Crc32.h"
#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/CompiledResource.h"
#include "Room/InterfaceResource.h"
#include "Room/RoomResourceLoader.h"
#include "Room/SceneRecords.h"

#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

using namespace schuimm;
using namespace schuimm::room;

namespace {

std::span<const std::byte> bytesOf(std::string_view text)
{
    return {reinterpret_cast<const std::byte*>(text.data()), text.size()};
}

std::vector<std::byte> readFile(const std::string& file)
{
    auto bytes = fs::readFile(file);
    REQUIRE(bytes.has_value());
    return std::move(*bytes);
}

// The files below `root` whose names end in `suffix`, as paths relative to `root`.
void findFiles(const std::string& root, const std::string& relative, std::string_view suffix, std::vector<std::string>& out)
{
    const auto entries = fs::listDirectory(relative.empty() ? root : path::join(root, relative));
    REQUIRE(entries.has_value());
    for (const auto& entry : *entries) {
        const std::string name = relative.empty() ? entry.name : concat(relative, "/", entry.name);
        if (entry.type == fs::FileType::Directory) findFiles(root, name, suffix, out);
        else if (entry.name.ends_with(suffix)) out.push_back(name);
    }
}

// A room using every field of the format, with values off their defaults where possible.
const char* const richRoom = R"({
    "version": 1,
    "id": "rich",
    "size": { "width": 1280, "height": 720 },
    "camera": { "position": [320, 200], "zoom": 1.5, "smoothing": 0, "dead_zone": [40, 12.5] },
    "script": "Rooms/Rich.sch",
    "pauseable": false,
    "layers": [
        { "id": "sky", "sprite": "Rooms/sky.png", "position": [0, 0], "pivot": [2, 3], "visible": false,
          "pauseable": false, "blocks_picking": true, "parallax": [0.5, 0.25], "zoom_factor": 0.5,
          "opacity": 0.75, "tint": "#FFEECC", "scale": [2, 1.5], "rotation": -90, "flip_x": true,
          "light_map_enabled": true, "perspective_scale": true },
        { "id": "flag", "position": [100, 50], "depth": 300, "depth_line": [[-10, 2], [0, 0], [10, -2]],
          "animation_resources": { "main": "Rooms/flag.anim.json", "other": "Rooms/flag2.anim.json" },
          "animations": { "wave": { "resource": "main", "clip": "wave", "on_finish": "release" },
                          "still": { "resource": "other", "clip": "still" } },
          "default_animation": "wave", "channels": ["wind", "gust"] }
    ],
    "objects": [
        { "id": "door", "name": "Old door", "sprite": "Rooms/door.png", "position": [500, 400], "pivot": [20, 80],
          "interactive": false, "pauseable": true, "hit_area": { "type": "polygon", "points": [[0, 0], [40, 0], [20, 30]] },
          "interaction": { "offset": [0, 20], "direction": "north_west" },
          "speech": { "font": "main", "color": "#FF0000", "outline_color": "#000000AA", "outline_width": 2, "offset": [0, -90] },
          "depth": 410.5, "flip_y": true },
        { "id": "sign", "position": [640, 100],
          "text": { "value": "Welcome", "font": "main", "color": "#FFFFFF80", "outline_color": "#102030",
                    "outline_width": 3, "horizontal_alignment": "center", "vertical_alignment": "bottom",
                    "max_width": 300, "line_spacing": 4 },
          "rotation": 12, "hit_area": { "type": "rectangle", "position": [-5, -6], "size": [10, 12] } },
        { "id": "marker", "position": [1, 2] },
        { "id": "fan", "position": [700, 300], "pauseable": false,
          "animation_resources": { "fan": "Rooms/fan.anim.json" },
          "animations": { "spin": { "resource": "fan", "clip": "spin" } }, "default_animation": "spin" }
    ],
    "scale_map": { "type": "texture", "image": "Rooms/scale.png", "min_scale": 0.5, "max_scale": 2 },
    "light_maps": { "night": "Rooms/night.png", "day": "Rooms/day.png" },
    "light_map": "night",
    "navigation": { "walkable_areas": [ { "id": "floor", "points": [[0, 400], [1280, 400], [1280, 720], [0, 720]] },
                                        { "id": "ledge", "points": [[10, 10], [60, 10], [35, 40]] } ] },
    "regions": [ { "id": "exit", "type": "rectangle", "position": [1200, 400], "size": [80, 320] },
                 { "id": "pond", "type": "polygon", "points": [[100, 500], [200, 500], [150, 600]] } ],
    "actors": [
        { "id": "hero", "name": "Hero", "actor": "Actors/Hero/hero.actor.json", "position": [300, 600], "facing": "south_east",
          "animation": "idle", "scale": [1.25, 1.5], "visible": false, "walk_speed": 2.5, "interactive": false,
          "hit_area": { "type": "rectangle", "position": [-20, -100], "size": [40, 100] }, "depth": 12,
          "parallax": [1.1, 1], "zoom_factor": 0.9, "opacity": 0.5, "tint": "#80FF80", "rotation": 370,
          "light_map_enabled": false },
        { "id": "door", "actor": "Actors/Hero/hero.actor.json", "position": [900, 650] }
    ]
})";

const char* const linearRoom = R"({
    "version": 1, "id": "plain", "size": { "width": 64, "height": 64 },
    "scale_map": { "type": "linear", "points": [ { "y": 0, "scale": 0.5 }, { "y": 32.5, "scale": 1 }, { "y": 64, "scale": 3 } ] }
})";

const char* const richInterface = R"({
    "version": 1, "id": "menu", "script": "UI/Menu.sch", "position": [12, -4], "visible": true, "modal": true,
    "persistent": true, "order": -9007199254740993, "pauseable": false,
    "layers": [ { "id": "panel", "sprite": "UI/panel.png", "position": [0, 0], "opacity": 0.9, "rotation": 45 } ],
    "objects": [
        { "id": "title", "position": [100, 20], "text": { "value": "Menu", "font": "main" } },
        { "id": "close", "sprite": "UI/close.png", "position": [180, 4], "pauseable": true,
          "hit_area": { "type": "rectangle", "position": [0, 0], "size": [16, 16] } },
        { "id": "spinner", "position": [90, 90], "animation_resources": { "ui": "UI/ui.anim.json" },
          "animations": { "spin": { "resource": "ui", "clip": "spin" } }, "default_animation": "spin" }
    ]
})";

RoomResource jsonRoom(std::string_view text, std::string_view name = "Rooms/Rich.room.json")
{
    auto room = decodeRoomResource(bytesOf(text), name);
    if (!room) std::printf("    %s\n", room.error().message.c_str());
    REQUIRE(room.has_value());
    return std::move(*room);
}

InterfaceResource jsonInterface(std::string_view text, std::string_view name = "UI/Menu.interface.json")
{
    auto scene = decodeInterfaceResource(bytesOf(text), name);
    if (!scene) std::printf("    %s\n", scene.error().message.c_str());
    REQUIRE(scene.has_value());
    return std::move(*scene);
}

// The record round trip: equal resource, equal bytes when written again.
void checkRoomRoundTrip(const RoomResource& room, std::string_view name)
{
    const std::vector<std::byte> bytes = encodeRoomRecord(room);
    auto decoded = decodeRoomRecord(bytes, name);
    if (!decoded) std::printf("    %s\n", decoded.error().message.c_str());
    REQUIRE(decoded.has_value());
    CHECK(*decoded == room);
    CHECK(encodeRoomRecord(*decoded) == bytes);
}

void checkInterfaceRoundTrip(const InterfaceResource& scene, std::string_view name)
{
    const std::vector<std::byte> bytes = encodeInterfaceRecord(scene);
    auto decoded = decodeInterfaceRecord(bytes, name);
    if (!decoded) std::printf("    %s\n", decoded.error().message.c_str());
    REQUIRE(decoded.has_value());
    CHECK(*decoded == scene);
    CHECK(encodeInterfaceRecord(*decoded) == bytes);
}

// The size and checksum of a record whose body a test changed.
void reseal(std::vector<std::byte>& bytes)
{
    for (std::size_t i = 0; i < 4; ++i) {
        bytes[12 + i] = static_cast<std::byte>((bytes.size() >> (8 * i)) & 0xFFu);
    }
    const std::uint32_t crc = crc32(std::span<const std::byte>(bytes).subspan(compiledResourceHeaderSize));
    for (std::size_t i = 0; i < 4; ++i) bytes[16 + i] = static_cast<std::byte>((crc >> (8 * i)) & 0xFFu);
}

// An invalid resource the writer still writes (it trusts its input): the reader must reject it
// with `expected` in the message.
void checkRoomRejected(const std::function<void(RoomResource&)>& change, std::string_view expected)
{
    RoomResource room = jsonRoom(richRoom);
    change(room);
    auto decoded = decodeRoomRecord(encodeRoomRecord(room), "Rooms/Rich.room.json");
    REQUIRE(!decoded.has_value());
    CHECK(decoded.error().code == ErrorCode::InvalidData);
    if (decoded.error().message.find(expected) == std::string::npos) {
        std::printf("    expected '%.*s' in: %s\n", static_cast<int>(expected.size()), expected.data(),
                    decoded.error().message.c_str());
        CHECK(false);
    }
}

void checkInterfaceRejected(const std::function<void(InterfaceResource&)>& change, std::string_view expected)
{
    InterfaceResource scene = jsonInterface(richInterface);
    change(scene);
    auto decoded = decodeInterfaceRecord(encodeInterfaceRecord(scene), "UI/Menu.interface.json");
    REQUIRE(!decoded.has_value());
    CHECK(decoded.error().code == ErrorCode::InvalidData);
    if (decoded.error().message.find(expected) == std::string::npos) {
        std::printf("    expected '%.*s' in: %s\n", static_cast<int>(expected.size()), expected.data(),
                    decoded.error().message.c_str());
        CHECK(false);
    }
}

} // namespace

SCHUIMM_TEST(SceneRecords_EveryAuthoredRoomAndInterfaceRoundTrips)
{
    std::size_t rooms = 0;
    std::size_t interfaces = 0;
    for (const char* root : {SCHUIMM_ACTOR_DEMO_ASSET_DIR, SCHUIMM_ROOM_EXAMPLES_DIR}) {
        std::vector<std::string> files;
        findFiles(root, {}, ".room.json", files);
        for (const std::string& file : files) {
            const std::vector<std::byte> bytes = readFile(path::join(root, file));
            checkRoomRoundTrip(jsonRoom(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), file), file);
            ++rooms;
        }
        files.clear();
        findFiles(root, {}, ".interface.json", files);
        for (const std::string& file : files) {
            const std::vector<std::byte> bytes = readFile(path::join(root, file));
            auto scene = decodeInterfaceResource(bytes, file);
            REQUIRE(scene.has_value());
            checkInterfaceRoundTrip(*scene, file);
            ++interfaces;
        }
    }
    std::printf("    %zu rooms, %zu interfaces\n", rooms, interfaces);
    CHECK(rooms >= 6);
    CHECK(interfaces >= 9);
}

// Every field, defaults and omissions: an unset object "pauseable" stays unset (the object then
// follows its room), set ones keep their value, and collections keep their authored order.
SCHUIMM_TEST(SceneRecords_KeepDefaultsOmissionsAndOrder)
{
    const RoomResource room = jsonRoom(richRoom);
    checkRoomRoundTrip(room, "Rooms/Rich.room.json");
    checkRoomRoundTrip(jsonRoom(linearRoom, "Rooms/Plain.room.json"), "Rooms/Plain.room.json");
    checkRoomRoundTrip(jsonRoom(R"({ "version": 1, "id": "bare", "size": { "width": 1, "height": 1 } })"), "Rooms/Bare.room.json");
    checkInterfaceRoundTrip(jsonInterface(richInterface), "UI/Menu.interface.json");
    checkInterfaceRoundTrip(jsonInterface(R"({ "version": 1, "id": "empty" })"), "UI/Empty.interface.json");

    const auto decoded = decodeRoomRecord(encodeRoomRecord(room), "Rooms/Rich.room.json");
    REQUIRE(decoded.has_value());
    REQUIRE(decoded->objects.size() == 4);
    CHECK(decoded->objects[0].id == "door");
    CHECK(decoded->objects[3].id == "fan");
    CHECK(decoded->objects[0].pauseable == std::optional<bool>(true));
    CHECK(!decoded->objects[1].pauseable.has_value());
    CHECK(!decoded->objects[2].pauseable.has_value());
    CHECK(decoded->objects[3].pauseable == std::optional<bool>(false));
    CHECK(!decoded->layers[1].pauseable.has_value());
    CHECK(!decoded->pauseable);
    CHECK(decoded->objects[2].interactive);                    // The default.
    CHECK(decoded->objects[2].appearance == Appearance{});      // Defaults throughout.
    CHECK(!decoded->actors[1].visible.has_value());             // Unset: the actor resource's default.
    CHECK(!decoded->actors[1].lightMapEnabled.has_value());
    CHECK(decoded->actors[0].lightMapEnabled == std::optional<bool>(false));
    CHECK(decoded->actors[0].appearance.rotation == 10.0f);     // Normalized by the JSON loader.
    CHECK(decoded->regions[0].id == "exit");
    CHECK(decoded->walkableAreas[1].id == "ledge");
    CHECK(decoded->layers[1].animation->channels == std::vector<std::string>({"wind", "gust"}));
}

SCHUIMM_TEST(SceneRecords_WritingIsDeterministicAndKindsDiffer)
{
    const RoomResource room = jsonRoom(richRoom);
    CHECK(encodeRoomRecord(room) == encodeRoomRecord(jsonRoom(richRoom)));
    const auto scene = encodeInterfaceRecord(jsonInterface(richInterface));
    auto asRoom = decodeRoomRecord(scene, "UI/Menu.interface.json");
    REQUIRE(!asRoom.has_value());
    CHECK(asRoom.error().message.find("not a compiled room (wrong magic)") != std::string::npos);
    auto asInterface = decodeInterfaceRecord(encodeRoomRecord(room), "Rooms/Rich.room.json");
    REQUIRE(!asInterface.has_value());
    CHECK(asInterface.error().message.find("not a compiled interface (wrong magic)") != std::string::npos);
}

// Damaged files: every truncation of the body (resealed, so the reader meets the short body
// itself), a flipped byte, trailing bytes and another format version.
SCHUIMM_TEST(SceneRecords_RejectDamagedAndForeignFiles)
{
    const std::vector<std::byte> good = encodeRoomRecord(jsonRoom(richRoom));
    for (std::size_t size = compiledResourceHeaderSize; size < good.size(); ++size) {
        std::vector<std::byte> cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(size));
        reseal(cut);
        auto decoded = decodeRoomRecord(cut, "Rooms/Rich.room.json");
        REQUIRE(!decoded.has_value());
        CHECK(decoded.error().code == ErrorCode::InvalidData);
    }
    std::vector<std::byte> flipped = good;
    flipped[flipped.size() / 2] ^= std::byte{0x40};
    auto damaged = decodeRoomRecord(flipped, "Rooms/Rich.room.json");
    REQUIRE(!damaged.has_value());
    CHECK(damaged.error().message.find("Rooms/Rich.room.json: compiled room: checksum mismatch") != std::string::npos);

    std::vector<std::byte> longer = good;
    longer.push_back(std::byte{0});
    reseal(longer);
    auto trailing = decodeRoomRecord(longer, "Rooms/Rich.room.json");
    REQUIRE(!trailing.has_value());
    CHECK(trailing.error().message.find("1 unexpected bytes") != std::string::npos);

    std::vector<std::byte> future = good;
    future[6] = std::byte{1}; // Minor 1: newer than this engine reads.
    auto unsupported = decodeRoomRecord(future, "Rooms/Rich.room.json");
    REQUIRE(!unsupported.has_value());
    CHECK(unsupported.error().code == ErrorCode::Unsupported);
    CHECK(unsupported.error().message.find("format 1.1 is not supported") != std::string::npos);
}

// Values the JSON loader never returns: each is rejected with the field it is in.
SCHUIMM_TEST(SceneRecords_RejectInvalidContent)
{
    const float nan = std::numeric_limits<float>::quiet_NaN();
    checkRoomRejected([](RoomResource& r) { r.size.width = 0; }, "compiled room: size.width: 0 is outside 1 to 65536");
    checkRoomRejected([](RoomResource& r) { r.id = "9lives"; }, "compiled room: id: '9lives' is not an identifier");
    checkRoomRejected([nan](RoomResource& r) { r.objects[2].position.x = nan; }, "objects[2].position:");
    checkRoomRejected([](RoomResource& r) { r.objects[1].id = "door"; }, "objects[1].id: duplicate id 'door'");
    checkRoomRejected([](RoomResource& r) { r.layers[0].id = "door"; }, "objects[0].id: duplicate id 'door'");
    checkRoomRejected([](RoomResource& r) { r.layers[1].sprite = AssetPath::parse("a.png").value(); },
                      "layers[1]: a layer has either a static sprite or animations");
    checkRoomRejected([](RoomResource& r) { r.objects[0].text = r.objects[1].text; }, "objects[0]: an object shows text");
    checkRoomRejected([](RoomResource& r) { r.layers[1].animation->defaultAnimation = "gone"; },
                      "layers[1].animation.default_animation: no animation 'gone'");
    checkRoomRejected([](RoomResource& r) { r.layers[1].animation->animations.begin()->second.resource = "nope"; },
                      "layers[1].animation.animations.still.resource: no animation resource 'nope'");
    checkRoomRejected([](RoomResource& r) { r.layers[1].animation->channels.push_back("base"); }, "layers[1].animation.channels");
    checkRoomRejected([](RoomResource& r) { r.objects[0].hitArea = std::vector<Vec2>{{0, 0}, {10, 10}, {10, 0}, {0, 10}}; },
                      "objects[0].hit_area.points:");
    checkRoomRejected([](RoomResource& r) { r.layers[1].depthLine[2].x = -20.0f; }, "layers[1].depth_line[2]");
    checkRoomRejected([](RoomResource& r) { r.layers[0].appearance.tint = 0xFFFFFF00u; }, "layers[0].appearance: it: a tint");
    checkRoomRejected([](RoomResource& r) { r.objects[1].appearance.flipX = true; }, "objects[1].appearance: it: it cannot be flipped");
    checkRoomRejected([](RoomResource& r) { r.objects[0].speech.animation = "talk"; }, "objects[0].speech: only actors");
    checkRoomRejected([](RoomResource& r) { r.objects[0].text = TextAppearance{.value = "x", .font = "main", .horizontal = static_cast<HorizontalAlignment>(7)}; r.objects[0].sprite.reset(); },
                      "objects[0].text.horizontal_alignment: unknown value 7");
    checkRoomRejected([](RoomResource& r) { r.actors[0].facing = static_cast<Facing>(9); }, "actors[0].facing: unknown value 9");
    checkRoomRejected([](RoomResource& r) { r.actors[0].walkSpeed = 0.0f; }, "actors[0].walk_speed:");
    checkRoomRejected([](RoomResource& r) { r.actors[1].id = "hero"; }, "actors[1].id: duplicate id 'hero'");
    checkRoomRejected([](RoomResource& r) { r.actors[0].appearance.flipX = true; }, "actors[0].appearance");
    checkRoomRejected([](RoomResource& r) { r.lightMap = "dusk"; }, "light_map: no light map 'dusk'");
    checkRoomRejected([](RoomResource& r) { r.script = AssetPath::parse("Rooms/Rich.txt").value(); }, "script: must name a script source");
    checkRoomRejected([](RoomResource& r) { r.scaleMap->minScale = 3.0f; }, "scale_map.max_scale: must be at least min_scale");
    checkRoomRejected([](RoomResource& r) { r.walkableAreas[1].points[0].x = -1.0f; }, "navigation.walkable_areas[1].points");
    checkRoomRejected([](RoomResource& r) { r.regions[0].rectangle.width = 0.0f; }, "regions[0].size: width and height must be positive");
    checkRoomRejected([](RoomResource& r) { r.camera.zoom = 0.0f; }, "camera.zoom:");
    checkRoomRejected([](RoomResource& r) { r.camera.deadZone.y = -1.0f; }, "camera.dead_zone");

    RoomResource linear = jsonRoom(linearRoom, "Rooms/Plain.room.json");
    linear.scaleMap->points[2].y = 10.0f;
    auto unordered = decodeRoomRecord(encodeRoomRecord(linear), "Rooms/Plain.room.json");
    REQUIRE(!unordered.has_value());
    CHECK(unordered.error().message.find("scale_map.points[2].y: must be greater than the previous point's y") != std::string::npos);

    checkInterfaceRejected([](InterfaceResource& s) { s.objects[1].depth = 3.0f; }, "objects[1]: depth belongs to rooms");
    checkInterfaceRejected([](InterfaceResource& s) { s.layers[0].appearance.parallax = {0.5f, 1.0f}; },
                           "layers[0].appearance: it: it has no parallax");
    checkInterfaceRejected([](InterfaceResource& s) { s.objects[1].interaction.direction = Facing::North; },
                           "objects[1].interaction: interface objects have no interaction approach");
    checkInterfaceRejected([](InterfaceResource& s) { s.layers[0].lightMapEnabled = true; }, "layers[0]: light maps belong to rooms");
}

SCHUIMM_TEST(SceneRecords_RequireTypedFilenames)
{
    const auto generic = AssetPath::parse("Rooms/Hall.json").value();
    CHECK(!compiledRoomPath(generic));
    CHECK(!compiledInterfacePath(generic));
    CHECK(!compiledRoomPath(AssetPath::parse("Rooms/.room.json").value()));
    CHECK(!decodeRoomResource(bytesOf(richRoom), generic.view()));
}

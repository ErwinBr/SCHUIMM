// Room resources: JSON parsing and validation, asset verification, compiled script association
// and room instances (object handles, state, coroutines).

#include "ScriptTestSupport.h"
#include "TestAssets.h"
#include "TestFramework.h"

#include "Core/Logging/Logger.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Room/RoomInstance.h"
#include "Room/RoomLibrary.h"
#include "Room/RoomResourceLoader.h"
#include "Room/RoomScript.h"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace schuimm;
using namespace schuimm::room;
using Json = nlohmann::json;

namespace {

constexpr std::string_view roomName = "Rooms/Kitchen/Kitchen.room.json";

std::span<const std::byte> bytesOf(std::string_view text)
{
    return {reinterpret_cast<const std::byte*>(text.data()), text.size()};
}

Result<RoomResource> decode(std::string_view text)
{
    return decodeRoomResource(bytesOf(text), roomName);
}

// The full example room of Documentation/Architecture/Rooms.md.
const char* const fullRoom = R"({
    "version": 1,
    "id": "kitchen",
    "size": { "width": 2560, "height": 1440 },
    "script": "Rooms/Kitchen/Kitchen.sch",
    "layers": [
        { "id": "kitchen_background", "sprite": "Rooms/Kitchen/Assets/background.png", "position": [0, 0] },
        { "id": "table", "sprite": "Rooms/Kitchen/Assets/table.png", "position": [800, 500], "pivot": [0, 0],
          "blocks_picking": true }
    ],
    "objects": [
        { "id": "blender", "sprite": "Rooms/Kitchen/Assets/blender.png", "position": [420, 310], "pivot": [16, 40] },
        { "id": "cupboard", "sprite": "Rooms/Kitchen/Assets/cupboard.png", "position": [720.5, 280] }
    ],
    "scale_map": {
        "type": "linear",
        "points": [ { "y": 200, "scale": 0.55 }, { "y": 1100, "scale": 1.0 } ]
    },
    "navigation": {
        "walkable_areas": [
            { "id": "floor", "points": [ [100, 800], [2400, 800], [2400, 1350], [100, 1350] ] }
        ]
    },
    "regions": [
        { "id": "kitchen_exit", "type": "rectangle", "position": [2300, 700], "size": [200, 400] },
        { "id": "window", "type": "polygon", "points": [ [10, 10], [60, 10], [35, 50] ] }
    ]
})";

const char* const minimalRoom = R"({ "version": 1, "id": "hall", "size": { "width": 640, "height": 360 } })";

// fullRoom with `change` applied, as JSON text.
std::string mutated(const std::function<void(Json&)>& change)
{
    Json json = Json::parse(fullRoom);
    change(json);
    return json.dump();
}

// The error message of decoding `text`; reports unexpected success.
std::string errorOf(std::string_view text)
{
    auto room = decode(text);
    if (room) {
        std::fprintf(stderr, "  unexpectedly valid: %.*s\n", static_cast<int>(text.size()), text.data());
        return "<valid>";
    }
    CHECK(room.error().code == ErrorCode::InvalidData);
    return room.error().message;
}

bool contains(const std::string& text, std::string_view part)
{
    if (text.find(part) != std::string::npos) return true;
    std::fprintf(stderr, "  '%s'\n  does not contain '%.*s'\n", text.c_str(), static_cast<int>(part.size()), part.data());
    return false;
}

#define CHECK_ERROR(text, expected) CHECK(contains(errorOf(text), expected))

// The milestone's example script, with the extern declaration the language requires and tabs.
const char* const kitchenScript =
    "extern func say(text: string)\n"
    "\n"
    "func enter():\n"
    "\tprint(\"Entering the kitchen\")\n"
    "\n"
    "object blender:\n"
    "\tfunc look_at():\n"
    "\t\tsay(\"An old blender.\")\n"
    "\n"
    "object cupboard:\n"
    "\tfunc look_at():\n"
    "\t\tsay(\"A wooden cupboard.\")\n";

// Natives of the fixture's host that test scripts may use.
const char* const testPrelude =
    "extern func say(text: string)\n"
    "extern func record_self(o: object)\n";

std::vector<std::byte> compileToBytecode(std::string source)
{
    if (source.find("extern func say(") == std::string::npos) source = testPrelude + source;
    script::test::Compiled compiled = script::test::compileSource(source, true, "Rooms/Kitchen/Kitchen.sch");
    if (!compiled.result.success) std::fprintf(stderr, "%s", compiled.diagnostics().c_str());
    REQUIRE(compiled.result.success);
    auto bytes = script::writeBytecode(compiled.result.module);
    REQUIRE(bytes.has_value());
    return std::move(*bytes);
}

// An asset root in the build tree with a room, its images and (optionally) its compiled script,
// plus a ScriptHost with the natives room scripts use (say records its text).
struct RoomFixture {
    std::string root = test::makeScratchDirectory("room");
    Logger logger{LogLevel::Error};
    script::ScriptHost host{logger};
    std::vector<std::string> said;
    std::vector<script::ObjectRef> recorded;
    std::shared_ptr<const script::Program> program; // The game program (writeScript).

    RoomFixture()
    {
        REQUIRE(host.natives()
                    .add({"say", {script::ScriptType::String}, script::ScriptType::None,
                          [this](script::NativeContext&, std::span<const script::Value> arguments) {
                              said.emplace_back(arguments[0].asString());
                              return script::NativeResult::returnValue();
                          },
                          {}})
                    .has_value());
        REQUIRE(host.natives()
                    .add({"record_self", {script::ScriptType::Object}, script::ScriptType::None,
                          [this](script::NativeContext&, std::span<const script::Value> arguments) {
                              recorded.push_back(arguments[0].asObject());
                              return script::NativeResult::returnValue();
                          },
                          {}})
                    .has_value());
    }

    void writeText(std::string_view asset, std::string_view text) const { writeBytes(asset, bytesOf(text)); }

    void writeBytes(std::string_view asset, std::span<const std::byte> bytes) const
    {
        const std::string file = path::join(root, asset);
        REQUIRE(fs::createDirectories(path::parent(file)).has_value());
        REQUIRE(fs::writeFile(file, bytes).has_value());
    }

    void writeImages() const
    {
        auto png = fs::readFile(path::join(test::testAssetRoot(), "Images/rgba_4x2.png"));
        REQUIRE(png.has_value());
        for (const char* name : {"background", "table", "blender", "cupboard"}) {
            writeBytes(concat("Rooms/Kitchen/Assets/", name, ".png"), *png);
        }
    }

    // The game program: `source` compiled as the room script Rooms/Kitchen/Kitchen.sch and
    // linked against the host's natives.
    void writeScript(const std::string& source)
    {
        auto loaded = host.load(compileToBytecode(source), "game.schb");
        REQUIRE(loaded.has_value());
        program = *loaded;
    }

    // The full room with its images and `source` as its compiled script.
    void writeFullRoom(const std::string& source = kitchenScript)
    {
        writeImages();
        writeScript(source);
        writeText(roomName, fullRoom);
    }

    [[nodiscard]] AssetLocator locator() const { return AssetLocator::create(root).value(); }
};

} // namespace

// --- JSON parsing -------------------------------------------------------------------------------

SCHUIMM_TEST(Room_MinimalRoom)
{
    auto room = decode(minimalRoom);
    if (!room) std::fprintf(stderr, "  %s\n", room.error().message.c_str());
    REQUIRE(room.has_value());
    CHECK_EQ(room->id, std::string("hall"));
    CHECK(room->size == (Extent2D{640, 360}));
    CHECK(!room->script.has_value());
    CHECK(room->layers.empty());
    CHECK(room->objects.empty());
    CHECK(!room->scaleMap.has_value());
    CHECK(room->walkableAreas.empty());
    CHECK(room->regions.empty());
}

SCHUIMM_TEST(Room_FullRoom)
{
    auto room = decode(fullRoom);
    if (!room) std::fprintf(stderr, "  %s\n", room.error().message.c_str());
    REQUIRE(room.has_value());
    CHECK_EQ(room->id, std::string("kitchen"));
    CHECK(room->size == (Extent2D{2560, 1440}));
    REQUIRE(room->script.has_value());
    CHECK_EQ(room->script->string(), std::string("Rooms/Kitchen/Kitchen.sch"));
    REQUIRE(room->layers.size() == 2);
    CHECK_EQ(room->layers[0].id, std::string("kitchen_background"));
    REQUIRE(room->layers[0].sprite.has_value());
    CHECK_EQ(room->layers[0].sprite->string(), std::string("Rooms/Kitchen/Assets/background.png"));
    CHECK(!room->layers[0].blocksPicking);
    CHECK_EQ(room->layers[1].id, std::string("table"));
    CHECK(room->layers[1].position == (Vec2{800.0f, 500.0f}));
    CHECK(room->layers[1].blocksPicking);
    REQUIRE(room->objects.size() == 2);
    CHECK_EQ(room->objects[0].id, std::string("blender"));
    CHECK(room->objects[0].pivot == (Vec2{16.0f, 40.0f}));
    CHECK(room->objects[1].position == (Vec2{720.5f, 280.0f}));
    CHECK(room->objects[1].pivot == (Vec2{0.0f, 0.0f})); // Default.
    CHECK(room->findObject("cupboard") == &room->objects[1]);
    CHECK(room->findObject("table") == nullptr); // A layer, not an object.
    REQUIRE(room->scaleMap.has_value());
    REQUIRE(room->scaleMap->points.size() == 2);
    CHECK(room->scaleMap->points[0] == (ScalePoint{200.0f, 0.55f}));
    CHECK(room->scaleMap->points[1] == (ScalePoint{1100.0f, 1.0f}));
    REQUIRE(room->walkableAreas.size() == 1);
    CHECK_EQ(room->walkableAreas[0].id, std::string("floor"));
    CHECK_EQ(room->walkableAreas[0].points.size(), std::size_t{4});
    REQUIRE(room->regions.size() == 2);
    CHECK(room->regions[0].shape == RoomRegion::Shape::Rectangle);
    CHECK(room->regions[0].rectangle == (RectF{2300.0f, 700.0f, 200.0f, 400.0f}));
    CHECK(room->regions[1].shape == RoomRegion::Shape::Polygon);
    CHECK_EQ(room->regions[1].points.size(), std::size_t{3});
}

SCHUIMM_TEST(Room_OptionalPropertiesMayBeNull)
{
    auto room = decode(mutated([](Json& j) {
        j["script"] = nullptr;
        j["scale_map"] = nullptr;
        j["objects"][0]["sprite"] = nullptr; // An invisible object (hotspot).
        j["objects"][0]["pivot"] = nullptr;
    }));
    REQUIRE(room.has_value());
    CHECK(!room->script.has_value());
    CHECK(!room->scaleMap.has_value());
    CHECK(!room->objects[0].sprite.has_value());
    CHECK(room->objects[0].pivot == (Vec2{0.0f, 0.0f}));
}

SCHUIMM_TEST(Room_VersionAndRequiredFields)
{
    CHECK_ERROR(mutated([](Json& j) { j["version"] = 2; }),
                "Kitchen.room.json: version: unsupported room resource version 2 (this engine reads version 1)");
    CHECK_ERROR(mutated([](Json& j) { j["version"] = 0; }), "unsupported room resource version 0");
    CHECK_ERROR(mutated([](Json& j) { j["version"] = "1"; }), "version: expected an integer, found a string");
    CHECK_ERROR(mutated([](Json& j) { j["version"] = 1.0; }), "version: expected an integer, found the number 1.0");
    // The version is checked before anything else, so a future file reports its version.
    CHECK_ERROR(mutated([](Json& j) {
                    j["version"] = 4;
                    j["foreground"] = Json::object();
                }),
                "unsupported room resource version 4");
    CHECK_ERROR(mutated([](Json& j) { j.erase("version"); }), "version: missing required property");
    CHECK_ERROR(mutated([](Json& j) { j.erase("id"); }), "Kitchen.room.json: id: missing required property");
    CHECK_ERROR(mutated([](Json& j) { j.erase("size"); }), "size: missing required property");
    CHECK_ERROR(mutated([](Json& j) { j["size"].erase("height"); }), "size.height: missing required property");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][1].erase("position"); }), "objects[1].position: missing required property");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][1].erase("sprite"); }), "layers[1]: a layer needs artwork");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][0].erase("id"); }), "layers[0].id: missing required property");
    CHECK_ERROR(mutated([](Json& j) { j["regions"][0].erase("type"); }), "regions[0].type: missing required property");
}

SCHUIMM_TEST(Room_InvalidDimensions)
{
    CHECK_ERROR(mutated([](Json& j) { j["size"]["width"] = 0; }), "size.width: must be an integer from 1 to 65536, found 0");
    CHECK_ERROR(mutated([](Json& j) { j["size"]["height"] = -5; }), "size.height: must be an integer from 1 to 65536, found -5");
    CHECK_ERROR(mutated([](Json& j) { j["size"]["width"] = 70000; }), "found 70000");
    CHECK_ERROR(mutated([](Json& j) { j["size"]["width"] = 2.5; }), "size.width: expected an integer, found the number 2.5");
    CHECK_ERROR(mutated([](Json& j) { j["size"]["width"] = "wide"; }), "size.width: expected an integer, found a string");
    CHECK_ERROR(mutated([](Json& j) { j["size"]["width"] = 18446744073709551615ull; }), "size.width: must be an integer");
    CHECK_ERROR(mutated([](Json& j) { j["size"] = Json::array({2560, 1440}); }), "size: expected an object, found an array");
}

SCHUIMM_TEST(Room_Identifiers)
{
    CHECK_ERROR(mutated([](Json& j) { j["id"] = "1kitchen"; }), "id: invalid identifier '1kitchen'");
    CHECK_ERROR(mutated([](Json& j) { j["id"] = ""; }), "id: invalid identifier ''");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["id"] = "old blender"; }), "objects[0].id: invalid identifier 'old blender'");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["id"] = "blender-1"; }), "invalid identifier 'blender-1'");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["id"] = 7; }), "objects[0].id: expected a string, found the number 7");
    CHECK(isValidRoomIdentifier("_kitchen_2"));
    CHECK(!isValidRoomIdentifier("k\xC3\xBC"
                                 "che")); // Non-ASCII.
}

SCHUIMM_TEST(Room_DuplicateIdentifiers)
{
    CHECK_ERROR(mutated([](Json& j) { j["objects"][1]["id"] = "blender"; }),
                "Rooms/Kitchen/Kitchen.room.json: objects[1].id: duplicate identifier 'blender' (first used by objects[0])");
    CHECK_ERROR(mutated([](Json& j) { j["layers"].push_back(j["layers"][1]); }),
                "layers[2].id: duplicate identifier 'table' (first used by layers[1])");
    // Layers and objects share one namespace.
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["id"] = "table"; }),
                "objects[0].id: duplicate identifier 'table' (first used by layers[1])");
    CHECK_ERROR(mutated([](Json& j) {
                    j["navigation"]["walkable_areas"].push_back(j["navigation"]["walkable_areas"][0]);
                }),
                "navigation.walkable_areas[1].id: duplicate identifier 'floor'");
    CHECK_ERROR(mutated([](Json& j) { j["regions"][1]["id"] = "kitchen_exit"; }),
                "regions[1].id: duplicate identifier 'kitchen_exit' (first used by regions[0])");
    // Regions and walkable areas have namespaces of their own.
    CHECK(decode(mutated([](Json& j) { j["regions"][1]["id"] = "blender"; })).has_value());
    CHECK(decode(mutated([](Json& j) { j["navigation"]["walkable_areas"][0]["id"] = "window"; })).has_value());
}

SCHUIMM_TEST(Room_ScaleMap)
{
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"]["points"].erase(1); }),
                "scale_map.points: a scale map needs at least 2 points, found 1");
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"]["points"][1]["y"] = 150; }),
                "scale_map.points[1].y: must be greater than the previous point's y (200)");
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"]["points"][1]["y"] = 200; }), "scale_map.points[1].y: must be greater");
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"]["points"][1]["y"] = 1500; }),
                "scale_map.points[1].y: must be within the room (0 to 1440), found 1500");
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"]["points"][0]["y"] = -1; }), "scale_map.points[0].y: must be within the room");
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"]["points"][0]["scale"] = 0; }),
                "scale_map.points[0].scale: must be a number from 0.001 to 1000, found 0");
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"]["points"][0]["scale"] = -0.5; }), "scale_map.points[0].scale: must be a number from");
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"]["points"][0]["scale"] = "big"; }), "scale_map.points[0].scale: expected a number");
    // Below the range (tiny values would make actors vanish and walking stall), and above it.
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"]["points"][0]["scale"] = 1e-50; }), "scale_map.points[0].scale: must be a number from");
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"]["points"][0]["scale"] = 1001; }), "scale_map.points[0].scale: must be a number from");
    CHECK(decode(mutated([](Json& j) { j["scale_map"]["points"][0]["scale"] = 0.001; })).has_value());
    CHECK(decode(mutated([](Json& j) { j["scale_map"]["points"][0]["scale"] = 1000; })).has_value());
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"]["type"] = "curve"; }),
                "scale_map.type: unsupported scale map type 'curve' (supported: linear, texture)");
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"].erase("points"); }), "scale_map.points: missing required property");
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"]["points"][0]["x"] = 1; }), "scale_map.points[0].x: unknown property");
}

SCHUIMM_TEST(Room_TextureScaleMap)
{
    const auto texture = [](auto change) {
        return mutated([&](Json& j) {
            j["scale_map"] = Json::parse(R"({"type": "texture", "image": "Images/depth.png", "min_scale": 0.5, "max_scale": 1.25})");
            change(j["scale_map"]);
        });
    };
    auto room = decode(texture([](Json&) {}));
    REQUIRE(room.has_value());
    REQUIRE(room->scaleMap.has_value());
    CHECK(room->scaleMap->type == ScaleMap::Type::Texture);
    CHECK(room->scaleMap->image.has_value());
    CHECK(room->scaleMap->image->view() == "Images/depth.png");
    CHECK(room->scaleMap->minScale == 0.5f);
    CHECK(room->scaleMap->maxScale == 1.25f);
    CHECK(room->scaleMap->points.empty());
    CHECK(decode(texture([](Json& m) { m["max_scale"] = 0.5; })).has_value()); // Equal bounds: a constant scale.
    CHECK_ERROR(texture([](Json& m) { m["max_scale"] = 0.25; }), "scale_map.max_scale: must be at least min_scale (0.5), found 0.25");
    CHECK_ERROR(texture([](Json& m) { m["min_scale"] = 0; }), "scale_map.min_scale: must be a number from 0.001 to 1000, found 0");
    CHECK_ERROR(texture([](Json& m) { m["max_scale"] = 1001; }), "scale_map.max_scale: must be a number from");
    CHECK_ERROR(texture([](Json& m) { m.erase("image"); }), "scale_map.image: missing required property");
    CHECK_ERROR(texture([](Json& m) { m.erase("min_scale"); }), "scale_map.min_scale: missing required property");
    CHECK_ERROR(texture([](Json& m) { m["points"] = Json::array(); }), "scale_map.points: unknown property");
    CHECK_ERROR(mutated([](Json& j) { j["scale_map"]["image"] = "Images/depth.png"; }), "scale_map.image: unknown property");
}

SCHUIMM_TEST(Room_Polygons)
{
    const auto area = [](Json points) {
        return mutated([&](Json& j) { j["navigation"]["walkable_areas"][0]["points"] = points; });
    };
    const std::string path = "navigation.walkable_areas[0].points";
    CHECK_ERROR(area(Json::parse("[[0, 0], [10, 0]]")), path + ": a polygon needs at least 3 points, found 2");
    CHECK_ERROR(area(Json::parse("[[0, 0], [10, 0], [10, 0], [0, 10]]")), path + ": points[2] repeats points[1]");
    CHECK_ERROR(area(Json::parse("[[0, 0], [10, 0], [0, 10], [0, 0]]")), path + ": points[3] repeats the first point");
    // Self-intersecting with a non-zero area (a lopsided bow tie), and adjacent edges folding back.
    CHECK_ERROR(area(Json::parse("[[50, 0], [150, 100], [150, 0], [50, 100], [0, 50]]")),
                path + ": edges 0 (points[0]-points[1]) and 2 (points[2]-points[3]) intersect");
    CHECK_ERROR(area(Json::parse("[[0, 0], [100, 0], [50, 0], [50, 50]]")), path + ": edges 0 (points[0]-points[1]) and 1");
    // Walkable areas lie inside the room (2560 x 1440).
    CHECK_ERROR(area(Json::parse("[[0, 0], [2600, 0], [0, 10]]")), path + "[1]: (2600, 0) is outside the room");
    CHECK_ERROR(area(Json::parse("[[0, 0], [5, 5], [10, 10]]")), path + ": polygon has zero area (all points lie on one line)");
    CHECK_ERROR(area(Json::parse("[[0, 0], [10, 0], [0, 1e7]]")), path + "[2][1]: coordinate 10000000.0 is out of range");
    Json many = Json::array();
    for (int i = 0; i < 129; ++i) many.push_back(Json::array({i, i % 2}));
    CHECK_ERROR(area(many), path + ": a polygon has at most 128 points, found 129");
    CHECK_ERROR(area(Json::parse("[[0, 0], [10, 0, 3], [0, 10]]")), path + "[1]: expected a point [x, y], found an array");
    CHECK_ERROR(area(Json::parse("[[0, 0], [10, \"0\"], [0, 10]]")), path + "[1][1]: expected a number, found a string");
    CHECK_ERROR(area(Json::parse("{}")), path + ": expected an array, found an object");
    // Clockwise and counter-clockwise are both fine, and so are concave polygons.
    CHECK(decode(area(Json::parse("[[0, 0], [0, 10], [10, 0]]"))).has_value());
    CHECK(decode(area(Json::parse("[[0, 0], [40, 0], [40, 80], [60, 80], [60, 0], [100, 0], [100, 100], [0, 100]]"))).has_value());
    // Regions may extend beyond the room.
    CHECK(decode(mutated([](Json& j) { j["regions"][1]["points"] = Json::parse("[[-5, -5], [10, -5], [0, 10]]"); })).has_value());
}

SCHUIMM_TEST(Room_Regions)
{
    CHECK_ERROR(mutated([](Json& j) { j["regions"][0]["size"] = Json::parse("[0, 400]"); }),
                "regions[0].size: width and height must be positive, found [0, 400]");
    CHECK_ERROR(mutated([](Json& j) { j["regions"][0]["size"] = Json::parse("[200, -1]"); }), "regions[0].size: width and height must be positive");
    CHECK_ERROR(mutated([](Json& j) { j["regions"][0]["type"] = "circle"; }),
                "regions[0].type: unsupported region type 'circle' (supported: rectangle, polygon)");
    CHECK_ERROR(mutated([](Json& j) { j["regions"][0]["points"] = Json::parse("[[0, 0], [1, 0], [0, 1]]"); }),
                "regions[0].points: unknown property");
    CHECK_ERROR(mutated([](Json& j) { j["regions"][1]["points"] = Json::parse("[[0, 0], [1, 1], [2, 2]]"); }),
                "regions[1].points: polygon has zero area");
    CHECK_ERROR(mutated([](Json& j) { j["regions"][0]["on_enter"] = "open_door"; }), "regions[0].on_enter: unknown property");
}

SCHUIMM_TEST(Room_AssetPaths)
{
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["sprite"] = "../Shared/blender.png"; }),
                "objects[0].sprite: invalid asset path '../Shared/blender.png': leaves the asset root");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["sprite"] = "C:/blender.png"; }), "objects[0].sprite: invalid asset path 'C:/blender.png'");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][1]["sprite"] = "Rooms\\Kitchen\\table.png"; }), "layers[1].sprite: invalid asset path");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][0]["sprite"] = "/Rooms/bg.png"; }),
                "layers[0].sprite: invalid asset path '/Rooms/bg.png': must be relative to the asset root");
    CHECK_ERROR(mutated([](Json& j) { j["script"] = "Rooms/Kitchen/Kitchen.schb"; }),
                "script: must name a script source (.sch), found 'Rooms/Kitchen/Kitchen.schb'");
    CHECK_ERROR(mutated([](Json& j) { j["script"] = 5; }), "script: expected a string, found the number 5");
    // Asset paths are normalised like every other asset path.
    auto room = decode(mutated([](Json& j) { j["objects"][0]["sprite"] = "Rooms/./Kitchen//Assets/blender.png"; }));
    REQUIRE(room.has_value());
    CHECK_EQ(room->objects[0].sprite->string(), std::string("Rooms/Kitchen/Assets/blender.png"));
}

SCHUIMM_TEST(Room_MalformedJson)
{
    CHECK_ERROR("", "Kitchen.room.json: invalid JSON at line 1");
    CHECK_ERROR("{\n  \"version\": 1,\n  \"id\": tru\n}", "invalid JSON at line 3, column ");
    CHECK_ERROR("{ \"version\": 1, }", "invalid JSON at line 1");
    CHECK_ERROR(std::string(minimalRoom) + " {}", "invalid JSON");
    CHECK_ERROR("{ \"version\": 1, \"id\": \"k\xFF\" }", "invalid JSON"); // Not UTF-8.
    CHECK_ERROR("[1, 2]", "Kitchen.room.json: a room resource must be a JSON object, found an array");
    // Duplicate keys are rejected (a JSON object would silently keep the last one).
    CHECK_ERROR("{ \"version\": 1, \"version\": 1, \"id\": \"k\", \"size\": { \"width\": 1, \"height\": 1 } }",
                "Kitchen.room.json: version: duplicate property 'version'");
    std::string nested = fullRoom;
    nested.replace(nested.find("\"pivot\": [16, 40]"), 17, "\"id\": \"again\"");
    CHECK_ERROR(nested, "objects[0].id: duplicate property 'id'");
    // Unknown properties are errors (usually typos).
    CHECK_ERROR(mutated([](Json& j) { j["foreground"] = Json::object(); }), "Kitchen.room.json: foreground: unknown property");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][1]["events"] = Json::array({"look_at"}); }), "objects[1].events: unknown property");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][1]["sprtie"] = "x.png"; }), "objects[1].sprtie: unknown property");
}

// --- Asset references ---------------------------------------------------------------------------

SCHUIMM_TEST(Room_AssetsAreVerifiedWithoutDecoding)
{
    RoomFixture fixture;
    fixture.writeFullRoom();
    const AssetLocator locator = fixture.locator();
    auto room = loadRoomResource(locator, test::assetPath(roomName));
    if (!room) std::fprintf(stderr, "  %s\n", room.error().message.c_str());
    REQUIRE(room.has_value());

    // The verification is separate from parsing: a decoded room can name missing assets.
    auto decoded = decode(mutated([](Json& j) { j["objects"][1]["sprite"] = "Rooms/Kitchen/Assets/missing.png"; }));
    REQUIRE(decoded.has_value());
    auto status = verifyRoomAssets(*decoded, locator, roomName);
    REQUIRE(!status.has_value());
    CHECK(status.error().code == ErrorCode::NotFound);
    CHECK(contains(status.error().message, "Kitchen.room.json: objects[1].sprite: asset 'Rooms/Kitchen/Assets/missing.png' not found"));

    decoded = decode(mutated([](Json& j) { j["layers"][0]["sprite"] = "Rooms/Kitchen/Assets/sky.png"; }));
    status = verifyRoomAssets(*decoded, locator, roomName);
    REQUIRE(!status.has_value());
    CHECK(contains(status.error().message, "layers[0].sprite: asset 'Rooms/Kitchen/Assets/sky.png' not found"));

    decoded = decode(mutated([](Json& j) { j["layers"][1]["sprite"] = "Rooms/Kitchen"; })); // A directory.
    status = verifyRoomAssets(*decoded, locator, roomName);
    REQUIRE(!status.has_value());
    CHECK(contains(status.error().message, "layers[1].sprite: asset 'Rooms/Kitchen' is not a regular file"));

    // Images are only checked for existence, not decoded: a file that is not an image passes.
    fixture.writeText("Rooms/Kitchen/Assets/table.png", "not a png");
    CHECK(loadRoomResource(locator, test::assetPath(roomName)).has_value());

    auto missing = loadRoomResource(locator, test::assetPath("Rooms/Attic/Attic.room.json"));
    REQUIRE(!missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);
}

// --- Script association -------------------------------------------------------------------------

SCHUIMM_TEST(Room_RoomWithoutScript)
{
    RoomFixture fixture;
    fixture.writeImages();
    fixture.writeText(roomName, mutated([](Json& j) { j.erase("script"); }));
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    auto loaded = library.load(test::assetPath(roomName));
    REQUIRE(loaded.has_value());
    CHECK(loaded->script == nullptr);
    auto instance = RoomInstance::create(*loaded, fixture.host);
    REQUIRE(instance.has_value());
    auto result = (*instance)->dispatch("blender", "look_at");
    REQUIRE(result.has_value());
    CHECK(!result->handled);
    auto started = (*instance)->start("enter");
    REQUIRE(!started.has_value());
    CHECK(started.error().code == ErrorCode::NotFound);
}

SCHUIMM_TEST(Room_CompletionCriteria)
{
    // The milestone's example: the room and its compiled script load, the instance gets its own
    // object handles, and handlers run through ScriptHost with those handles as self.
    RoomFixture fixture;
    fixture.writeScript(kitchenScript);
    fixture.writeImages();
    fixture.writeText(roomName, R"({
        "version": 1,
        "id": "kitchen",
        "size": { "width": 2560, "height": 1440 },
        "script": "Rooms/Kitchen/Kitchen.sch",
        "objects": [
            { "id": "blender", "sprite": "Rooms/Kitchen/Assets/blender.png", "position": [420, 310] },
            { "id": "cupboard", "sprite": "Rooms/Kitchen/Assets/cupboard.png", "position": [720, 280] }
        ]
    })");
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    auto loaded = library.load(test::assetPath(roomName));
    if (!loaded) std::fprintf(stderr, "  %s\n", loaded.error().message.c_str());
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->script != nullptr);
    CHECK_EQ(loaded->script->name(), std::string("game.schb"));
    CHECK(loaded->script->hasObject("blender"));

    auto instance = RoomInstance::create(*loaded, fixture.host);
    REQUIRE(instance.has_value());
    RoomInstance& room = **instance;
    REQUIRE(room.objects().size() == 2);
    const RoomObject* blender = room.object("blender");
    const RoomObject* cupboard = room.object("cupboard");
    REQUIRE(blender != nullptr);
    REQUIRE(cupboard != nullptr);
    CHECK(!blender->handle().isNull());
    CHECK(!cupboard->handle().isNull());
    CHECK(!(blender->handle() == cupboard->handle()));
    CHECK(room.object(blender->handle()) == blender);
    CHECK(blender->position() == (Vec2{420.0f, 310.0f}));

    REQUIRE(room.dispatch("cupboard", "look_at")->handled);
    REQUIRE(room.dispatch("blender", "look_at")->handled);
    REQUIRE(room.start("enter").has_value());
    fixture.host.update(0.0);
    REQUIRE(fixture.said.size() == 2);
    CHECK_EQ(fixture.said[0], std::string("A wooden cupboard."));
    CHECK_EQ(fixture.said[1], std::string("An old blender."));
    CHECK_EQ(fixture.host.statistics().failed, std::uint64_t{0});
}

SCHUIMM_TEST(Room_ScriptStateBelongsToTheInstanceAndTheSession)
{
    // Instance variables of an object live as long as the room instance; global variables as
    // long as the GlobalState the instances share.
    RoomFixture fixture;
    fixture.writeFullRoom("var visits: int\n\nfunc enter():\n\tvisits += 1\n\tsay(\"visit \" + str(visits))\n\n"
                          "object blender:\n\tvar uses = 0\n\tfunc use():\n\t\tuses += 1\n\t\tsay(\"blender \" + str(uses))\n\n"
                          "object cupboard:\n\tvar uses = 10\n\tfunc use():\n\t\tuses += 1\n\t\tsay(\"cupboard \" + str(uses))\n");
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    auto loaded = library.load(test::assetPath(roomName));
    REQUIRE(loaded.has_value());
    const auto globals = script::GlobalState::create(loaded->script);
    for (int round = 0; round < 2; ++round) {
        auto instance = RoomInstance::create(*loaded, fixture.host, globals);
        REQUIRE(instance.has_value());
        RoomInstance& room = **instance;
        CHECK(room.globals() == globals);
        REQUIRE(room.objectScript("blender") != nullptr);
        CHECK(room.objectScript("table") == nullptr);
        REQUIRE(room.start("enter").has_value());
        REQUIRE(room.dispatch("blender", "use")->handled);
        REQUIRE(room.dispatch("blender", "use")->handled);
        REQUIRE(room.dispatch("cupboard", "use")->handled);
        fixture.host.update(0.0);
        const std::shared_ptr<script::BehaviourInstance> blender = room.objectScript("blender");
        instance->reset();
        CHECK(blender->isExpired()); // Destroying the room expires its objects' script state.
    }
    // Each instance of the room started its objects afresh; the global counted both visits.
    CHECK(fixture.said == std::vector<std::string>({"visit 1", "blender 1", "blender 2", "cupboard 11", "visit 2",
                                                     "blender 1", "blender 2", "cupboard 11"}));
    CHECK_EQ(globals->find("visits")->asInt(), 2);
    // A room without given globals has its own; globals of another program are refused.
    auto own = RoomInstance::create(*loaded, fixture.host);
    REQUIRE(own.has_value());
    CHECK((*own)->globals() != nullptr);
    CHECK((*own)->globals() != globals);
    auto otherProgram = fixture.host.load(compileToBytecode("func other():\n\tpass\n"), "other.schb");
    REQUIRE(otherProgram.has_value());
    auto mismatched = RoomInstance::create(*loaded, fixture.host, script::GlobalState::create(*otherProgram));
    REQUIRE(!mismatched.has_value());
    CHECK(mismatched.error().message.find("the global state belongs to another script") != std::string::npos);
}

SCHUIMM_TEST(Room_RoomHandlersRunForTheRoomInstance)
{
    RoomFixture fixture;
    fixture.writeFullRoom("room:\n\tvar entries = 0\n\tfunc ready():\n\t\tentries += 1\n\t\treport()\n"
                          "\tfunc report():\n\t\tsay(\"entries \" + str(entries))\n");
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    auto loaded = library.load(test::assetPath(roomName));
    REQUIRE(loaded.has_value());
    for (int round = 0; round < 2; ++round) {
        auto instance = RoomInstance::create(*loaded, fixture.host);
        REQUIRE(instance.has_value());
        REQUIRE((*instance)->roomScript() != nullptr);
        REQUIRE((*instance)->dispatchRoom("ready")->handled);
        REQUIRE((*instance)->dispatchRoom("ready")->handled);
        CHECK(!(*instance)->dispatchRoom("exit")->handled);
        fixture.host.update(0.0);
        const auto roomScript = (*instance)->roomScript();
        instance->reset();
        CHECK(roomScript->isExpired());
    }
    // Room variables start afresh with every instance of the room.
    CHECK(fixture.said == std::vector<std::string>({"entries 1", "entries 2", "entries 1", "entries 2"}));
    // A room without a room declaration has nothing to dispatch.
    fixture.writeFullRoom("func enter():\n\tpass\n");
    RoomLibrary other(locator, fixture.program);
    auto plain = other.load(test::assetPath(roomName));
    REQUIRE(plain.has_value());
    auto instance = RoomInstance::create(*plain, fixture.host);
    REQUIRE(instance.has_value());
    CHECK((*instance)->roomScript() == nullptr);
    CHECK(!(*instance)->dispatchRoom("ready")->handled);
}

SCHUIMM_TEST(Room_ObjectsWithoutDeclarationsAreFine)
{
    RoomFixture fixture;
    fixture.writeFullRoom("object blender:\n\tfunc look_at():\n\t\tsay(\"An old blender.\")\n");
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    auto loaded = library.load(test::assetPath(roomName));
    REQUIRE(loaded.has_value());
    auto instance = RoomInstance::create(*loaded, fixture.host);
    REQUIRE(instance.has_value());
    // The cupboard has no declaration: its events have no script behaviour.
    auto result = (*instance)->dispatch("cupboard", "look_at");
    REQUIRE(result.has_value());
    CHECK(!result->handled);
    // A missing handler of a declared object is not an error either.
    result = (*instance)->dispatch("blender", "use");
    REQUIRE(result.has_value());
    CHECK(!result->handled);
    // An object the room does not have is.
    result = (*instance)->dispatch("fridge", "look_at");
    REQUIRE(!result.has_value());
    CHECK(result.error().code == ErrorCode::NotFound);
    CHECK(contains(result.error().message, "room 'kitchen' has no object 'fridge'"));
}

SCHUIMM_TEST(Room_ScriptObjectWithoutRoomObjectIsAnError)
{
    RoomFixture fixture;
    fixture.writeFullRoom("object blendr:\n\tfunc look_at():\n\t\tsay(\"typo\")\n");
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    auto loaded = library.load(test::assetPath(roomName));
    REQUIRE(!loaded.has_value());
    CHECK(loaded.error().code == ErrorCode::InvalidData);
    CHECK(contains(loaded.error().message, "Rooms/Kitchen/Kitchen.room.json: script 'Rooms/Kitchen/Kitchen.sch' declares "
                                           "object 'blendr', which room 'kitchen' does not define"));
    // RoomInstance::create checks again, so a mismatched pair cannot be assembled by hand.
    auto resource = decode(fullRoom);
    REQUIRE(resource.has_value());
    auto program = fixture.host.load(compileToBytecode("object fridge:\n\tfunc open():\n\t\tsay(\"cold\")\n"), "fridge.schb");
    REQUIRE(program.has_value());
    auto instance = RoomInstance::create(LoadedRoom{std::make_shared<const RoomResource>(std::move(*resource)), *program, {}, nullptr, {}, {}},
                                         fixture.host);
    REQUIRE(!instance.has_value());
    CHECK(contains(instance.error().message, "declares object 'fridge', which room 'kitchen' does not define"));
}

SCHUIMM_TEST(Room_ScriptMustBeInTheGameProgram)
{
    RoomFixture fixture;
    fixture.writeImages();
    fixture.writeText(roomName, fullRoom);
    const AssetLocator locator = fixture.locator();
    // No program at all: the room's script cannot run.
    RoomLibrary none(locator);
    auto loaded = none.load(test::assetPath(roomName));
    REQUIRE(!loaded.has_value());
    CHECK(loaded.error().code == ErrorCode::InvalidState);
    CHECK(contains(loaded.error().message, "Kitchen.room.json: script 'Rooms/Kitchen/Kitchen.sch' needs the game's program"));
    // A program without that source: the game was compiled without this room.
    std::vector<std::unique_ptr<script::SourceFile>> files;
    const auto programOf = [&](const char* name, script::ScriptRole role) {
        files.push_back(std::make_unique<script::SourceFile>(name, "func enter():\n\tpass\n"));
        const script::ProjectSource source{files.back().get(), role};
        auto result = script::compileProject(std::span<const script::ProjectSource>(&source, 1));
        REQUIRE(result.success);
        auto program = script::Program::link(result.module, fixture.host.natives(), "game.schb");
        REQUIRE(program.has_value());
        return *program;
    };
    RoomLibrary other(locator, programOf("Rooms/Hall/Hall.sch", script::ScriptRole::Room));
    loaded = other.load(test::assetPath(roomName));
    REQUIRE(!loaded.has_value());
    CHECK(loaded.error().code == ErrorCode::NotFound);
    CHECK(contains(loaded.error().message, "script 'Rooms/Kitchen/Kitchen.sch' is not part of the program 'game.schb'; "
                                           "recompile the game"));
    // The source compiled in another role.
    RoomLibrary wrongRole(locator, programOf("Rooms/Kitchen/Kitchen.sch", script::ScriptRole::Actor));
    loaded = wrongRole.load(test::assetPath(roomName));
    REQUIRE(!loaded.has_value());
    CHECK(contains(loaded.error().message, "is compiled into 'game.schb' as an actor script, not as a room script"));
    // A room without a script needs no program.
    fixture.writeText("Rooms/Kitchen/Plain.room.json", mutated([](Json& j) { j.erase("script"); }));
    RoomLibrary plain(locator);
    loaded = plain.load(test::assetPath("Rooms/Kitchen/Plain.room.json"));
    REQUIRE(loaded.has_value());
    CHECK(loaded->script == nullptr);
}

SCHUIMM_TEST(Room_InstancesShareTheResourceAndProgram)
{
    RoomFixture fixture;
    fixture.writeFullRoom();
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    auto first = library.load(test::assetPath(roomName));
    auto second = library.load(test::assetPath(roomName));
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    CHECK(first->resource == second->resource);
    CHECK(first->script == second->script);
    CHECK_EQ(library.resourceCount(), std::size_t{1});
    CHECK(library.program() == fixture.program);

    auto a = RoomInstance::create(*first, fixture.host);
    auto b = RoomInstance::create(*second, fixture.host);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK((*a)->script() == (*b)->script());
    CHECK(&(*a)->resource() == &(*b)->resource());
    // Unloading the library drops its references only.
    library.unloadAll();
    CHECK_EQ(library.resourceCount(), std::size_t{0});
    CHECK_EQ((*a)->resource().id, std::string("kitchen"));
    REQUIRE((*a)->dispatch("blender", "look_at")->handled);
    fixture.host.update(0.0);
    CHECK_EQ(fixture.said.size(), std::size_t{1});
}

// --- Room instances -----------------------------------------------------------------------------

SCHUIMM_TEST(Room_InstancesHaveIndependentHandlesAndState)
{
    RoomFixture fixture;
    fixture.writeFullRoom();
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    auto loaded = library.load(test::assetPath(roomName));
    REQUIRE(loaded.has_value());
    auto a = RoomInstance::create(*loaded, fixture.host).value();
    auto b = RoomInstance::create(*loaded, fixture.host).value();

    std::vector<std::uint64_t> ids;
    for (const RoomInstance* instance : {a.get(), b.get()}) {
        for (const RoomObject& object : instance->objects()) {
            CHECK(!object.handle().isNull());
            CHECK(&object.definition() == instance->resource().findObject(object.id()));
            ids.push_back(object.handle().id);
        }
    }
    REQUIRE(ids.size() == 4);
    for (std::size_t i = 0; i < ids.size(); ++i) {
        for (std::size_t j = i + 1; j < ids.size(); ++j) CHECK(ids[i] != ids[j]);
    }
    // A handle belongs to one instance only.
    CHECK(b->object(a->object("blender")->handle()) == nullptr);
    CHECK(a->object(script::ObjectRef{}) == nullptr);

    // State changes stay in the instance; the shared resource never changes.
    a->object("blender")->flags["is_running"] = true;
    REQUIRE(a->object("blender")->setPosition(Vec2{1.0f, 2.0f}).has_value());
    a->object("cupboard")->setVisible(false);
    CHECK(b->object("blender")->flags.empty());
    CHECK(b->object("blender")->position() == (Vec2{420.0f, 310.0f}));
    CHECK(b->object("cupboard")->visible());
    CHECK(a->resource().objects[0].position == (Vec2{420.0f, 310.0f}));
    CHECK(a->resource() == decode(fullRoom).value());

    // A newly created instance gets new handles, never ones used before.
    const std::uint64_t oldBlender = a->object("blender")->handle().id;
    a.reset();
    auto c = RoomInstance::create(*loaded, fixture.host).value();
    for (const RoomObject& object : c->objects()) CHECK(object.handle().id > oldBlender);
}

// A room object's identity cannot be overwritten, not even through objects().
static_assert(!std::is_copy_assignable_v<RoomObject> && !std::is_move_assignable_v<RoomObject>);
static_assert(std::is_same_v<decltype(std::declval<RoomObject&>().handle()), script::ObjectRef>);
static_assert(std::is_same_v<decltype(std::declval<RoomObject&>().definition()), const RoomObjectDefinition&>);

SCHUIMM_TEST(Room_DispatchPassesTheObjectHandleAsSelf)
{
    RoomFixture fixture;
    fixture.writeFullRoom("object blender:\n\tfunc look_at():\n\t\trecord_self(self)\n"
                          "object cupboard:\n\tfunc look_at():\n\t\trecord_self(self)\n");
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    auto loaded = library.load(test::assetPath(roomName));
    REQUIRE(loaded.has_value());
    auto a = RoomInstance::create(*loaded, fixture.host).value();
    auto b = RoomInstance::create(*loaded, fixture.host).value();
    REQUIRE(a->dispatch("blender", "look_at")->handled);
    REQUIRE(b->dispatch("blender", "look_at")->handled);
    REQUIRE(a->dispatch("cupboard", "look_at")->handled);
    fixture.host.update(0.0);
    REQUIRE(fixture.recorded.size() == 3);
    CHECK(fixture.recorded[0] == a->object("blender")->handle());
    CHECK(fixture.recorded[1] == b->object("blender")->handle());
    CHECK(fixture.recorded[2] == a->object("cupboard")->handle());
}

SCHUIMM_TEST(Room_DestroyingAnInstanceCancelsSpawnedCoroutines)
{
    // Coroutines spawned by a room's handlers belong to the room too (they inherit its
    // execution owner), even after the handler that spawned them has returned.
    RoomFixture fixture;
    fixture.writeFullRoom("func hum(o: object):\n\twait(2.0)\n\trecord_self(o)\n"
                          "object blender:\n\tfunc use():\n\t\tspawn hum(self)\n"
                          "object cupboard:\n\tfunc look_at():\n\t\tsay(\"A wooden cupboard.\")\n");
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    auto loaded = library.load(test::assetPath(roomName));
    REQUIRE(loaded.has_value());
    auto a = RoomInstance::create(*loaded, fixture.host).value();
    auto b = RoomInstance::create(*loaded, fixture.host).value();
    REQUIRE(a->dispatch("blender", "use")->handled);
    REQUIRE(b->dispatch("blender", "use")->handled);
    fixture.host.update(0.0); // The handlers spawn and return.
    fixture.host.update(0.1); // The spawned coroutines wait.
    CHECK_EQ(a->activeCoroutineCount(), std::size_t{1});
    CHECK_EQ(b->activeCoroutineCount(), std::size_t{1});
    a.reset();
    for (int i = 0; i < 10; ++i) fixture.host.update(0.5);
    REQUIRE(fixture.recorded.size() == 1);
    CHECK(fixture.recorded[0] == b->object("blender")->handle());
}

SCHUIMM_TEST(Room_HostReportsWhenItUpdates)
{
    // RoomInstance's destructor refuses to run during an update (SCHUIMM_VERIFY, every build);
    // this is the state it checks.
    RoomFixture fixture;
    std::vector<bool> duringUpdate;
    REQUIRE(fixture.host.natives()
                .add({"probe", {}, script::ScriptType::None,
                      [&](script::NativeContext&, std::span<const script::Value>) {
                          duringUpdate.push_back(fixture.host.isUpdating());
                          return script::NativeResult::returnValue();
                      },
                      {}})
                .has_value());
    auto program = fixture.host.load(compileToBytecode("extern func say(text: string)\nextern func probe()\n"
                                                       "func main():\n\tprobe()\n"),
                                     "probe.schb");
    REQUIRE(program.has_value());
    REQUIRE(fixture.host.start(*program, "main").has_value());
    CHECK(!fixture.host.isUpdating());
    fixture.host.update(0.0);
    CHECK(!fixture.host.isUpdating());
    REQUIRE(duringUpdate.size() == 1);
    CHECK(duringUpdate[0]);
}

SCHUIMM_TEST(Room_DestroyingAnInstanceCancelsItsCoroutines)
{
    RoomFixture fixture;
    fixture.writeFullRoom("object blender:\n\tfunc use():\n\t\twait(2.0)\n\t\trecord_self(self)\n"
                          "object cupboard:\n\tfunc look_at():\n\t\tsay(\"A wooden cupboard.\")\n");
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    auto loaded = library.load(test::assetPath(roomName));
    REQUIRE(loaded.has_value());
    auto a = RoomInstance::create(*loaded, fixture.host).value();
    auto b = RoomInstance::create(*loaded, fixture.host).value();
    const script::ObjectRef survivor = b->object("blender")->handle();
    REQUIRE(a->dispatch("blender", "use")->handled);
    REQUIRE(b->dispatch("blender", "use")->handled);
    fixture.host.update(0.0); // Both handlers now wait.
    CHECK_EQ(a->activeCoroutineCount(), std::size_t{1});
    CHECK_EQ(b->activeCoroutineCount(), std::size_t{1});

    a.reset(); // Between frames: cancels a's handler, leaves b's alone.
    CHECK_EQ(fixture.host.statistics().cancelled, std::uint64_t{1});
    CHECK_EQ(fixture.host.activeCount(), std::size_t{1});
    for (int i = 0; i < 10; ++i) fixture.host.update(0.5);
    REQUIRE(fixture.recorded.size() == 1); // Only b's handler resumed.
    CHECK(fixture.recorded[0] == survivor);
    CHECK_EQ(b->activeCoroutineCount(), std::size_t{0});
    CHECK_EQ(fixture.host.statistics().failed, std::uint64_t{0});

    // Ended coroutines are forgotten; b can keep dispatching.
    REQUIRE(b->dispatch("cupboard", "look_at")->handled);
    fixture.host.update(0.0);
    CHECK_EQ(fixture.said.size(), std::size_t{1});
}

// --- Documentation ------------------------------------------------------------------------------

SCHUIMM_TEST(Room_DocumentedExampleIsValid)
{
    // Documentation/Rooms/Examples: the room resource and its script load together.
    const std::string examples = SCHUIMM_ROOM_EXAMPLES_DIR;
    auto json = fs::readFile(path::join(examples, "Kitchen.room.json"));
    auto source = fs::readFile(path::join(examples, "Kitchen.sch"));
    REQUIRE(json.has_value());
    REQUIRE(source.has_value());
    RoomFixture fixture;
    fixture.writeImages();
    fixture.writeBytes(roomName, *json);
    fixture.writeScript(std::string(reinterpret_cast<const char*>(source->data()), source->size()));
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    auto loaded = library.load(test::assetPath(roomName));
    if (!loaded) std::fprintf(stderr, "  %s\n", loaded.error().message.c_str());
    REQUIRE(loaded.has_value());
    auto instance = RoomInstance::create(*loaded, fixture.host);
    REQUIRE(instance.has_value());
    CHECK_EQ((*instance)->objects().size(), std::size_t{3});
    CHECK(!(*instance)->resource().objects[2].sprite.has_value()); // The window: an invisible object.
    CHECK(!(*instance)->dispatch("window", "look_at")->handled);   // No declaration: no handlers.
    REQUIRE((*instance)->dispatch("blender", "look_at")->handled);
    fixture.host.update(0.0);
    REQUIRE(fixture.said.size() == 1);
    CHECK_EQ(fixture.said[0], std::string("An old blender."));
}

SCHUIMM_TEST(RoomLoader_ValidatesObjectHitAreasAndInteractivity)
{
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["interactive"] = "yes"; }), "objects[0].interactive:");
    CHECK_ERROR(mutated([](Json& j) {
                    j["objects"][0]["hit_area"] = {{"type", "rectangle"}, {"position", {0, 0}}, {"size", {0, 1}}};
                }), "objects[0].hit_area.size: width and height must be positive");
    CHECK_ERROR(mutated([](Json& j) {
                    j["objects"][0]["hit_area"] = {{"type", "rectangle"}, {"position", {1e9, 0}}, {"size", {1, 1}}};
                }), "objects[0].hit_area.position[0]:");
    CHECK_ERROR(mutated([](Json& j) {
                    j["objects"][0]["hit_area"] = {{"type", "polygon"},
                                                 {"points", {{0, 0}, {4, 4}, {0, 5}, {5, 0}}}};
                }), "intersect");
    CHECK_ERROR(mutated([](Json& j) {
                    j["objects"][0]["hit_area"] = {{"type", "polygon"}, {"points", {{0, 0}, {3, 0}, {4, 0}}}};
                }), "area");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][1]["interactive"] = true; }), "layers[1].interactive:");
}


SCHUIMM_TEST(RoomLoader_ReadsAndValidatesSceneryLayers)
{
    const auto defaults = decode(mutated([](Json& j) { j["layers"][1].erase("blocks_picking"); }));
    REQUIRE(defaults.has_value());
    const SceneryLayerDefinition& table = defaults->layers[1];
    CHECK(!table.blocksPicking); // Layers let clicks through unless they say otherwise.
    CHECK(table.visible);
    CHECK(!table.pauseable.has_value());
    CHECK(!table.animation.has_value());
    CHECK(table.pivot == (Vec2{0.0f, 0.0f}));

    const auto configured = decode(mutated([](Json& j) {
        j["layers"][1]["visible"] = false;
        j["layers"][1]["pauseable"] = false;
        j["layers"][1]["pivot"] = {4, 8};
    }));
    REQUIRE(configured.has_value());
    CHECK(!configured->layers[1].visible);
    CHECK(configured->layers[1].pauseable == std::optional<bool>{false});
    CHECK(configured->layers[1].pivot == (Vec2{4.0f, 8.0f}));

    const auto animated = decode(mutated([](Json& j) {
        j["layers"][1].erase("sprite");
        j["layers"][1].erase("pivot");
        j["layers"][1]["animation_resources"] = {{"main", "Anim/flag.anim.json"}};
        j["layers"][1]["animations"] = {{"wave", {{"resource", "main"}, {"clip", "wave"}}}};
        j["layers"][1]["default_animation"] = "wave";
    }));
    if (!animated) std::fprintf(stderr, "  %s\n", animated.error().message.c_str());
    REQUIRE(animated.has_value());
    REQUIRE(animated->layers[1].animation.has_value());
    CHECK(!animated->layers[1].sprite.has_value());
    CHECK(animated->layers[1].animation->defaultAnimation == std::string("wave"));

    CHECK_ERROR(mutated([](Json& j) { j["layers"][1]["blocks_picking"] = "false"; }), "layers[1].blocks_picking:");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][1].erase("sprite"); }), "layers[1]");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][1]["text"] = "Hello"; }), "layers[1].text:");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][1]["name"] = "Table"; }), "layers[1].name:");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][1]["id"] = "kitchen_background"; }), "layers[1].id:");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][1]["id"] = "blender"; }), "id:");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][1]["position"] = {1e9, 0}; }), "layers[1].position[0]:");
    // Backgrounds and props are gone: a background is a layer at the room origin.
    CHECK_ERROR(mutated([](Json& j) { j["background"] = {{"image", "Rooms/Kitchen/Assets/background.png"}}; }),
                "background:");
    CHECK_ERROR(mutated([](Json& j) { j["props"] = Json::array(); }), "props:");
}

SCHUIMM_TEST(RoomLoader_ReadsAndValidatesDepth)
{
    const auto decoded = decode(mutated([](Json& j) {
        j["layers"][1]["depth"] = 650;
        j["layers"][1]["depth_line"] = {{0, 0}, {150, 60}, {300, 100}, {450, 30}};
        j["objects"][0]["depth"] = -12.5;
        j["objects"][1]["depth_line"] = {{-10, 4}, {10, -4}};
    }));
    if (!decoded) std::fprintf(stderr, "  %s\n", decoded.error().message.c_str());
    REQUIRE(decoded.has_value());
    CHECK(decoded->layers[1].depth == std::optional<float>{650.0f});
    REQUIRE(decoded->layers[1].depthLine.size() == 4);
    CHECK(decoded->layers[1].depthLine[2] == (Vec2{300, 100}));
    CHECK(decoded->objects[0].depth == std::optional<float>{-12.5f});
    CHECK(decoded->objects[0].depthLine.empty());
    CHECK(!decoded->objects[1].depth.has_value());
    CHECK_EQ(decoded->objects[1].depthLine.size(), std::size_t{2});
    CHECK(!decoded->layers[0].depth.has_value());

    CHECK_ERROR(mutated([](Json& j) { j["layers"][1]["depth"] = "deep"; }), "layers[1].depth:");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["depth"] = 1e9; }), "objects[0].depth:");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["depth_line"] = {{0, 0}}; }), "objects[0].depth_line: a depth line has 2 to 256 points");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["depth_line"] = {{0, 0}, {0, 10}}; }),
                "objects[0].depth_line[1]: the x coordinates of a depth line must increase strictly");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["depth_line"] = {{0, 0}, {10, 0}, {5, 0}}; }), "objects[0].depth_line[2]:");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["depth_line"] = {{0, 0}, {"a", 0}}; }), "objects[0].depth_line[1]");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["depth_line"] = {{0, 0}, {1e9, 0}}; }), "objects[0].depth_line[1]");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["depth_line"] = 3; }), "objects[0].depth_line: expected an array of points");
    CHECK_ERROR(mutated([](Json& j) {
                    Json line = Json::array();
                    for (int i = 0; i < 257; ++i) line.push_back({i, 0});
                    j["objects"][0]["depth_line"] = line;
                }), "a depth line has 2 to 256 points, found 257");
}

SCHUIMM_TEST(RoomLoader_ReadsAndValidatesAppearance)
{
    const auto decoded = decode(mutated([](Json& j) {
        j["layers"][0]["parallax"] = {0.2, 0.1};
        j["layers"][0]["zoom_factor"] = 0.3;
        j["layers"][1]["opacity"] = 0.4;
        j["layers"][1]["tint"] = "#ffcc80";
        j["objects"][0]["rotation"] = -90;
        j["objects"][0]["flip_x"] = true;
        j["objects"][1]["flip_y"] = true;
        j["actors"] = {{{"id", "ghost"}, {"actor", "Actors/ghost.actor.json"}, {"position", {10, 10}}, {"opacity", 0.5},
                        {"tint", "#8080FF"}, {"parallax", {1.2, 1}}, {"zoom_factor", 1.1}}};
    }));
    if (!decoded) std::fprintf(stderr, "  %s\n", decoded.error().message.c_str());
    REQUIRE(decoded.has_value());
    CHECK(decoded->layers[0].appearance.parallax == (Vec2{0.2f, 0.1f}));
    CHECK_EQ(decoded->layers[0].appearance.zoomFactor, 0.3f);
    CHECK_EQ(decoded->layers[1].appearance.opacity, 0.4f);
    CHECK_EQ(decoded->layers[1].appearance.tint, 0xFFCC80FFu);
    CHECK_EQ(decoded->objects[0].appearance.rotation, 270.0f);
    CHECK(decoded->objects[0].appearance.flipX && !decoded->objects[0].appearance.flipY);
    CHECK(decoded->objects[1].appearance.flipY);
    CHECK(decoded->actors[0].appearance.parallax == (Vec2{1.2f, 1.0f}));
    CHECK_EQ(decoded->actors[0].appearance.tint, 0x8080FFFFu);
    CHECK(decoded->layers[1].appearance.defaultProjection());

    CHECK_ERROR(mutated([](Json& j) { j["layers"][0]["parallax"] = {5, 0}; }), "layers[0].parallax: the parallax must be finite, from -4 to 4");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][0]["parallax"] = 0.5; }), "layers[0].parallax:");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][0]["zoom_factor"] = -1; }), "layers[0].zoom_factor:");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["opacity"] = 1.5; }), "objects[0].opacity:");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["tint"] = "red"; }), "objects[0].tint: 'red' is not a colour");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["tint"] = "#FF000080"; }), "objects[0].tint: a tint is an opaque colour");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["rotation"] = 1e9; }), "objects[0].rotation:");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["flip_x"] = 1; }), "objects[0].flip_x:");
    CHECK_ERROR(mutated([](Json& j) {
                    j["objects"][1] = {{"id", "sign"}, {"position", {0, 0}}, {"text", {{"font", "main"}}}, {"flip_x", true}};
                }), "objects[1].flip_x: a text object cannot be flipped");
    CHECK_ERROR(mutated([](Json& j) {
                    j["actors"] = {{{"id", "g"}, {"actor", "Actors/ghost.actor.json"}, {"position", {1, 1}}, {"flip_x", true}}};
                }), "actors[0].flip_x: unknown property");
    CHECK_ERROR(mutated([](Json& j) {
                    j["actors"] = {{{"id", "g"}, {"actor", "Actors/ghost.actor.json"}, {"position", {1, 1}}, {"rotation", 2e6}}};
                }), "actors[0].rotation:");
}

SCHUIMM_TEST(RoomLoader_ValidatesObjectInteractionPositionsAndDirections)
{
    const auto decoded = decode(mutated([](Json& j) {
        j["objects"][0]["interaction"] = {{"offset", {-25, 50}}, {"direction", "north_east"}};
        j["objects"][1]["interaction"] = {{"direction", "west"}};
    }));
    REQUIRE(decoded.has_value());
    CHECK(decoded->objects[0].interaction.offset == (Vec2{-25, 50}));
    CHECK(decoded->objects[0].interaction.direction == Facing::NorthEast);
    CHECK(!decoded->objects[1].interaction.offset);
    CHECK(decoded->objects[1].interaction.direction == Facing::West);
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["interaction"] = {{"offset", {1, 2, 3}}}; }),
                "objects[0].interaction.offset: expected a point");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["interaction"] = {{"direction", "left"}}; }),
                "objects[0].interaction.direction: unknown facing 'left'");
    CHECK_ERROR(mutated([](Json& j) { j["layers"][1]["interaction"] = Json::object(); }),
                "layers[1].interaction: unknown property");
}

SCHUIMM_TEST(RoomLoader_ReadsTextAppearances)
{
    const auto decoded = decode(mutated([](Json& j) {
        j["objects"][1] = {{"id", "sign"},
                           {"position", {320, 340}},
                           {"text",
                            {{"value", "Kitchen \xE2\x80\x94 open"},
                             {"font", "interface"},
                             {"color", "#ffff80"},
                             {"outline_color", "#00000080"},
                             {"outline_width", 2},
                             {"horizontal_alignment", "center"},
                             {"vertical_alignment", "bottom"},
                             {"max_width", 600},
                             {"line_spacing", 4}}}};
    }));
    REQUIRE(decoded.has_value());
    const auto& text = decoded->objects[1].text;
    REQUIRE(text.has_value());
    CHECK_EQ(text->value, std::string("Kitchen \xE2\x80\x94 open"));
    CHECK_EQ(text->font, std::string("interface"));
    CHECK_EQ(text->color, std::uint32_t{0xFFFF80FF});
    CHECK_EQ(text->outlineColor, std::uint32_t{0x00000080});
    CHECK_EQ(text->outlineWidth, 2);
    CHECK(text->horizontal == HorizontalAlignment::Center);
    CHECK(text->vertical == VerticalAlignment::Bottom);
    CHECK(text->maxWidth == 600.0f);
    CHECK(text->lineSpacing == 4.0f);
    CHECK(!decoded->objects[1].sprite);
    // Defaults: empty, white, a black outline of width 0, top-left, no wrapping.
    const auto minimal = decode(mutated([](Json& j) { j["objects"][1] = {{"id", "sign"}, {"position", {0, 0}}, {"text", {{"font", "f"}}}}; }));
    REQUIRE(minimal.has_value());
    CHECK(minimal->objects[1].text == (room::TextAppearance{"", "f"}));
}

SCHUIMM_TEST(RoomLoader_ValidatesTextAppearances)
{
    const auto withText = [](Json text, bool sprite = false) {
        return mutated([&](Json& j) {
            j["objects"][1] = {{"id", "sign"}, {"position", {0, 0}}, {"text", text}};
            if (sprite) j["objects"][1]["sprite"] = "Rooms/Kitchen/Assets/cupboard.png";
        });
    };
    CHECK_ERROR(withText({{"font", "f"}}, true), "objects[1].text: an object shows text, a static sprite or animations");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][1] = {{"id", "sign"}, {"position", {0, 0}}, {"pivot", {1, 1}}, {"text", {{"font", "f"}}}}; }),
                "objects[1].pivot: a text object is placed by its alignment");
    CHECK_ERROR(withText({{"value", "x"}}), "objects[1].text.font: missing required property");
    CHECK_ERROR(withText({{"font", "f"}, {"color", "red"}}), "objects[1].text.color: 'red' is not a colour");
    CHECK_ERROR(withText({{"font", "f"}, {"outline_color", "#12345"}}), "objects[1].text.outline_color:");
    CHECK_ERROR(withText({{"font", "f"}, {"outline_width", 33}}), "objects[1].text.outline_width:");
    CHECK_ERROR(withText({{"font", "f"}, {"outline_width", -1}}), "objects[1].text.outline_width:");
    CHECK_ERROR(withText({{"font", "f"}, {"horizontal_alignment", "middle"}}), "unknown alignment 'middle'");
    CHECK_ERROR(withText({{"font", "f"}, {"vertical_alignment", "center"}}), "unknown alignment 'center'");
    CHECK_ERROR(withText({{"font", "f"}, {"max_width", -5}}), "objects[1].text.max_width: must be between 0 and");
    CHECK_ERROR(withText({{"font", "f"}, {"line_spacing", 1e9}}), "objects[1].text.line_spacing: must be between 0 and");
    CHECK_ERROR(withText({{"font", "f"}, {"size", 12}}), "objects[1].text.size: unknown property");
}

SCHUIMM_TEST(RoomLoader_ReadsObjectSpeechStyles)
{
    const auto decoded = decode(mutated([](Json& j) { j["objects"][0]["speech"] = {{"color", "#80FF80"}, {"offset", {0, -40}}}; }));
    REQUIRE(decoded.has_value());
    CHECK(decoded->objects[0].speech.color == std::optional<std::uint32_t>(0x80FF80FF));
    CHECK(decoded->objects[0].speech.offset == std::optional<Vec2>(Vec2{0, -40}));
    // Only actors have a talking animation.
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["speech"] = {{"animation", "talk"}}; }),
                "objects[0].speech.animation: unknown property");
    CHECK_ERROR(mutated([](Json& j) { j["objects"][0]["speech"] = {{"channel", "base"}}; }),
                "objects[0].speech.channel: unknown property");
}

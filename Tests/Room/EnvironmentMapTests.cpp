// Milestone 4.9 Part II: environmental maps (Room/EnvironmentMap.h) and light maps in rooms
// (Rooms.md, "Light maps"). Maps are deterministic fixtures made here, not ActorDemo artwork.

#include "TestAssets.h"
#include "TestFramework.h"
#include "TestImage.h"

#include "Core/Common/StringBuilder.h"
#include "Core/Logging/Logger.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Room/EnvironmentMap.h"
#include "Room/RoomInstance.h"
#include "Room/RoomLibrary.h"
#include "Room/RoomResourceLoader.h"
#include "Script/Runtime/ScriptHost.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace schuimm;
using namespace schuimm::room;

namespace {

std::span<const std::byte> bytesOf(std::string_view text)
{
    return std::as_bytes(std::span(text.data(), text.size()));
}

EnvironmentMap greyMap(int width, int height, std::vector<std::uint8_t> texels)
{
    auto map = EnvironmentMap::create({width, height}, EnvironmentMap::Channels::Grey, std::move(texels));
    REQUIRE(map.has_value());
    return std::move(*map);
}

bool near(float a, float b, float tolerance = 1e-5f)
{
    const bool ok = std::fabs(a - b) <= tolerance;
    if (!ok) std::fprintf(stderr, "    %.9g is not near %.9g\n", static_cast<double>(a), static_cast<double>(b));
    return ok;
}

// An RGBA image of the given pixels.
Image imageOf(int width, int height, const std::vector<std::uint8_t>& rgba)
{
    auto image = Image::create({width, height});
    REQUIRE(image.has_value());
    REQUIRE(rgba.size() == image->pixels().size());
    std::copy(rgba.begin(), rgba.end(), image->pixels().begin());
    return std::move(*image);
}

constexpr std::string_view walkerAnimation = R"({ "version": 1, "clips": {
  "idle": { "fps": 60, "loop": true, "frames": [ { "image": "Actors/walker.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "hold": 30 } ] },
  "walk": { "fps": 60, "loop": true, "frames": [ { "image": "Actors/walker.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "hold": 6 } ] } } })";

constexpr std::string_view walkerActor = R"({ "version": 1, "id": "walker",
  "animation_resources": { "main": "Actors/walker.anim.json" },
  "animations": { "idle": { "any": { "resource": "main", "clip": "idle" } }, "walk": { "any": { "resource": "main", "clip": "walk" } } },
  "default_animation": "idle", "default_facing": "south",
  "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle" } })";

// Unlit unless a placement says otherwise.
constexpr std::string_view shadeActor = R"({ "version": 1, "id": "shade", "light_map_enabled": false,
  "animation_resources": { "main": "Actors/walker.anim.json" },
  "animations": { "idle": { "any": { "resource": "main", "clip": "idle" } } },
  "default_animation": "idle", "default_facing": "south" })";

// 400 x 200. "red" is a solid 2 x 2 red; "ramp" is 2 x 1, black then white (texel centres at
// x 100 and 300); "day" selected at the start.
constexpr std::string_view litRoom = R"({ "version": 1, "id": "lit", "size": { "width": 400, "height": 200 },
  "light_maps": { "red": "Maps/red.png", "ramp": "Maps/ramp.png", "day": "Maps/white.png" }, "light_map": "red",
  "layers": [ { "id": "backdrop", "sprite": "Art/plank.png", "position": [0, 0] },
              { "id": "lamp", "sprite": "Art/plank.png", "position": [100, 100], "light_map_enabled": true } ],
  "objects": [ { "id": "crate", "sprite": "Art/plank.png", "position": [100, 150], "light_map_enabled": true,
                 "tint": "#808040", "opacity": 0.5 },
               { "id": "sign", "sprite": "Art/plank.png", "position": [300, 150] } ],
  "actors": [ { "id": "hero", "actor": "Actors/walker.actor.json", "position": [100, 100] },
              { "id": "ghost", "actor": "Actors/walker.actor.json", "position": [120, 100], "light_map_enabled": false },
              { "id": "shade", "actor": "Actors/shade.actor.json", "position": [140, 100] },
              { "id": "spirit", "actor": "Actors/shade.actor.json", "position": [160, 100], "light_map_enabled": true } ] })";

struct LightFixture {
    std::string root = test::makeScratchDirectory("light-maps");
    Logger logger{LogLevel::Error};
    script::ScriptHost host{logger};
    std::unique_ptr<AssetLocator> locator;
    std::unique_ptr<RoomLibrary> library;

    LightFixture()
    {
        write("Actors/walker.png", test::opaquePng(64, 64));
        write("Actors/walker.anim.json", bytesOf(walkerAnimation));
        write("Actors/walker.actor.json", bytesOf(walkerActor));
        write("Actors/shade.actor.json", bytesOf(shadeActor));
        write("Art/plank.png", test::opaquePng(10, 10));
        write("Maps/red.png", test::solidPng(2, 2, 0xFF0000FFu));
        write("Maps/ramp.png", test::rgbaPng(2, 1, {0, 0, 0, 255, 255, 255, 255, 0}));
        write("Maps/white.png", test::solidPng(3, 1, 0xFFFFFFFFu));
        write("Rooms/Lit.room.json", bytesOf(litRoom));
        locator = std::make_unique<AssetLocator>(AssetLocator::create(root).value());
        library = std::make_unique<RoomLibrary>(*locator);
    }

    void write(std::string_view asset, std::span<const std::byte> bytes) const
    {
        const std::string file = path::join(root, asset);
        REQUIRE(fs::createDirectories(path::parent(file)).has_value());
        REQUIRE(fs::writeFile(file, bytes).has_value());
    }

    Result<LoadedRoom> load(std::string_view name)
    {
        return library->load(AssetPath::parse(concat("Rooms/", name, ".room.json")).value());
    }

    std::unique_ptr<RoomInstance> room(std::string_view name)
    {
        auto loaded = load(name);
        if (!loaded) std::fprintf(stderr, "%s\n", loaded.error().message.c_str());
        REQUIRE(loaded.has_value());
        auto instance = RoomInstance::create(*loaded, host);
        REQUIRE(instance.has_value());
        return std::move(*instance);
    }
};

// The draw item of the named entity.
const RoomDrawItem& itemOf(const RoomInstance& room, const RoomDrawList& list, std::string_view id)
{
    for (const RoomDrawItem& item : list.items) {
        const std::string& name = item.kind == RoomDrawKind::Layer    ? room.layers()[item.index].id()
                                  : item.kind == RoomDrawKind::Object ? room.objects()[item.index].id()
                                                                      : room.actors()[item.index].id();
        if (name == id) return item;
    }
    REQUIRE(false);
    return list.items.front();
}

bool lightIs(const LightColor& light, float r, float g, float b)
{
    return near(light[0], r) && near(light[1], g) && near(light[2], b);
}

} // namespace

// --- Sampling ----------------------------------------------------------------------------------

SCHUIMM_TEST(EnvironmentMap_SamplesTexelCentresExactly)
{
    // 4 x 2 over a 400 x 200 room: texel (i, j) is centred at ((i + 0.5) * 100, (j + 0.5) * 100).
    const EnvironmentMap map = greyMap(4, 2, {0, 51, 102, 153, 204, 255, 17, 34});
    for (int j = 0; j < 2; ++j) {
        for (int i = 0; i < 4; ++i) {
            const Vec2 centre{(static_cast<float>(i) + 0.5f) * 100.0f, (static_cast<float>(j) + 0.5f) * 100.0f};
            CHECK(map.sampleValue({400, 200}, centre) == map.texel(i, j)[0]);
        }
    }
    CHECK(map.texel(1, 0)[0] == 51.0f / 255.0f);
    CHECK(map.texel(1, 1)[0] == 1.0f); // 255 is exactly 1: a white map is no map.
}

SCHUIMM_TEST(EnvironmentMap_InterpolatesBilinearly)
{
    // 2 x 2 over 200 x 200: centres at 50 and 150.
    const EnvironmentMap map = greyMap(2, 2, {0, 100, 200, 40});
    const auto value = [](float v) { return v / 255.0f; };
    CHECK(near(map.sampleValue({200, 200}, {100, 50}), value(50)));   // Halfway along the top row.
    CHECK(near(map.sampleValue({200, 200}, {50, 100}), value(100)));  // Halfway down the left column.
    CHECK(near(map.sampleValue({200, 200}, {100, 100}), value(85)));  // The mean of all four.
    CHECK(near(map.sampleValue({200, 200}, {75, 50}), value(25)));    // A quarter along the top row.
    CHECK(near(map.sampleValue({200, 200}, {125, 125}), value((0 * 0.0625f + 100 * 0.1875f + 200 * 0.1875f + 40 * 0.5625f))));
}

SCHUIMM_TEST(EnvironmentMap_ClampsToTheEdgesInsideAndOutsideTheRoom)
{
    const EnvironmentMap map = greyMap(2, 1, {10, 250});
    const Extent2D room{200, 100};
    const float first = 10.0f / 255.0f;
    const float last = 250.0f / 255.0f;
    CHECK(map.sampleValue(room, {0, 50}) == first);       // Between the edge and the first centre.
    CHECK(map.sampleValue(room, {49, 0}) == first);
    CHECK(map.sampleValue(room, {200, 100}) == last);     // The far corner.
    CHECK(map.sampleValue(room, {-5000, -7}) == first);   // Outside: the nearest edge.
    CHECK(map.sampleValue(room, {9000, 5000}) == last);
    CHECK(map.sampleValue(room, {std::numeric_limits<float>::infinity(), 0}) == first); // Non-finite: the first texel.
    CHECK(map.sampleValue(room, {std::numeric_limits<float>::quiet_NaN(), 0}) == first);
}

SCHUIMM_TEST(EnvironmentMap_SingleTexelAxesAndAnyAspectRatio)
{
    const Extent2D room{1920, 1080};
    const EnvironmentMap constant = greyMap(1, 1, {77});
    for (const Vec2 p : {Vec2{0, 0}, Vec2{1919, 1079}, Vec2{-50, 3000}}) CHECK(constant.sampleValue(room, p) == 77.0f / 255.0f);

    // 1 x 3: a vertical gradient, the same at every x.
    const EnvironmentMap vertical = greyMap(1, 3, {0, 120, 240});
    CHECK(vertical.sampleValue(room, {10, 540}) == 120.0f / 255.0f);
    CHECK(vertical.sampleValue(room, {1900, 540}) == 120.0f / 255.0f);
    CHECK(near(vertical.sampleValue(room, {700, 360}), 60.0f / 255.0f)); // Between the first two centres (180, 540).

    // 3 x 1: a horizontal gradient, the same at every y.
    const EnvironmentMap horizontal = greyMap(3, 1, {240, 120, 0});
    CHECK(horizontal.sampleValue(room, {960, 0}) == 120.0f / 255.0f);
    CHECK(horizontal.sampleValue(room, {960, 1080}) == 120.0f / 255.0f);
    CHECK(near(horizontal.sampleValue(room, {1280, 77}), 60.0f / 255.0f));

    // 3 x 5 over 16:9: centres at (320 + 640 i, 108 + 216 j).
    std::vector<std::uint8_t> texels(15);
    for (std::size_t i = 0; i < texels.size(); ++i) texels[i] = static_cast<std::uint8_t>(i * 17);
    const EnvironmentMap tall = greyMap(3, 5, texels);
    CHECK(tall.sampleValue(room, {960, 540}) == static_cast<float>(7 * 17) / 255.0f);
    CHECK(tall.sampleValue(room, {1600, 972}) == static_cast<float>(14 * 17) / 255.0f);
}

SCHUIMM_TEST(EnvironmentMap_ConvertsImagesAtTheirOwnResolution)
{
    // RGB: alpha is ignored, three bytes per texel.
    const Image rgba = imageOf(2, 1, {255, 0, 0, 0, 0, 128, 255, 255});
    auto light = EnvironmentMap::fromRgb(rgba);
    REQUIRE(light.has_value());
    CHECK(light->channels() == EnvironmentMap::Channels::Rgb);
    CHECK(light->byteSize() == 6u);
    CHECK(light->texel(0, 0) == (std::array<float, 3>{1.0f, 0.0f, 0.0f}));
    CHECK(light->texel(1, 0) == (std::array<float, 3>{0.0f, 128.0f / 255.0f, 1.0f}));

    // Grey: equal channels (any alpha), one byte per texel.
    auto grey = EnvironmentMap::fromGrey(imageOf(2, 1, {9, 9, 9, 0, 200, 200, 200, 255}));
    REQUIRE(grey.has_value());
    CHECK(grey->byteSize() == 2u);
    CHECK(grey->texel(1, 0)[2] == 200.0f / 255.0f);
    // A colourful image is not silently read as a scale map.
    auto colourful = EnvironmentMap::fromGrey(imageOf(2, 1, {9, 9, 9, 255, 200, 201, 200, 255}));
    REQUIRE(!colourful.has_value());
    CHECK(colourful.error().code == ErrorCode::InvalidData);
    CHECK(colourful.error().message.contains("pixel (1, 0) has colour (200, 201, 200)"));
}

SCHUIMM_TEST(EnvironmentMap_RejectsInvalidSizesAndData)
{
    using Channels = EnvironmentMap::Channels;
    CHECK(!EnvironmentMap::create({0, 1}, Channels::Grey, {}).has_value());
    CHECK(!EnvironmentMap::create({1, -3}, Channels::Grey, {}).has_value());
    CHECK(!EnvironmentMap::create({Image::maxDimension + 1, 1}, Channels::Grey, {}).has_value());
    CHECK(!EnvironmentMap::create({2, 2}, Channels::Rgb, std::vector<std::uint8_t>(11)).has_value()); // 12 needed.
    CHECK(!EnvironmentMap::create({2, 2}, Channels::Grey, std::vector<std::uint8_t>(5)).has_value());
    auto ok = EnvironmentMap::create({2, 2}, Channels::Rgb, std::vector<std::uint8_t>(12));
    CHECK(ok.has_value());
    CHECK(!EnvironmentMap::fromRgb(Image{}).has_value()); // Empty (0 x 0).
    // Malformed image data never reaches a map: the decoder refuses it.
    LightFixture fixture;
    const std::string_view junk = "not a png";
    fixture.write("Maps/junk.png", bytesOf(junk));
    fixture.write("Rooms/Junk.room.json", bytesOf(R"({ "version": 1, "id": "junk", "size": { "width": 10, "height": 10 },
  "light_maps": { "broken": "Maps/junk.png" } })"));
    auto loaded = fixture.load("Junk");
    REQUIRE(!loaded.has_value());
    CHECK(loaded.error().message.contains("light_maps.broken"));
}

// --- Light maps in rooms ------------------------------------------------------------------------

SCHUIMM_TEST(LightMap_ResourcesDeclareAndSelectMaps)
{
    LightFixture fixture;
    const auto fails = [&](std::string_view json, std::string_view message) {
        fixture.write("Rooms/Bad.room.json", bytesOf(json));
        auto loaded = fixture.load("Bad");
        if (loaded) return false;
        if (!loaded.error().message.contains(message)) std::fprintf(stderr, "%s\n", loaded.error().message.c_str());
        return loaded.error().message.contains(message);
    };
    CHECK(fails(R"({ "version": 1, "id": "bad", "size": { "width": 10, "height": 10 },
  "light_maps": { "day": "Maps/red.png" }, "light_map": "night" })", "light_map: no light map 'night' in light_maps"));
    CHECK(fails(R"({ "version": 1, "id": "bad", "size": { "width": 10, "height": 10 },
  "light_maps": { "9am": "Maps/red.png" } })", "invalid light map name '9am'"));
    CHECK(fails(R"({ "version": 1, "id": "bad", "size": { "width": 10, "height": 10 },
  "light_maps": { "day": "Maps/missing.png" } })", "light_maps.day"));
    CHECK(fails(R"({ "version": 1, "id": "bad", "size": { "width": 10, "height": 10 },
  "light_maps": { "day": 3 } })", "light_maps.day"));
    CHECK(fails(R"({ "version": 1, "id": "bad", "size": { "width": 10, "height": 10 },
  "light_map": "day" })", "no light map 'day'"));
    CHECK(fails(R"({ "version": 1, "id": "bad", "size": { "width": 10, "height": 10 },
  "objects": [ { "id": "a", "position": [1, 1], "light_map_enabled": 1 } ] })", "light_map_enabled"));
    // Interfaces are not lit.
    fixture.write("UI/Bad.interface.json", bytesOf(R"({ "version": 1, "id": "bad",
  "objects": [ { "id": "a", "position": [1, 1], "light_map_enabled": true } ] })"));
    auto scene = loadInterfaceResource(*fixture.locator, AssetPath::parse("UI/Bad.interface.json").value());
    REQUIRE(!scene.has_value());
    CHECK(scene.error().message.contains("light maps belong to rooms"));
    // Nor scaled by perspective.
    fixture.write("UI/Flat.interface.json", bytesOf(R"({ "version": 1, "id": "flat",
  "layers": [ { "id": "a", "sprite": "Art/plank.png", "position": [1, 1], "perspective_scale": true } ] })"));
    auto flat = loadInterfaceResource(*fixture.locator, AssetPath::parse("UI/Flat.interface.json").value());
    REQUIRE(!flat.has_value());
    if (!flat.has_value()) std::fprintf(stderr, "%s\n", flat.error().message.c_str());
    CHECK(flat.error().message.contains("layers[0].perspective_scale: perspective belongs to rooms: interface scenes have no scale map"));

    // Without a selection a room is neutral white; the decoded maps keep their resolution.
    auto loaded = fixture.load("Lit");
    REQUIRE(loaded.has_value());
    CHECK(loaded->lightMaps.size() == 3u);
    CHECK(loaded->lightMaps.at("ramp")->size() == (Extent2D{2, 1}));
    CHECK(loaded->lightMaps.at("ramp")->byteSize() == 6u);
}

SCHUIMM_TEST(LightMap_LightsActorsByDefaultAndOtherEntitiesOnRequest)
{
    LightFixture fixture;
    const auto room = fixture.room("Lit");
    CHECK_EQ(room->lightMap(), std::string("red"));
    const RoomDrawList list = room->drawList();
    CHECK(lightIs(itemOf(*room, list, "backdrop").light, 1, 1, 1)); // Layers: off by default.
    CHECK(lightIs(itemOf(*room, list, "lamp").light, 1, 0, 0));
    CHECK(lightIs(itemOf(*room, list, "crate").light, 1, 0, 0));
    CHECK(lightIs(itemOf(*room, list, "sign").light, 1, 1, 1)); // Objects: off by default.
    CHECK(lightIs(itemOf(*room, list, "hero").light, 1, 0, 0)); // Actors: on by default.
    CHECK(lightIs(itemOf(*room, list, "ghost").light, 1, 1, 1)); // A placement turns it off,
    CHECK(lightIs(itemOf(*room, list, "shade").light, 1, 1, 1)); // a resource does,
    CHECK(lightIs(itemOf(*room, list, "spirit").light, 1, 0, 0)); // and a placement overrides it.
    // The manual tint and the opacity stay as authored: the renderer multiplies.
    CHECK(itemOf(*room, list, "crate").tint == 0x808040FFu);
    CHECK(itemOf(*room, list, "crate").opacity == 0.5f);
    CHECK(room->object("crate")->appearance().tint == 0x808040FFu);

    // At run time.
    room->actor("hero")->setLightMapEnabled(false);
    room->object("sign")->setLightMapEnabled(true);
    room->layer("lamp")->setLightMapEnabled(false);
    const RoomDrawList changed = room->drawList();
    CHECK(lightIs(itemOf(*room, changed, "hero").light, 1, 1, 1));
    CHECK(lightIs(itemOf(*room, changed, "sign").light, 1, 0, 0));
    CHECK(lightIs(itemOf(*room, changed, "lamp").light, 1, 1, 1));
}

SCHUIMM_TEST(LightMap_SwitchesMapsAndFollowsTheEntityNotTheCamera)
{
    LightFixture fixture;
    const auto room = fixture.room("Lit");
    REQUIRE(room->setLightMap("ramp").has_value());
    ActorInstance& hero = *room->actor("hero");
    const auto heroLight = [&](const SceneView& view = {}) { return itemOf(*room, room->drawList(view), "hero").light; };
    CHECK(lightIs(heroLight(), 0, 0, 0));         // x 100: the black texel's centre.
    REQUIRE(hero.setPosition({300, 100}).has_value());
    CHECK(lightIs(heroLight(), 1, 1, 1));         // x 300: white.
    REQUIRE(hero.setPosition({200, 100}).has_value());
    CHECK(lightIs(heroLight(), 0.5f, 0.5f, 0.5f)); // Halfway.
    REQUIRE(hero.setPosition({250, 100}).has_value());
    CHECK(lightIs(heroLight(), 0.75f, 0.75f, 0.75f)); // Moving through the gradient.

    // The camera, its zoom, the entity's parallax and zoom factor change nothing.
    const SceneView view{{320, 200}, {37, 81}, 2.5f};
    CHECK(lightIs(heroLight(view), 0.75f, 0.75f, 0.75f));
    Appearance looks = hero.appearance();
    looks.parallax = {0.25f, 0.5f};
    looks.zoomFactor = 3.0f;
    looks.opacity = 0.2f;
    REQUIRE(hero.setAppearance(looks).has_value());
    CHECK(lightIs(heroLight(view), 0.75f, 0.75f, 0.75f));
    CHECK(near(itemOf(*room, room->drawList(view), "hero").opacity, 0.2f)); // Opacity stays independent.

    // An unknown name changes nothing; "" turns lighting off; a white map is no map.
    const Status unknown = room->setLightMap("moon");
    REQUIRE(!unknown.has_value());
    CHECK(unknown.error().code == ErrorCode::NotFound);
    CHECK(unknown.error().message.contains("has no light map 'moon' (it declares day, ramp, red)"));
    CHECK_EQ(room->lightMap(), std::string("ramp"));
    REQUIRE(room->setLightMap("").has_value());
    CHECK(room->lightMap().empty());
    CHECK(heroLight() == neutralLight);
    REQUIRE(room->setLightMap("day").has_value());
    CHECK(heroLight() == neutralLight); // Exactly, not nearly.
    CHECK(room->lightAt({-100, 999}) == neutralLight);
}

SCHUIMM_TEST(LightMap_ParticipationIsPartOfTheEntityState)
{
    LightFixture fixture;
    const auto room = fixture.room("Lit");
    ActorInstance& hero = *room->actor("hero");
    RoomObject& crate = *room->object("crate");
    SceneryLayer& lamp = *room->layer("lamp");
    const auto heroState = hero.captureState();
    const auto crateState = crate.captureState();
    const auto lampState = lamp.captureState();
    CHECK(heroState.lightMapEnabled);
    CHECK(crateState.lightMapEnabled);
    CHECK(lampState.lightMapEnabled);
    hero.setLightMapEnabled(false);
    crate.setLightMapEnabled(false);
    lamp.setLightMapEnabled(false);
    REQUIRE(hero.restoreState(heroState).has_value());
    REQUIRE(crate.restoreState(crateState).has_value());
    REQUIRE(lamp.restoreState(lampState).has_value());
    CHECK(hero.lightMapEnabled());
    CHECK(crate.lightMapEnabled());
    CHECK(lamp.lightMapEnabled());
}

// Perspective for room objects and layers (Rooms.md, "Perspective"): artwork, custom hit areas,
// blocking layers and composition bounds scale about the entity's position, with flips, rotation,
// parallax, zoom factors, animation and image overrides. Headless: opaque PNGs in a scratch root.

#include "TestAssets.h"
#include "TestFramework.h"
#include "TestImage.h"

#include "Core/Common/StringBuilder.h"
#include "Core/Image/Image.h"
#include "Core/Logging/Logger.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Room/RoomInstance.h"
#include "Room/RoomLibrary.h"
#include "Script/Runtime/ScriptHost.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>

using namespace schuimm;
using namespace schuimm::room;

namespace {

constexpr std::string_view spinAnimation = R"({ "version": 1, "clips": {
  "spin": { "fps": 60, "loop": true, "frames": [ { "image": "solid.png", "source": [0, 0, 2, 1], "pivot": [1, 1], "hold": 4 } ] } } })";

struct PerspectiveScene {
    std::string root = test::makeScratchDirectory("perspective-scene");
    AssetLocator locator = AssetLocator::create(root).value();
    RoomLibrary library{locator};
    Logger logger{LogLevel::Off};
    script::ScriptHost host{logger};

    explicit PerspectiveScene(std::string_view room)
    {
        write("solid.png", test::opaquePng(4, 2));
        write("wall.png", test::opaquePng(50, 30));
        write("spin.anim.json", spinAnimation);
        write("test.room.json", room);
    }

    void write(std::string_view name, std::string_view text) const
    {
        REQUIRE(fs::writeFile(path::join(root, name), std::as_bytes(std::span(text.data(), text.size()))).has_value());
    }
    void write(std::string_view name, const std::vector<std::byte>& bytes) const
    {
        REQUIRE(fs::writeFile(path::join(root, name), bytes).has_value());
    }

    std::unique_ptr<RoomInstance> create()
    {
        auto loaded = library.load(test::assetPath("test.room.json"));
        if (!loaded) std::fprintf(stderr, "%s\n", loaded.error().message.c_str());
        REQUIRE(loaded.has_value());
        auto instance = RoomInstance::create(std::move(*loaded), host);
        REQUIRE(instance.has_value());
        return std::move(*instance);
    }
};

bool sameRect(RectF a, RectF b)
{
    const bool ok = std::fabs(a.x - b.x) < 1e-4f && std::fabs(a.y - b.y) < 1e-4f && std::fabs(a.width - b.width) < 1e-4f &&
                    std::fabs(a.height - b.height) < 1e-4f;
    if (!ok) {
        std::fprintf(stderr, "    {%g, %g, %g, %g} != {%g, %g, %g, %g}\n", static_cast<double>(a.x), static_cast<double>(a.y),
                     static_cast<double>(a.width), static_cast<double>(a.height), static_cast<double>(b.x),
                     static_cast<double>(b.y), static_cast<double>(b.width), static_cast<double>(b.height));
    }
    return ok;
}

const RoomDrawItem* drawn(const RoomDrawList& list, RoomDrawKind kind, std::size_t index)
{
    for (const RoomDrawItem& item : list.items) {
        if (item.kind == kind && item.index == index) return &item;
    }
    return nullptr;
}

// s(y) = 0.5 + y / 100: 1 at y 50, 1.5 at y 100, 2 at y 150.
constexpr std::string_view sceneText = R"({
    "version": 1, "id": "test", "size": { "width": 200, "height": 200 },
    "scale_map": { "type": "linear", "points": [ { "y": 0, "scale": 0.5 }, { "y": 200, "scale": 2.5 } ] },
    "layers": [
        { "id": "wall", "sprite": "solid.png", "position": [100, 100], "pivot": [0, 2], "blocks_picking": true,
          "perspective_scale": true },
        { "id": "flat", "sprite": "solid.png", "position": [20, 150], "pivot": [0, 2] }
    ],
    "objects": [
        { "id": "crate", "sprite": "solid.png", "position": [50, 100], "pivot": [0, 2], "perspective_scale": true },
        { "id": "flipped", "sprite": "solid.png", "position": [150, 100], "pivot": [0, 2], "flip_x": true,
          "perspective_scale": true },
        { "id": "plate", "position": [50, 150], "perspective_scale": true,
          "hit_area": { "type": "rectangle", "position": [2, -1], "size": [1, 1] } },
        { "id": "mirrored_plate", "position": [150, 150], "flip_x": true, "perspective_scale": true,
          "hit_area": { "type": "rectangle", "position": [2, -1], "size": [1, 1] } },
        { "id": "hidden", "position": [100, 95],
          "hit_area": { "type": "rectangle", "position": [0, 0], "size": [8, 8] } },
        { "id": "spinner", "position": [120, 150], "perspective_scale": true,
          "animation_resources": { "main": "spin.anim.json" }, "animations": { "spin": { "resource": "main", "clip": "spin" } },
          "default_animation": "spin" },
        { "id": "polygon", "position": [20, 50], "perspective_scale": true, "flip_y": true,
          "hit_area": { "type": "polygon", "points": [[0, 0], [10, 0], [10, 4], [4, 4], [4, 10], [0, 10]] } }
    ]
})";

} // namespace

SCHUIMM_TEST(PerspectiveScene_ScalesArtworkAboutThePosition)
{
    PerspectiveScene scene(sceneText);
    auto room = scene.create();
    const RoomDrawList list = room->drawList();
    // Static sprites: 4 x 2 with the pivot on the position, scaled 1.5 about it.
    CHECK((room->effectiveScale(*room->object("crate")) == Vec2{1.5f, 1.5f}));
    CHECK(sameRect(drawn(list, RoomDrawKind::Object, 0)->sprite->destination, {50, 97, 6, 3}));
    // Flipped after scaling, around the position.
    CHECK(sameRect(drawn(list, RoomDrawKind::Object, 1)->sprite->destination, {144, 97, 6, 3}));
    // A layer that takes part, and one that does not (default).
    CHECK(sameRect(drawn(list, RoomDrawKind::Layer, 0)->sprite->destination, {100, 97, 6, 3}));
    CHECK(sameRect(drawn(list, RoomDrawKind::Layer, 1)->sprite->destination, {20, 148, 4, 2}));
    CHECK((room->effectiveScale(*room->layer("flat")) == Vec2{1.0f, 1.0f}));
    // An animation frame (2 x 1, pivot (1, 1)) at scale 2.
    CHECK(sameRect(drawn(list, RoomDrawKind::Object, 5)->sprite->destination, {118, 148, 4, 2}));
    // An image override keeps its hotspot on the position and scales with it.
    RoomObject& crate = *room->object("crate");
    // The pivot (0, 2) of 4 x 2 becomes the hotspot (0, 4) of 8 x 4: {50, 96, 8, 4}, then scaled.
    crate.setImage(std::make_shared<const Image>(Image::create({8, 4}).value()), {8, 4});
    CHECK(sameRect(drawn(room->drawList(), RoomDrawKind::Object, 0)->sprite->destination, {50, 94, 12, 6}));
    crate.resetImage();
    // Moving re-samples the map; opting out at run time restores the authored size.
    REQUIRE(crate.setPosition({50, 150}).has_value());
    CHECK((room->effectiveScale(crate) == Vec2{2.0f, 2.0f}));
    crate.setPerspectiveScaling(false);
    CHECK((room->effectiveScale(crate) == Vec2{1.0f, 1.0f}));
    CHECK(sameRect(drawn(room->drawList(), RoomDrawKind::Object, 0)->sprite->destination, {50, 148, 4, 2}));
}

SCHUIMM_TEST(PerspectiveScene_PickingFollowsTheScaledArtworkAndAreas)
{
    PerspectiveScene scene(sceneText);
    auto room = scene.create();
    const auto front = [&room](Vec2 point) { return room->entityAt(point).asObject(); };
    const auto handle = [&room](std::string_view id) { return room->object(id)->handle(); };
    // Scaled sprites: hit beyond the authored size, missed beyond the scaled one.
    CHECK(front({55.5f, 97.5f}) == handle("crate"));
    CHECK(front({56.5f, 98.5f}).isNull());
    CHECK(front({144.5f, 98.5f}) == handle("flipped"));
    CHECK(front({150.5f, 98.5f}).isNull());
    // Custom areas scale (and mirror) about the position: [54, 56] x [148, 150] at scale 2.
    CHECK(front({55.5f, 149.5f}) == handle("plate"));
    CHECK(front({52.5f, 149.5f}).isNull()); // Inside the authored area, outside the scaled one.
    CHECK(front({145.0f, 149.5f}) == handle("mirrored_plate"));
    CHECK(front({155.0f, 149.5f}).isNull());
    // A polygon, flipped vertically, at scale 1 (y 50): the authored shape upside down.
    CHECK(front({21, 41}) == handle("polygon"));
    CHECK(front({28, 44}).isNull()); // The notch.
    // The scaled blocking layer (x 100 to 106) hides the area behind it; beside it the area is hit.
    CHECK(front({105.0f, 99.0f}).isNull());
    CHECK(front({107.0f, 99.0f}) == handle("hidden"));
    // Animated artwork: [118, 122] x [148, 150].
    CHECK(front({121.5f, 148.5f}) == handle("spinner"));
    CHECK(front({122.5f, 148.5f}).isNull());
    // Opting out at run time.
    room->object("crate")->setPerspectiveScaling(false);
    CHECK(front({55.5f, 97.5f}).isNull());
    CHECK(front({53.5f, 98.5f}) == handle("crate"));
    room->layer("wall")->setPerspectiveScaling(false);
    CHECK(front({105.0f, 99.0f}) == handle("hidden"));
}

SCHUIMM_TEST(PerspectiveScene_RotationParallaxAndZoomComposeWithTheScale)
{
    PerspectiveScene scene(sceneText);
    auto room = scene.create();
    RoomObject& crate = *room->object("crate");
    Appearance turned = crate.appearance();
    turned.rotation = 90.0f;
    turned.parallax = {0.5f, 0.5f};
    turned.zoomFactor = 0.5f;
    REQUIRE(crate.setAppearance(turned).has_value());
    const SceneView view{{200, 200}, {100, 100}, 2.0f, false};
    const RoomDrawList list = room->drawList(view);
    const RoomDrawItem* item = drawn(list, RoomDrawKind::Object, 0);
    REQUIRE(item != nullptr);
    const RectF rect = item->sprite->destination;
    CHECK(sameRect(rect, {50, 97, 6, 3}));
    // Where the drawn artwork appears on the screen: its projection after its rotation.
    const Transform2D toScreen = RoomInstance::projectionOf(turned, view) * rotationAbout(crate.position(), turned.rotation);
    const auto screen = [&](float u, float v) { return toScreen.apply({rect.x + rect.width * u, rect.y + rect.height * v}); };
    for (const auto& [u, v] : {std::pair{0.1f, 0.1f}, std::pair{0.9f, 0.5f}, std::pair{0.5f, 0.9f}}) {
        CHECK(room->entityAt(screen(u, v), view).asObject() == crate.handle());
    }
    CHECK(room->entityAt(screen(1.1f, 0.5f), view).asObject().isNull());
    CHECK(room->entityAt(screen(0.5f, -0.1f), view).asObject().isNull());
    // The speech bounds agree with the drawing.
    const auto bounds = room->artworkScreenBounds(crate, view);
    REQUIRE(bounds.has_value());
    CHECK(sameRect(*bounds, transformedBounds(toScreen, rect)));
}

SCHUIMM_TEST(PerspectiveScene_CompositionUsesTheScaledBounds)
{
    // The fence (a depth line 30 above its position, so a boundary at depth 50) and a barrel at
    // depth 78 just right of it: unscaled they do not overlap and the baseline (by depth) puts
    // the barrel behind the fence (depth 80); scaled twice their size they overlap, and the line
    // puts the barrel in front.
    PerspectiveScene scene(R"({
        "version": 1, "id": "test", "size": { "width": 200, "height": 200 },
        "scale_map": { "type": "linear", "points": [ { "y": 0, "scale": 2 }, { "y": 200, "scale": 2 } ] },
        "layers": [ { "id": "fence", "sprite": "wall.png", "position": [0, 80], "pivot": [0, 30],
                      "depth_line": [[0, -30], [50, -30]] } ],
        "objects": [ { "id": "barrel", "sprite": "solid.png", "position": [52, 78], "pivot": [2, 2] } ]
    })");
    auto room = scene.create();
    const auto order = [&room] {
        std::string text;
        for (const RoomDrawItem& item : room->drawList().items) text += item.kind == RoomDrawKind::Layer ? "fence " : "barrel ";
        return text;
    };
    CHECK_EQ(order(), std::string("barrel fence "));
    room->object("barrel")->setPerspectiveScaling(true);
    CHECK_EQ(order(), std::string("fence barrel "));
}

namespace {

// Manual X/Y scale on objects and layers; the plate's area at [2, -1] + [1, 1] scales with it.
constexpr std::string_view manualScaleText = R"({
    "version": 1, "id": "test", "size": { "width": 200, "height": 200 },
    "scale_map": { "type": "linear", "points": [ { "y": 0, "scale": 0.5 }, { "y": 200, "scale": 2.5 } ] },
    "layers": [
        { "id": "band", "sprite": "solid.png", "position": [100, 20], "pivot": [0, 2], "scale": [3, 1] }
    ],
    "objects": [
        { "id": "wide", "sprite": "solid.png", "position": [50, 100], "pivot": [0, 2], "scale": [2, 0.5] },
        { "id": "mirrored", "sprite": "solid.png", "position": [150, 100], "pivot": [0, 2], "scale": [2, 0.5], "flip_x": true },
        { "id": "near", "sprite": "solid.png", "position": [50, 50], "pivot": [0, 2], "scale": [2, 0.5],
          "perspective_scale": true },
        { "id": "uniform", "sprite": "solid.png", "position": [150, 50], "pivot": [0, 2], "scale": 0.5 },
        { "id": "plate", "position": [50, 150], "scale": [2, 0.5],
          "hit_area": { "type": "rectangle", "position": [2, -1], "size": [1, 1] } }
    ]
})";

std::string replacing(std::string_view text, std::string_view from, std::string_view to)
{
    std::string result(text);
    result.replace(result.find(from), from.size(), to);
    return result;
}

} // namespace

SCHUIMM_TEST(PerspectiveScene_ManualScaleIsPerAxisAboutThePosition)
{
    PerspectiveScene scene(manualScaleText);
    auto room = scene.create();
    const RoomDrawList list = room->drawList();
    // 4 x 2, pivot (0, 2): twice as wide, half as high, the pivot staying on the position.
    CHECK(sameRect(drawn(list, RoomDrawKind::Object, 0)->sprite->destination, {50, 99, 8, 1}));
    CHECK(sameRect(drawn(list, RoomDrawKind::Object, 1)->sprite->destination, {142, 99, 8, 1})); // Mirrored after.
    // Manual times perspective (1 at y 50), per axis.
    CHECK((room->effectiveScale(*room->object("near")) == Vec2{2.0f, 0.5f}));
    REQUIRE(room->object("near")->setPosition({50, 100}).has_value()); // Perspective 1.5.
    CHECK((room->effectiveScale(*room->object("near")) == Vec2{3.0f, 0.75f}));
    CHECK((room->object("near")->appearance().scale == Vec2{2.0f, 0.5f})); // The manual scale stays.
    CHECK(sameRect(drawn(room->drawList(), RoomDrawKind::Object, 2)->sprite->destination, {50, 98.5f, 12, 1.5f}));
    REQUIRE(room->object("near")->setPosition({50, 50}).has_value()); // Out of the way again.
    // A number scales both axes; a layer scales too.
    CHECK((room->object("uniform")->appearance().scale == Vec2{0.5f, 0.5f}));
    CHECK(sameRect(drawn(list, RoomDrawKind::Layer, 0)->sprite->destination, {100, 18, 12, 2}));
    // Picking follows the drawn rectangles.
    const auto front = [&room](Vec2 point) { return room->entityAt(point).asObject(); };
    CHECK(front({57.5f, 99.5f}) == room->object("wide")->handle());
    CHECK(front({57.5f, 98.5f}).isNull()); // Inside the authored height, outside the scaled one.
    CHECK(front({142.5f, 99.5f}) == room->object("mirrored")->handle());
    CHECK(front({150.5f, 99.5f}).isNull());
    // The custom area: [54, 56] x [149.5, 150].
    CHECK(front({55.5f, 149.8f}) == room->object("plate")->handle());
    CHECK(front({55.5f, 149.3f}).isNull());
    CHECK(front({52.5f, 149.8f}).isNull());
    // Extreme valid scales stay pickable without overflow.
    Appearance tiny = room->object("wide")->appearance();
    tiny.scale = {static_cast<float>(minManualScale), static_cast<float>(maxManualScale)};
    REQUIRE(room->object("wide")->setAppearance(tiny).has_value());
    const RoomDrawList thinList = room->drawList();
    const RoomDrawItem* thinItem = drawn(thinList, RoomDrawKind::Object, 0);
    REQUIRE((thinItem != nullptr && thinItem->sprite));
    const RectF thin = thinItem->sprite->destination;
    CHECK(std::isfinite(thin.width) && std::isfinite(thin.height));
    CHECK(front({50.002f, 99.0f}) == room->object("wide")->handle());
    CHECK(front({50.01f, 99.0f}).isNull());
    // An invalid scale changes nothing.
    Appearance bad = tiny;
    for (const Vec2 scale : {Vec2{0, 1}, Vec2{1, -1}, Vec2{1, 1001}, Vec2{std::nanf(""), 1}}) {
        bad.scale = scale;
        CHECK(!room->object("wide")->setAppearance(bad).has_value());
    }
    CHECK((room->object("wide")->appearance().scale == tiny.scale));
}

SCHUIMM_TEST(PerspectiveScene_ManualScaleResourceForms)
{
    for (const char* bad : {"0", "[1]", "[1, 2, 3]", "[1, \"2\"]", "[1, 0]", "[1, 1001]", "\"big\"", "{}"}) {
        PerspectiveScene scene(replacing(manualScaleText, R"("scale": [2, 0.5] },)", concat(R"("scale": )", bad, " },")));
        const auto loaded = scene.library.load(test::assetPath("test.room.json"));
        if (loaded.has_value()) {
            SCHUIMM_TEST_FAIL_(concat("scale ", bad, " was accepted"), false);
            continue;
        }
        CHECK(loaded.error().message.contains("scale"));
        CHECK(loaded.error().message.contains("test.room.json"));
    }
}

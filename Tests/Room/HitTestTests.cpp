#include "TestAssets.h"
#include "TestFramework.h"
#include "TestImage.h"
#include "TestPng.h"

#include "Core/Logging/Logger.h"
#include "Room/RoomInstance.h"
#include "Room/RoomLibrary.h"

#include <memory>
#include <string_view>
#include <vector>

using namespace schuimm;
using namespace schuimm::room;

namespace {

constexpr std::string_view animation = R"({
    "version": 1, "clips": {
      "idle": { "fps": 60, "loop": true, "frames": [
        { "image": "art.png", "source": [2, 0, 2, 1], "pivot": [1, 1], "hold": 2 },
        { "image": "art.png", "source": [0, 0, 1, 2], "pivot": [0, 2], "hold": 2 }
      ] }
    }
})";

constexpr std::string_view actorText = R"({
    "version": 1, "id": "actor",
    "animation_resources": { "main": "art.anim.json" },
    "animations": { "idle": {
      "west": { "resource": "main", "clip": "idle" },
      "east": { "resource": "main", "clip": "idle", "flip_x": true }
    } },
    "default_animation": "idle", "default_facing": "west"
})";

constexpr std::string_view customActor = R"({
    "version": 1, "id": "custom_actor",
    "animation_resources": { "main": "art.anim.json" },
    "animations": { "idle": { "any": { "resource": "main", "clip": "idle" } } },
    "default_animation": "idle", "default_facing": "east", "interactive": false,
    "hit_area": { "type": "rectangle", "position": [-1, -2], "size": [1, 2] }
})";

constexpr std::string_view roomText = R"({
    "version": 1, "id": "test", "size": { "width": 200, "height": 200 },
    "layers": [
        { "id": "cover", "sprite": "art.png", "position": [10, 12], "pivot": [0, 2] }
    ],
    "objects": [
        { "id": "static", "sprite": "art.png", "position": [10, 11], "pivot": [0, 1] },
        { "id": "area", "position": [10, 11],
          "hit_area": { "type": "rectangle", "position": [2, -1], "size": [1, 1] } },
        { "id": "blank", "position": [10, 20] },
        { "id": "noninteractive", "sprite": "art.png", "position": [10, 13], "pivot": [0, 3],
          "interactive": false },
        { "id": "polygon", "position": [40, 40],
          "hit_area": { "type": "polygon", "points": [[0, 0], [10, 0], [10, 4], [4, 4], [4, 10], [0, 10]] } },
        { "id": "animated", "position": [80, 80], "animation_resources": { "main": "art.anim.json" },
          "animations": { "idle": { "resource": "main", "clip": "idle" } }, "default_animation": "idle" }
    ],
    "scale_map": { "type": "linear", "points": [ { "y": 0, "scale": 2 }, { "y": 200, "scale": 2 } ] },
    "actors": [
        { "id": "sprite_actor", "actor": "actor.actor.json", "position": [100, 100], "scale": 1.5 },
        { "id": "custom", "actor": "custom.actor.json", "position": [110, 110], "interactive": true },
        { "id": "override", "actor": "custom.actor.json", "position": [130, 130],
          "hit_area": { "type": "rectangle", "position": [1, -2], "size": [1, 2] } }
    ]
})";

struct HitScene {
    std::string root = test::makeScratchDirectory("hit-test");
    AssetLocator locator = AssetLocator::create(root).value();
    RoomLibrary library{locator};
    Logger logger{LogLevel::Off};
    script::ScriptHost host{logger};

    explicit HitScene(std::string_view roomSource = roomText)
    {
        auto png = test::testAssetLocator().readBytes(test::assetPath("Images/rgba_4x2.png"));
        REQUIRE(png.has_value());
        REQUIRE(fs::writeFile(path::join(root, "art.png"), *png).has_value());
        write("art.anim.json", animation);
        write("actor.actor.json", actorText);
        write("custom.actor.json", customActor);
        write("test.room.json", roomSource);
    }

    void write(std::string_view name, std::string_view text) const
    {
        REQUIRE(fs::writeFile(path::join(root, name), std::as_bytes(std::span(text.data(), text.size()))).has_value());
    }

    std::unique_ptr<RoomInstance> create()
    {
        auto loaded = library.load(test::assetPath("test.room.json"));
        REQUIRE(loaded.has_value());
        auto instance = RoomInstance::create(std::move(*loaded), host);
        REQUIRE(instance.has_value());
        return std::move(*instance);
    }
};

} // namespace

SCHUIMM_TEST(RoomHit_UsesAlphaAndSkipsClickThroughLayersAndIneligibleEntities)
{
    HitScene scene;
    auto room = scene.create();
    const auto front = [&room](Vec2 position) { return room->entityAt(position).asObject(); };
    const auto* artwork = room->object("static");
    auto* area = room->object("area");
    auto* noninteractive = room->object("noninteractive");
    REQUIRE(artwork && area && noninteractive);

    CHECK(front({10.5f, 10.5f}) == artwork->handle());
    CHECK(front({11.5f, 10.5f}) == artwork->handle()); // Alpha 128.
    CHECK(front({12.5f, 10.5f}) == area->handle()); // Alpha 0 below a graphic-free hit area.
    CHECK(front({13, 11}) == area->handle()); // Closed rectangle, later authored at the same depth.
    CHECK(front({14, 10.5f}).isNull()); // Sprite bounds are half open.

    REQUIRE(area->setPosition({30, 31}).has_value());
    CHECK(front({12.5f, 10.5f}).isNull());
    CHECK(front({32.5f, 30.5f}) == area->handle());
    area->setVisible(false);
    CHECK(front({32.5f, 30.5f}).isNull());
    CHECK(area->interactive());
    noninteractive->setInteractive(true);
    CHECK(front({10.5f, 10.5f}) == noninteractive->handle());
    CHECK(noninteractive->visible());
    CHECK(front({10, 20}).isNull());
}

SCHUIMM_TEST(RoomHit_BlockingLayersOccludeByAlphaAndRespectDrawOrder)
{
    HitScene scene(R"({
        "version": 1, "id": "test", "size": { "width": 200, "height": 200 },
        "layers": [ { "id": "cover", "sprite": "art.png", "position": [10, 12], "pivot": [0, 2], "blocks_picking": true } ],
        "objects": [
            { "id": "target", "position": [10, 11],
              "hit_area": { "type": "rectangle", "position": [0, -2], "size": [5, 4] } }
        ]
    })");
    const auto loaded = scene.library.load(test::assetPath("test.room.json"));
    REQUIRE(loaded.has_value());
    // The layer is the only artwork in this room.
    CHECK_EQ(loaded->alphaMasks.size(), std::size_t{1});

    auto room = scene.create();
    CHECK(room->object("cover") == nullptr); // A layer, never an object.
    room::SceneryLayer* cover = room->layer("cover");
    REQUIRE(cover != nullptr);
    CHECK(cover->blocksPicking());
    auto* target = room->object("target");
    REQUIRE(target != nullptr);
    const auto front = [&room](Vec2 position) { return room->entityAt(position).asObject(); };
    CHECK(front({10.5f, 10.5f}).isNull()); // Opaque layer pixel.
    CHECK(front({11.5f, 10.5f}).isNull()); // Partially transparent layer pixel.
    CHECK(front({12.5f, 10.5f}) == target->handle()); // Fully transparent layer pixel.
    CHECK(front({14.5f, 10.5f}) == target->handle()); // Outside layer bounds.

    // Scripts switch blocking at run time; a hidden layer never blocks.
    cover->setBlocksPicking(false);
    CHECK(front({10.5f, 10.5f}) == target->handle());
    cover->setBlocksPicking(true);
    CHECK(front({10.5f, 10.5f}).isNull());
    cover->setVisible(false);
    CHECK(front({10.5f, 10.5f}) == target->handle());
    cover->setVisible(true);

    REQUIRE(target->setPosition({10, 12}).has_value());
    CHECK(front({10.5f, 10.5f}) == target->handle()); // Same depth, object drawn later.
    REQUIRE(target->setPosition({10, 12.5f}).has_value());
    CHECK(front({10.5f, 10.5f}) == target->handle()); // Object in front.
}

SCHUIMM_TEST(RoomHit_ConcaveAreasAndCustomActorAreas)
{
    HitScene scene;
    auto room = scene.create();
    auto* custom = room->actor("custom");
    REQUIRE(custom);
    const auto polygon = room->object("polygon")->handle();
    CHECK(room->entityAt({44, 47}).asObject() == polygon); // Polygon boundary.
    CHECK(room->entityAt({43, 47}).asObject() == polygon);
    CHECK(room->entityAt({45, 47}).asObject().isNull()); // Concave notch.

    CHECK(room->entityAt({108.5f, 107}).asObject() == custom->handle());
    CHECK(room->entityAt({111, 109}).asObject().isNull()); // Artwork extends beyond the custom area.
    REQUIRE(custom->setFacing(Facing::West).has_value());
    room->update(2.0 / 60.0);
    CHECK(room->entityAt({108.5f, 107}).asObject() == custom->handle());
    CHECK(room->entityAt({133, 128}).asObject().isNull()); // Resource default is noninteractive.
    auto* overrideActor = room->actor("override");
    REQUIRE(overrideActor);
    overrideActor->setInteractive(true);
    CHECK(room->entityAt({133, 128}).asObject() == overrideActor->handle());
    CHECK(room->entityAt({129, 128}).asObject().isNull()); // Placement area replaces resource area.
}

SCHUIMM_TEST(RoomHit_FollowsRenderedFramePivotSourceMirrorAndScale)
{
    HitScene scene;
    auto room = scene.create();
    auto* actor = room->actor("sprite_actor");
    REQUIRE(actor);
    const auto object = room->object("animated")->handle();

    CHECK(room->entityAt({79.5f, 79.5f}).asObject().isNull()); // First frame starts at sheet column 2.
    CHECK(room->entityAt({80.5f, 79.5f}).asObject() == object);
    CHECK(actor->renderState().destination == (RectF{97, 97, 6, 3}));
    CHECK(room->entityAt({98, 98}).asObject().isNull());
    CHECK(room->entityAt({102, 98}).asObject() == actor->handle());
    REQUIRE(actor->setFacing(Facing::East).has_value());
    CHECK(actor->renderState().flipX);
    CHECK(room->entityAt({98, 98}).asObject() == actor->handle());
    CHECK(room->entityAt({102, 98}).asObject().isNull());

    room->update(2.0 / 60.0);
    CHECK(actor->renderState().destination == (RectF{97, 94, 3, 6}));
    CHECK(room->entityAt({98, 95}).asObject() == actor->handle());
    CHECK(room->entityAt({102, 98}).asObject().isNull());
    CHECK(room->entityAt({80.5f, 78.5f}).asObject() == object);
    CHECK(room->entityAt({79.5f, 79.5f}).asObject().isNull());
}

SCHUIMM_TEST(RoomHit_SharesMasksAndRetainsThemOnlyWhileRoomsUseThem)
{
    HitScene scene;
    const auto art = test::assetPath("art.png");
    auto first = scene.library.load(test::assetPath("test.room.json"));
    auto second = scene.library.load(test::assetPath("test.room.json"));
    REQUIRE(first.has_value() && second.has_value());
    REQUIRE(first->alphaMasks.size() == 1 && second->alphaMasks.size() == 1);
    CHECK(first->alphaMasks.at(art) == second->alphaMasks.at(art));
    std::weak_ptr<const AlphaMask> mask = first->alphaMasks.at(art);
    auto instance = RoomInstance::create(std::move(*first), scene.host);
    REQUIRE(instance.has_value());
    second->alphaMasks.clear();
    scene.library.unloadAll();
    CHECK(!mask.expired());
    CHECK(!(*instance)->entityAt({10.5f, 10.5f}).asObject().isNull());
    instance->reset();
    CHECK(mask.expired());
}

SCHUIMM_TEST(RoomHit_RejectsUndecodableSpriteDataBeforeCreatingRoom)
{
    HitScene scene;
    const auto png = test::pngHeader(4, 2); // Valid header, unreadable pixels.
    REQUIRE(fs::writeFile(path::join(scene.root, "art.png"), png).has_value());
    const auto loaded = scene.library.load(test::assetPath("test.room.json"));
    REQUIRE(!loaded.has_value());
    CHECK(loaded.error().code == ErrorCode::InvalidData);
}

// art.png alpha: row 0 = 255, 128, 0, 255; row 1 = 255, 40, 255, 0.
SCHUIMM_TEST(RoomHit_RotatedAndFlippedArtworkIsPickedWhereItIsDrawn)
{
    HitScene scene(R"({
        "version": 1, "id": "test", "size": { "width": 200, "height": 200 },
        "objects": [
            { "id": "sign", "sprite": "art.png", "position": [50, 50], "rotation": 90 },
            { "id": "mirror", "sprite": "art.png", "position": [50, 80], "flip_x": true },
            { "id": "upside", "sprite": "art.png", "position": [20, 80], "flip_y": true },
            { "id": "plate", "position": [100, 100], "rotation": 450,
              "hit_area": { "type": "rectangle", "position": [0, -2], "size": [4, 2] } },
            { "id": "flag", "position": [100, 150], "flip_x": true,
              "hit_area": { "type": "rectangle", "position": [0, -2], "size": [4, 2] } }
        ]
    })");
    auto room = scene.create();
    const auto front = [&room](Vec2 position) { return room->entityAt(position).asObject(); };
    const auto handle = [&room](std::string_view id) { return room->object(id)->handle(); };
    CHECK_EQ(room->object("plate")->appearance().rotation, 90.0f); // Normalized.

    // A quarter turn clockwise around the anchor: texel (u, v) is at (50 − v, 50 + u).
    CHECK(front({49.5f, 50.5f}) == handle("sign"));
    CHECK(front({49.5f, 52.5f}).isNull()); // Texel (2, 0): transparent.
    CHECK(front({49.5f, 53.5f}) == handle("sign"));
    CHECK(front({48.5f, 53.5f}).isNull()); // Texel (3, 1): transparent.
    CHECK(front({52.5f, 50.5f}).isNull()); // Where the unrotated artwork would be.

    // Mirrored around the anchor: the anchor's pixel stays, the artwork extends to the left.
    CHECK(front({49.5f, 80.5f}) == handle("mirror"));
    CHECK(front({47.5f, 80.5f}).isNull());
    CHECK(front({46.5f, 80.5f}) == handle("mirror"));
    CHECK(front({50.5f, 80.5f}).isNull());
    // Mirrored vertically: row 1 is now above row 0, both above the anchor.
    CHECK(front({23.5f, 78.5f}).isNull()); // Texel (3, 1).
    CHECK(front({23.5f, 79.5f}) == handle("upside"));

    // Hit areas turn and mirror with the artwork, around the anchor.
    CHECK(front({101, 103}) == handle("plate"));
    CHECK(front({102, 99}).isNull());
    CHECK(front({98, 149}) == handle("flag"));
    CHECK(front({102, 149}).isNull());

    // Changing the appearance applies at once; it never moves the logical position.
    Appearance turned = room->object("sign")->appearance();
    turned.rotation = 0.0f;
    REQUIRE(room->object("sign")->setAppearance(turned).has_value());
    CHECK(front({52.5f, 50.5f}).isNull());
    CHECK(front({53.5f, 50.5f}) == handle("sign"));
    CHECK(room->object("sign")->position() == (Vec2{50, 50}));
}

SCHUIMM_TEST(RoomHit_ParallaxAndZoomFactorsPickWhereTheCameraShowsThem)
{
    HitScene scene(R"({
        "version": 1, "id": "test", "size": { "width": 400, "height": 200 },
        "objects": [
            { "id": "far", "sprite": "art.png", "position": [50, 50], "parallax": [0.5, 0.5] },
            { "id": "near", "sprite": "art.png", "position": [50, 150], "zoom_factor": 0 }
        ],
        "actors": [ { "id": "custom", "actor": "custom.actor.json", "position": [110, 110], "interactive": true,
                      "parallax": [0.5, 1] } ]
    })");
    auto room = scene.create();
    const auto front = [&room](Vec2 screen, const SceneView& view) { return room->entityAt(screen, view); };
    const auto* far = room->object("far");
    const auto* near = room->object("near");

    // Camera at (200, 100) on a 200 × 200 screen: the normal projection is room − (100, 0); at
    // parallax 0.5 the far object only moves half as far: room − (50, 0).
    const SceneView moved{{200, 200}, {200, 100}, 1.0f, false};
    CHECK(front({0.5f, 50.5f}, moved).asObject() == far->handle());
    CHECK(front({-49.5f, 50.5f}, moved).asObject().isNull());
    // The actor's custom area (x 108–110, y 106–110 at scale 2) is projected too.
    CHECK(front({59, 108}, moved).asReference() == room->actors()[0].handle());
    CHECK(front({9, 108}, moved).asReference().isNull());

    // Zoom 2 around (100, 100): zoom factor 0 ignores it, so the object is drawn 1:1 in place.
    const SceneView zoomed{{200, 200}, {100, 100}, 2.0f, false};
    CHECK(front({50.5f, 150.5f}, zoomed).asObject() == near->handle());
    CHECK(front({52.5f, 150.5f}, zoomed).asObject().isNull()); // Texel (2, 0): transparent.
    CHECK(front({53.5f, 150.5f}, zoomed).asObject() == near->handle());
}

SCHUIMM_TEST(RoomHit_TransparentEntitiesAreNotPickedButArtworkFreeRegionsAre)
{
    HitScene scene(R"({
        "version": 1, "id": "test", "size": { "width": 200, "height": 200 },
        "layers": [ { "id": "veil", "sprite": "art.png", "position": [10, 30], "pivot": [0, 2], "blocks_picking": true,
                      "opacity": 0 } ],
        "objects": [
            { "id": "region", "position": [10, 20], "opacity": 0,
              "hit_area": { "type": "rectangle", "position": [0, 0], "size": [5, 15] } },
            { "id": "ghost", "sprite": "art.png", "position": [40, 40], "opacity": 0,
              "hit_area": { "type": "rectangle", "position": [0, 0], "size": [5, 5] } }
        ]
    })");
    auto room = scene.create();
    const auto front = [&room](Vec2 position) { return room->entityAt(position).asObject(); };
    auto* ghost = room->object("ghost");
    // The transparent blocking layer blocks nothing; the artwork-free region stays pickable.
    CHECK(front({10.5f, 28.5f}) == room->object("region")->handle());
    // A transparent object with artwork is not picked, even with a hit area; it stays visible.
    CHECK(front({41, 41}).isNull());
    CHECK(ghost->visible());
    Appearance seen = ghost->appearance();
    seen.opacity = 0.25f;
    REQUIRE(ghost->setAppearance(seen).has_value());
    CHECK(front({41, 41}) == ghost->handle());
    // And the layer blocks again once it can be seen.
    seen = room->layer("veil")->appearance();
    seen.opacity = 1.0f;
    REQUIRE(room->layer("veil")->setAppearance(seen).has_value());
    CHECK(front({10.5f, 28.5f}).isNull());
}

// Milestone 4.10 Part I: an animation whose sprites lie on two pages of a spritesheet is picked
// by the alpha of the page its current sprite is on.
SCHUIMM_TEST(RoomHit_SpritesheetPagesArePickedByTheirOwnAlpha)
{
    HitScene scene(R"({ "version": 1, "id": "test", "size": { "width": 200, "height": 200 },
        "objects": [ { "id": "paged", "position": [50, 50], "animation_resources": { "main": "paged.anim.json" },
                       "animations": { "idle": { "resource": "main", "clip": "idle" } }, "default_animation": "idle" } ] })");
    // Page a (3 x 2): an L lying down. Page b (2 x 3): an L the other way round. O is opaque, T
    // transparent.
#define O 200, 100, 50, 255
#define T 0, 0, 0, 0
    const std::vector<std::uint8_t> pageA = {O, T, T, /**/ O, O, O};
    const std::vector<std::uint8_t> pageB = {T, O, /**/ T, O, /**/ O, O};
#undef O
#undef T
    REQUIRE(fs::writeFile(path::join(scene.root, "page_a.png"), test::rgbaPng(3, 2, pageA)).has_value());
    REQUIRE(fs::writeFile(path::join(scene.root, "page_b.png"), test::rgbaPng(2, 3, pageB)).has_value());
    scene.write("paged.sprites.json", R"({ "version": 1, "pages": { "a": "page_a.png", "b": "page_b.png" },
        "sprites": { "lying": { "page": "a", "source": [0, 0, 3, 2], "pivot": [0, 2] },
                     "standing": { "page": "b", "source": [0, 0, 2, 3], "pivot": [0, 3] } } })");
    scene.write("paged.anim.json", R"({ "version": 1, "spritesheets": { "s": "paged.sprites.json" }, "clips": {
        "idle": { "fps": 30, "loop": true, "frames": [ { "sheet": "s", "sprite": "lying" }, { "sheet": "s", "sprite": "standing" } ] } } })");
    auto room = scene.create();
    const auto paged = room->object("paged")->handle();
    // Page a: x 50..53, y 48..50.
    CHECK(room->entityAt({50.5f, 48.5f}).asObject() == paged);
    CHECK(room->entityAt({51.5f, 48.5f}).asObject().isNull());
    CHECK(room->entityAt({52.5f, 49.5f}).asObject() == paged);
    room->update(1.0 / 30.0); // Page b: x 50..52, y 47..50.
    CHECK_EQ(room->object("paged")->player().frameIndex(), std::size_t{1});
    CHECK(room->entityAt({50.5f, 47.5f}).asObject().isNull());
    CHECK(room->entityAt({51.5f, 47.5f}).asObject() == paged);
    CHECK(room->entityAt({50.5f, 49.5f}).asObject() == paged);
    CHECK(room->entityAt({52.5f, 49.5f}).asObject().isNull()); // Outside page b's sprite.
    room->update(1.0 / 30.0); // Back on page a.
    CHECK(room->entityAt({52.5f, 49.5f}).asObject() == paged);
    CHECK(room->entityAt({51.5f, 47.5f}).asObject().isNull());
}

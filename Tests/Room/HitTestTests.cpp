#include "TestAssets.h"
#include "TestFramework.h"
#include "TestPng.h"

#include "Core/Logging/Logger.h"
#include "Room/RoomInstance.h"
#include "Room/RoomLibrary.h"

#include <memory>
#include <string_view>

using namespace schuimm;
using namespace schuimm::room;

namespace {

constexpr std::string_view animation = R"({
    "version": 1, "clips": {
      "idle": { "loop": true, "frames": [
        { "image": "art.png", "source": [2, 0, 2, 1], "pivot": [1, 1], "duration": 2 },
        { "image": "art.png", "source": [0, 0, 1, 2], "pivot": [0, 2], "duration": 2 }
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

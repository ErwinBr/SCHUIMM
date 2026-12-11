// Rigged actors (Milestone 4.10 Part II, Rigs.md "Rigged actors"): actor resources with a rig and
// keyframe clip mappings, clips bound once per actor resource, playback channels animating the
// pose by latest-started precedence, drawing node sprites with their full transforms, bounds,
// picking through inverse node transforms, and channel state round trips.

#include "TestAssets.h"
#include "TestFramework.h"
#include "TestImage.h"

#include "Core/Logging/Logger.h"
#include "Room/ActorInstance.h"
#include "Room/RoomInstance.h"
#include "Room/RoomLibrary.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace schuimm;
using namespace schuimm::room;

namespace {

bool contains(std::string_view text, std::string_view part)
{
    if (text.find(part) != std::string_view::npos) return true;
    std::fprintf(stderr, "    message: %.*s\n    expected to contain: %.*s\n", static_cast<int>(text.size()),
                 text.data(), static_cast<int>(part.size()), part.data());
    return false;
}

bool near(float a, float b, float tolerance = 1e-3f)
{
    if (std::fabs(a - b) <= tolerance) return true;
    std::fprintf(stderr, "    %g != %g\n", static_cast<double>(a), static_cast<double>(b));
    return false;
}

bool near(Vec2 a, Vec2 b, float tolerance = 1e-3f)
{
    return near(a.x, b.x, tolerance) && near(a.y, b.y, tolerance);
}

bool sameRect(const std::optional<RectF>& rect, RectF expected)
{
    if (!rect) {
        std::fprintf(stderr, "    no rectangle\n");
        return false;
    }
    return near(rect->x, expected.x) && near(rect->y, expected.y) && near(rect->width, expected.width) &&
           near(rect->height, expected.height);
}

// A body (4 x 8, pivot at its bottom centre) on a root, and an arm (2 x 6, pivot at its top
// centre) hanging from (6, -6), drawn in front. The arm's bottom-left pixel is transparent.
constexpr std::string_view rigText = R"({ "version": 1, "nodes": [
    { "name": "root" },
    { "name": "body", "parent": "root", "sprite": { "image": "body.png", "pivot": [2, 8] } },
    { "name": "arm", "parent": "body", "position": [6, -6], "draw_order": 1,
      "sprite": { "image": "arm.png", "pivot": [1, 0] } } ] })";

// The root bobs up 2 pixels and back over a second.
constexpr std::string_view bobClip = R"({ "version": 1, "fps": 10, "length": 10, "loop": true, "tracks": [
    { "node": "root", "property": "position", "keyframes": [
      { "frame": 0, "value": [0, 0] }, { "frame": 5, "value": [0, -2] }, { "frame": 10, "value": [0, 0] } ] } ] })";
// The arm swings up, 0 to 180 degrees over a second, and holds there.
constexpr std::string_view raiseClip = R"({ "version": 1, "fps": 10, "length": 10, "loop": false, "tracks": [
    { "node": "arm", "property": "rotation", "keyframes": [ { "frame": 0, "value": 0 }, { "frame": 10, "value": 180 } ] } ] })";
// The arm points sideways (90 degrees clockwise: to the left) for a second.
constexpr std::string_view tiltClip = R"({ "version": 1, "fps": 10, "length": 10, "loop": false, "tracks": [
    { "node": "arm", "property": "rotation", "keyframes": [ { "frame": 0, "value": 90 } ] } ] })";
// The arm hidden.
constexpr std::string_view hideClip = R"({ "version": 1, "fps": 10, "length": 10, "loop": true, "tracks": [
    { "node": "arm", "property": "visible", "keyframes": [ { "frame": 0, "value": false } ] } ] })";
// The arm flattened to nothing: a singular transform.
constexpr std::string_view flatClip = R"({ "version": 1, "fps": 10, "length": 10, "loop": true, "tracks": [
    { "node": "arm", "property": "scale", "keyframes": [ { "frame": 0, "value": [0, 1] } ] } ] })";

constexpr std::string_view puppetActor = R"({ "version": 1, "id": "puppet", "rig": "puppet.rig.json",
    "channels": ["gesture"],
    "animations": {
      "idle": { "any": { "clip": "bob.clip.json" } },
      "raise": { "east": { "clip": "raise.clip.json" }, "west": { "clip": "raise.clip.json", "flip_x": true } },
      "tilt": { "any": { "clip": "tilt.clip.json" }, "on_finish": "release" },
      "flat": { "any": { "clip": "flat.clip.json" } },
      "hide": { "any": { "clip": "hide.clip.json" } } },
    "default_animation": "idle", "default_facing": "east" })";

constexpr std::string_view roomText = R"({ "version": 1, "id": "test", "size": { "width": 200, "height": 200 },
    "actors": [
      { "id": "puppet", "actor": "puppet.actor.json", "position": [100, 100] },
      { "id": "big", "actor": "puppet.actor.json", "position": [50, 150], "scale": 2 },
      { "id": "boxed", "actor": "puppet.actor.json", "position": [150, 50],
        "hit_area": { "type": "rectangle", "position": [-10, -2], "size": [4, 2] } } ] })";

struct RigScene {
    std::string root = test::makeScratchDirectory("rigged-actor");
    AssetLocator locator = AssetLocator::create(root).value();
    RoomLibrary library{locator};
    Logger logger{LogLevel::Off};
    script::ScriptHost host{logger};

    RigScene()
    {
        REQUIRE(fs::writeFile(path::join(root, "body.png"), test::opaquePng(4, 8)).has_value());
        std::vector<std::uint8_t> arm(2 * 6 * 4, 0xff);
        for (std::size_t c = 0; c < 4; ++c) arm[(5 * 2 + 0) * 4 + c] = 0; // (0, 5): transparent.
        REQUIRE(fs::writeFile(path::join(root, "arm.png"), test::rgbaPng(2, 6, arm)).has_value());
        write("puppet.rig.json", rigText);
        write("bob.clip.json", bobClip);
        write("raise.clip.json", raiseClip);
        write("tilt.clip.json", tiltClip);
        write("flat.clip.json", flatClip);
        write("hide.clip.json", hideClip);
        write("puppet.actor.json", puppetActor);
        write("test.room.json", roomText);
    }

    void write(std::string_view name, std::string_view text) const
    {
        REQUIRE(fs::writeFile(path::join(root, name), std::as_bytes(std::span(text.data(), text.size()))).has_value());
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

    // The actor resource error after replacing puppet.actor.json with `text`.
    std::string actorError(std::string_view text)
    {
        write("bad.actor.json", text);
        library.unloadAll();
        auto actor = library.actors().load(test::assetPath("bad.actor.json"));
        CHECK(!actor.has_value());
        return actor ? std::string() : actor.error().message;
    }
};

std::size_t nodeIndex(const ActorInstance& actor, std::string_view name)
{
    const auto index = actor.resource().rig->rig->findNode(name);
    REQUIRE(index.has_value());
    return *index;
}

float armRotation(const ActorInstance& actor)
{
    return actor.pose().nodes()[nodeIndex(actor, "arm")].local.rotation;
}

// Room-space corners of a drawn part's quad.
Vec2 corner(const RoomSprite& part, Vec2 local)
{
    REQUIRE(part.transform.has_value());
    return part.transform->apply(local);
}

ActorInstance& actorOf(RoomInstance& room, std::string_view id)
{
    ActorInstance* actor = room.actor(id);
    REQUIRE(actor != nullptr);
    return *actor;
}

} // namespace

// --- Resources ---

SCHUIMM_TEST(RiggedActor_LoadsItsRigAndBindsEachClipOnce)
{
    RigScene scene;
    auto actor = scene.library.actors().load(test::assetPath("puppet.actor.json"));
    if (!actor) std::fprintf(stderr, "%s\n", actor.error().message.c_str());
    REQUIRE(actor.has_value());
    const ActorResource& resource = **actor;
    CHECK(resource.isRigged());
    CHECK(resource.animationResources.empty());
    CHECK_EQ(resource.rig->path.view(), std::string_view("puppet.rig.json"));
    CHECK_EQ(resource.rig->clips.size(), std::size_t{5});
    // Both facings of "raise" play the same bound clip; only the mirroring differs.
    auto east = resource.resolve("raise", Facing::East);
    auto west = resource.resolve("raise", Facing::West);
    REQUIRE(east.has_value() && west.has_value());
    CHECK(east->clip.isKeyframes());
    CHECK(east->clip == west->clip);
    CHECK(!east->flipX);
    CHECK(west->flipX);
    CHECK_EQ(east->clip.length(), std::uint32_t{10});
    CHECK(!east->clip.loop());
    CHECK(resource.resolve("tilt", Facing::South)->end == AnimationEnd::Release);
    // Shared through the library: a second actor resource naming the rig reuses it.
    CHECK_EQ(scene.library.actors().rigCount(), std::size_t{1});
    CHECK_EQ(scene.library.actors().keyframeClipCount(), std::size_t{5});

    // Every sprite the actor can show: the rest sprites (clips here switch none).
    std::vector<std::string> sprites;
    REQUIRE(resource.forEachSprite([&](const animation::SpriteDefinition& sprite, std::string_view where) -> Status {
        sprites.push_back(concat(sprite.image.view(), " ", where));
        return {};
    }).has_value());
    REQUIRE(sprites.size() == 2);
    CHECK_EQ(sprites[0], std::string("body.png puppet.rig.json: nodes.body"));
    CHECK_EQ(sprites[1], std::string("arm.png puppet.rig.json: nodes.arm"));
}

SCHUIMM_TEST(RiggedActor_InvalidResources)
{
    RigScene scene;
    const auto replacing = [](std::string_view from, std::string_view to) {
        std::string text(puppetActor);
        const std::size_t at = text.find(from);
        REQUIRE(at != std::string::npos);
        text.replace(at, from.size(), to);
        return text;
    };
    CHECK(contains(scene.actorError(replacing(R"("rig": "puppet.rig.json",)",
                                              R"("rig": "puppet.rig.json", "animation_resources": { "a": "x.anim.json" },)")),
                   "bad.actor.json: rig: an actor has either animation_resources (sprite animations) or a rig, not both"));
    CHECK(contains(scene.actorError(replacing(R"("rig": "puppet.rig.json")", R"("rig": "bob.clip.json")")),
                   "bad.actor.json: rig: must name a rig (*.rig.json), found 'bob.clip.json'"));
    CHECK(contains(scene.actorError(replacing(R"("rig": "puppet.rig.json")", R"("rig": "gone.rig.json")")),
                   "bad.actor.json: rig: "));
    CHECK(contains(scene.actorError(replacing(R"({ "clip": "bob.clip.json" })", R"({ "clip": "bob.anim.json" })")),
                   "animations.idle.any.clip: must name a keyframe clip (*.clip.json), found 'bob.anim.json'"));
    CHECK(contains(scene.actorError(replacing(R"({ "clip": "bob.clip.json" })",
                                              R"({ "resource": "main", "clip": "bob.clip.json" })")),
                   "animations.idle.any.resource"));
    CHECK(contains(scene.actorError(replacing(R"("version": 1, "id": "puppet", "rig": "puppet.rig.json",)",
                                              R"("version": 1, "id": "puppet",)")),
                   "animation_resources"));
    // A clip that does not fit the rig fails the actor when it loads.
    scene.write("leg.clip.json", R"({ "version": 1, "fps": 10, "length": 10, "loop": true, "tracks": [
        { "node": "leg", "property": "rotation", "keyframes": [ { "frame": 0, "value": 0 } ] } ] })");
    CHECK(contains(scene.actorError(replacing(R"({ "clip": "bob.clip.json" })", R"({ "clip": "leg.clip.json" })")),
                   "animations.idle.any.clip: "));
    CHECK(contains(scene.actorError(replacing(R"({ "clip": "bob.clip.json" })", R"({ "clip": "leg.clip.json" })")),
                   "leg"));
}

// --- Poses and channels ---

SCHUIMM_TEST(RiggedActor_ChannelsAnimateThePoseByLatestStart)
{
    RigScene scene;
    auto room = scene.create();
    ActorInstance& puppet = actorOf(*room, "puppet");
    REQUIRE(puppet.isRigged());
    const auto rootPosition = [&] { return puppet.pose().nodes()[nodeIndex(puppet, "root")].local.position; };

    CHECK(near(rootPosition(), {0, 0}));
    room->update(0.25); // 2.5 of 10 frames per second: halfway up.
    CHECK(near(rootPosition(), {0, -1}));
    CHECK(near(armRotation(puppet), 0)); // The rest pose: no clip controls the arm.

    REQUIRE(puppet.playAnimation("tilt", "gesture").has_value());
    CHECK(near(armRotation(puppet), 90));
    CHECK(near(rootPosition(), {0, -1})); // base still controls the root.

    // base starts later: it wins the arm, the gesture keeps playing underneath.
    REQUIRE(puppet.playAnimation("raise").has_value());
    CHECK(near(armRotation(puppet), 0)); // raise at frame 0.
    room->update(0.3);
    CHECK(near(armRotation(puppet), 54)); // raise at frame 3.
    CHECK_EQ(puppet.channels().channel(1).player.status(), animation::PlaybackStatus::Playing);
    // Asking for the gesture that is playing changes nothing: it stays underneath.
    REQUIRE(puppet.playAnimation("tilt", "gesture").has_value());
    CHECK(near(armRotation(puppet), 54));
    room->update(0.5); // Both at frame 8.
    CHECK(near(armRotation(puppet), 144));
    room->update(0.5); // Both finish: raise holds its last pose, tilt releases its own.
    CHECK_EQ(puppet.player().status(), animation::PlaybackStatus::Finished);
    CHECK_EQ(puppet.channels().channel(1).player.status(), animation::PlaybackStatus::Finished);
    CHECK(!puppet.channels().contributes(1));
    CHECK(near(armRotation(puppet), 180));
    // Playing the finished gesture again restarts it as the latest: it wins the arm.
    REQUIRE(puppet.playAnimation("tilt", "gesture").has_value());
    CHECK(near(armRotation(puppet), 90));
    // Stopping base: the gesture still controls the arm; nothing controls the root.
    puppet.stopAnimation();
    CHECK(near(armRotation(puppet), 90));
    CHECK(near(rootPosition(), {0, 0}));
    // With every channel stopped the rest pose shows.
    REQUIRE(puppet.stopAnimation("gesture").has_value());
    CHECK(near(armRotation(puppet), 0));
    CHECK(near(rootPosition(), {0, 0}));
}

SCHUIMM_TEST(RiggedActor_ThePoseIsEvaluatedOnlyWhenAContributionChanges)
{
    RigScene scene;
    auto room = scene.create();
    ActorInstance& puppet = actorOf(*room, "puppet");
    const animation::Pose* first = &puppet.pose();
    const auto nodes = first->nodes().data();
    room->update(0.0);
    CHECK(&puppet.pose() == first);
    CHECK(puppet.pose().nodes().data() == nodes); // The same buffers, reused.
    room->update(0.1);
    CHECK(puppet.pose().nodes().data() == nodes);
    puppet.pauseAnimation();
    const float y = puppet.pose().nodes()[nodeIndex(puppet, "root")].local.position.y;
    room->update(0.3);
    CHECK(near(puppet.pose().nodes()[nodeIndex(puppet, "root")].local.position.y, y));
}

// --- Drawing, bounds and picking ---

SCHUIMM_TEST(RiggedActor_DrawsItsNodeSpritesWithFullTransforms)
{
    RigScene scene;
    auto room = scene.create();
    ActorInstance& puppet = actorOf(*room, "puppet");
    const auto itemOf = [&](std::string_view id) -> RoomDrawItem {
        const RoomDrawList list = room->drawList();
        const ActorInstance* wanted = &actorOf(*room, id);
        std::size_t index = 0;
        while (&room->actors()[index] != wanted) ++index;
        for (const RoomDrawItem& item : list.items) {
            if (item.kind == RoomDrawKind::Actor && item.index == index) return item;
        }
        REQUIRE(false);
        return {};
    };

    RoomDrawItem item = itemOf("puppet");
    CHECK(!item.sprite.has_value());
    REQUIRE(item.parts.size() == 2);
    CHECK(item.parts[0].image->view() == "body.png"); // Back to front: the arm has draw order 1.
    CHECK(item.parts[1].image->view() == "arm.png");
    CHECK(sameRect(item.parts[1].destination, {0, 0, 2, 6}));
    CHECK(near(corner(item.parts[0], {0, 0}), {98, 92}));
    CHECK(near(corner(item.parts[0], {4, 8}), {102, 100}));
    CHECK(near(corner(item.parts[1], {0, 0}), {105, 94}));
    CHECK(sameRect(room->artworkBounds(puppet), {98, 92, 9, 8}));

    // A turned arm: its quad turns about its pivot (the shoulder).
    REQUIRE(puppet.playAnimation("tilt", "gesture").has_value());
    item = itemOf("puppet");
    CHECK(near(corner(item.parts[1], {1, 0}), {106, 94}));
    CHECK(near(corner(item.parts[1], {1, 6}), {100, 94}));
    CHECK(sameRect(room->artworkBounds(puppet), {98, 92, 8, 8}));

    // Mirrored by the mapping's flip_x: the whole figure about the ground point.
    REQUIRE(puppet.playAnimation("raise").has_value());
    REQUIRE(puppet.stopAnimation("gesture").has_value());
    REQUIRE(puppet.setFacing(Facing::West).has_value());
    CHECK(puppet.flipX());
    item = itemOf("puppet");
    CHECK(near(corner(item.parts[1], {1, 0}), {94, 94}));
    CHECK(sameRect(room->artworkBounds(puppet), {93, 92, 9, 8}));

    // Scaled about the ground point.
    item = itemOf("big");
    CHECK(near(corner(item.parts[0], {0, 0}), {46, 134}));
    CHECK(near(corner(item.parts[1], {0, 0}), {60, 138}));
    CHECK(sameRect(room->artworkBounds(actorOf(*room, "big")), {46, 134, 18, 16}));

    // Node opacity and tint ride along with each part.
    CHECK(near(item.parts[0].opacity, 1.0f));
    CHECK(near(item.parts[0].tint[1], 1.0f));
}

SCHUIMM_TEST(RiggedActor_IsPickedThroughItsNodeTransforms)
{
    RigScene scene;
    auto room = scene.create();
    ActorInstance& puppet = actorOf(*room, "puppet");
    const auto front = [&](Vec2 point) { return room->entityAt(point).asObject(); };
    const auto handle = puppet.handle();

    CHECK(front({100, 96}) == handle);          // The body.
    CHECK(front({106, 97}) == handle);          // The arm at rest.
    CHECK(front({105.5f, 99.5f}).isNull());     // The arm's transparent pixel.
    CHECK(front({104, 96}).isNull());           // Between the body and the arm.

    REQUIRE(puppet.playAnimation("tilt", "gesture").has_value());
    CHECK(front({103.5f, 94.5f}) == handle);    // The arm, pointing left over the gap.
    CHECK(front({106, 97}).isNull());           // Where it hung.
    CHECK(front({100.5f, 94.5f}) == handle);    // Over the body.

    // A singular node transform covers nothing; the rest of the figure still does.
    REQUIRE(puppet.playAnimation("flat", "gesture").has_value());
    CHECK(front({106, 97}).isNull());
    CHECK(front({100, 96}) == handle);

    // A hidden node is neither drawn nor picked.
    REQUIRE(puppet.playAnimation("hide", "gesture").has_value());
    CHECK(front({106, 97}).isNull());
    CHECK(front({100, 96}) == handle);

    // A custom hit area replaces the artwork, as for sprite actors.
    const auto boxed = actorOf(*room, "boxed").handle();
    CHECK(front({150, 46}).isNull());           // Its body.
    CHECK(front({141, 49}) == boxed);           // Its area.
}

// --- Saving ---

SCHUIMM_TEST(RiggedActor_ChannelStatesRoundTripWithTheirPose)
{
    RigScene scene;
    auto room = scene.create();
    ActorInstance& puppet = actorOf(*room, "puppet");
    REQUIRE(puppet.playAnimation("raise").has_value());
    room->update(0.25);
    REQUIRE(puppet.playAnimation("tilt", "gesture").has_value());
    room->update(0.35);
    const ActorInstance::State state = puppet.captureState();
    const float rotation = armRotation(puppet);
    const Vec2 root = puppet.pose().nodes()[nodeIndex(puppet, "root")].local.position;

    auto other = scene.create();
    ActorInstance& restored = actorOf(*other, "puppet");
    REQUIRE(restored.restoreState(state).has_value());
    CHECK(restored.captureState().channels == state.channels);
    CHECK(near(armRotation(restored), rotation));
    CHECK(near(restored.pose().nodes()[nodeIndex(restored, "root")].local.position, root));
    // Both continue alike.
    room->update(0.5);
    other->update(0.5);
    CHECK(near(armRotation(restored), armRotation(puppet)));
    CHECK(restored.captureState().channels == puppet.captureState().channels);

    // A position past a keyframe clip's end is refused, and nothing changes.
    ActorInstance::State bad = state;
    bad.channels.channels[0].playback.position = std::uint64_t{11} * animation::timelineUnitsPerFrame;
    const auto before = restored.captureState().channels;
    CHECK(!restored.restoreState(bad).has_value());
    CHECK(restored.captureState().channels == before);
}

// Hidden and overlapping nodes, actor depth among other entities, and the room's perspective.
SCHUIMM_TEST(RiggedActor_HiddenNodesDepthAndPerspective)
{
    RigScene scene;
    scene.write("test.room.json", R"({ "version": 1, "id": "test", "size": { "width": 200, "height": 200 },
        "scale_map": { "type": "linear", "points": [ { "y": 0, "scale": 0.5 }, { "y": 200, "scale": 1.5 } ] },
        "actors": [
          { "id": "near", "actor": "puppet.actor.json", "position": [100, 150] },
          { "id": "far", "actor": "puppet.actor.json", "position": [102, 100] } ] })");
    auto room = scene.create();
    ActorInstance& nearer = actorOf(*room, "near");
    ActorInstance& farther = actorOf(*room, "far");
    // The scale map scales the whole rig about its ground point: 1.25 at y 150, 1 at y 100.
    CHECK(near(nearer.effectiveScale(), 1.25f));
    CHECK(sameRect(room->artworkBounds(nearer), {97.5f, 140, 11.25f, 10}));
    CHECK(sameRect(room->artworkBounds(farther), {100, 92, 9, 8}));
    // Each rigged actor is one entity in the room's depth order: the nearer one is drawn later,
    // all its parts together, and is picked first where they overlap.
    const RoomDrawList list = room->drawList();
    REQUIRE(list.items.size() == 2);
    CHECK(&room->actors()[list.items[0].index] == &farther);
    CHECK(&room->actors()[list.items[1].index] == &nearer);
    CHECK(list.items[1].parts.size() == 2);
    REQUIRE(nearer.setPosition({102, 101}).has_value()); // Overlapping the far one, just in front.
    CHECK(room->entityAt({101, 96}).asObject() == nearer.handle());
    // Its hidden arm leaves the other's body visible and clickable behind it.
    REQUIRE(nearer.playAnimation("hide", "gesture").has_value());
    REQUIRE(farther.playAnimation("tilt", "gesture").has_value());
    CHECK(room->entityAt({107.5f, 98.5f}).asObject().isNull());
    CHECK(room->entityAt({104.5f, 94.5f}).asObject() == farther.handle()); // Its turned arm, beside the near body.
}

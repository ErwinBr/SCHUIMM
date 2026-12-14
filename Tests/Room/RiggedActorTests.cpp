// Rigged actors (Milestone 4.10 Part II, Rigs.md "Rigged actors"): actor resources with a rig and
// keyframe clip mappings, clips bound once per actor resource, playback channels animating the
// pose by latest-started precedence, drawing node sprites with their full transforms, bounds,
// picking through inverse node transforms, and channel state round trips.

#include "TestAssets.h"
#include "TestFramework.h"
#include "TestImage.h"

#include "Core/Image/Image.h"
#include "Core/Logging/Logger.h"
#include "Room/AlphaMask.h"
#include "Room/ActorInstance.h"
#include "Room/RoomInstance.h"
#include "Room/RoomLibrary.h"

#include <cmath>
#include <functional>
#include <limits>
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
    CHECK(near(nearer.effectiveScale().x, 1.25f) && near(nearer.effectiveScale().y, 1.25f));
    CHECK(sameRect(room->artworkBounds(nearer), {97.5f, 140, 11.25f, 10}));
    CHECK(sameRect(room->artworkBounds(farther), {100, 92, 9, 8}));
    // A manual X/Y scale scales the whole rig per axis about the ground point (102, 100).
    REQUIRE(farther.setScale({2.0f, 0.5f}).has_value());
    CHECK(sameRect(room->artworkBounds(farther), {98, 96, 18, 4}));
    REQUIRE(farther.setScale({1.0f, 1.0f}).has_value());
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

// --- Review corrections: mirroring, retargeting, restoring (Rigs.md, Animation.md) ---

namespace {

// A five-frame non-looping clip turning the arm by 45 degrees.
constexpr std::string_view shortClip = R"({ "version": 1, "fps": 10, "length": 5, "loop": false, "tracks": [
    { "node": "arm", "property": "rotation", "keyframes": [ { "frame": 0, "value": 45 } ] } ] })";
constexpr std::string_view flipXClip = R"({ "version": 1, "fps": 10, "length": 10, "loop": true, "tracks": [
    { "node": "arm", "property": "flip_x", "keyframes": [ { "frame": 0, "value": true } ] } ] })";
constexpr std::string_view flipYClip = R"({ "version": 1, "fps": 10, "length": 10, "loop": true, "tracks": [
    { "node": "arm", "property": "flip_y", "keyframes": [ { "frame": 0, "value": true } ] } ] })";

// The puppet rig with a base idle mirrored for west, and overlays of every kind: unmirrored
// ("smile", "smile_r"), mirrored only for east ("point"), and directional variants whose looping
// differs (swing), agrees (nod: both not looping; sway: both looping), whose length differs
// (reach), or that are missing for west (east_only).
constexpr std::string_view mirrorActor = R"({ "version": 1, "id": "mirror", "rig": "puppet.rig.json",
    "channels": ["gesture", "face"],
    "animations": {
      "idle": { "east": { "clip": "bob.clip.json" }, "west": { "clip": "bob.clip.json", "flip_x": true } },
      "smile": { "any": { "clip": "tilt.clip.json" } },
      "smile_r": { "any": { "clip": "tilt.clip.json" }, "on_finish": "release" },
      "point": { "east": { "clip": "tilt.clip.json", "flip_x": true }, "west": { "clip": "tilt.clip.json" } },
      "swing": { "east": { "clip": "raise.clip.json" }, "west": { "clip": "bob.clip.json" } },
      "swing_back": { "east": { "clip": "bob.clip.json" }, "west": { "clip": "raise.clip.json" } },
      "nod": { "east": { "clip": "raise.clip.json" }, "west": { "clip": "tilt.clip.json" } },
      "sway": { "east": { "clip": "bob.clip.json" }, "west": { "clip": "hide.clip.json" } },
      "reach": { "east": { "clip": "raise.clip.json" }, "west": { "clip": "short.clip.json" } },
      "east_only": { "east": { "clip": "raise.clip.json" } },
      "flipx": { "any": { "clip": "flipx.clip.json" } },
      "flipy": { "any": { "clip": "flipy.clip.json" } } },
    "default_animation": "idle", "default_facing": "east" })";

struct MirrorScene : RigScene {
    MirrorScene()
    {
        write("short.clip.json", shortClip);
        write("flipx.clip.json", flipXClip);
        write("flipy.clip.json", flipYClip);
        write("mirror.actor.json", mirrorActor);
        write("test.room.json", R"({ "version": 1, "id": "test", "size": { "width": 200, "height": 200 },
            "actors": [ { "id": "m", "actor": "mirror.actor.json", "position": [100, 100] } ] })");
    }
};

const AnimationChannels::Channel& channelOf(const ActorInstance& actor, std::string_view name)
{
    return actor.channels().channel(*actor.channels().find(name));
}

} // namespace

// An overlay never mirrors a rigged actor: only base's directional mapping does, for drawing,
// picking, bounds and saving alike.
SCHUIMM_TEST(RiggedActor_OnlyBaseMirrorsTheRig)
{
    MirrorScene scene;
    auto room = scene.create();
    ActorInstance& m = actorOf(*room, "m");
    const auto front = [&](Vec2 point) { return room->entityAt(point).asObject(); };
    const auto bodyLeft = [&] {
        const RoomDrawList list = room->drawList();
        REQUIRE(list.items.size() == 1 && list.items[0].parts.size() == 2);
        return corner(list.items[0].parts[0], {0, 0}).x; // 98 unmirrored, 102 mirrored.
    };
    CHECK(!m.flipX());
    CHECK(near(bodyLeft(), 98));

    // Mirrored base (west), unmirrored overlay: still mirrored; the arm points right.
    REQUIRE(m.setFacing(Facing::West).has_value());
    CHECK(m.flipX());
    REQUIRE(m.playAnimation("smile", "gesture").has_value());
    CHECK(m.flipX());
    CHECK(near(bodyLeft(), 102));
    CHECK(sameRect(room->artworkBounds(m), {94, 92, 8, 8}));
    CHECK(front({96.5f, 94.5f}) == m.handle()); // The tilted arm, mirrored.
    CHECK(front({103.5f, 94.5f}).isNull());

    // Replacing the overlay, finishing it (held, released) and stopping it change nothing.
    REQUIRE(m.playAnimation("point", "gesture").has_value());
    CHECK(m.flipX());
    REQUIRE(m.playAnimation("smile", "gesture").has_value());
    room->update(1.0); // Whole seconds: base's bob is back at its rest.
    CHECK(channelOf(m, "gesture").player.status() == animation::PlaybackStatus::Finished);
    CHECK(m.channels().contributes(1));
    CHECK(m.flipX());
    REQUIRE(m.playAnimation("smile_r", "gesture").has_value());
    room->update(1.0);
    CHECK(!m.channels().contributes(1));
    CHECK(m.flipX());
    REQUIRE(m.playAnimation("smile", "gesture").has_value());
    REQUIRE(m.stopAnimation("gesture").has_value());
    CHECK(m.flipX());
    CHECK(near(bodyLeft(), 102));

    // Turning base while an overlay plays: the whole rig follows base; the overlay goes on.
    REQUIRE(m.playAnimation("smile", "gesture").has_value());
    REQUIRE(m.setFacing(Facing::East).has_value());
    CHECK(!m.flipX());
    CHECK(near(bodyLeft(), 98));
    CHECK(channelOf(m, "gesture").player.status() == animation::PlaybackStatus::Playing);
    CHECK(front({103.5f, 94.5f}) == m.handle());

    // An unmirrored base with an overlay mapped as mirrored: unmirrored.
    REQUIRE(m.playAnimation("point", "gesture").has_value());
    CHECK(channelOf(m, "gesture").flipX);
    CHECK(!m.flipX());
    CHECK(sameRect(room->artworkBounds(m), {98, 92, 8, 8}));

    // Restored mirrored with overlays: mirrored the same.
    REQUIRE(m.setFacing(Facing::West).has_value());
    REQUIRE(m.playAnimation("smile", "face").has_value());
    const ActorInstance::State state = m.captureState();
    auto other = scene.create();
    ActorInstance& restored = actorOf(*other, "m");
    REQUIRE(restored.restoreState(state).has_value());
    CHECK(restored.flipX());
    CHECK(sameRect(other->artworkBounds(restored), *room->artworkBounds(m)));
    CHECK(other->entityAt({96.5f, 94.5f}).asObject() == restored.handle());
}

// Node flips still mirror their nodes, inside the actor's mirroring.
SCHUIMM_TEST(RiggedActor_NodeFlipsWorkInsideTheActorMirror)
{
    MirrorScene scene;
    auto room = scene.create();
    ActorInstance& m = actorOf(*room, "m");
    const auto front = [&](Vec2 point) { return room->entityAt(point).asObject(); };
    // The arm's transparent pixel, (0, 5) of the sprite, is at room (105.5, 99.5).
    CHECK(front({105.5f, 99.5f}).isNull());
    CHECK(front({106.5f, 99.5f}) == m.handle());
    REQUIRE(m.playAnimation("flipx", "gesture").has_value());
    CHECK(front({105.5f, 99.5f}) == m.handle());
    CHECK(front({106.5f, 99.5f}).isNull());
    // Mirrored by base too: the two mirrorings compose.
    REQUIRE(m.setFacing(Facing::West).has_value());
    CHECK(m.flipX());
    CHECK(front({94.5f, 99.5f}) == m.handle());
    CHECK(front({93.5f, 99.5f}).isNull());
    REQUIRE(m.stopAnimation("gesture").has_value());
    CHECK(front({94.5f, 99.5f}).isNull());
    // flip_y: the arm points up from its shoulder instead of hanging down.
    REQUIRE(m.setFacing(Facing::East).has_value());
    CHECK(front({106, 91}).isNull());
    REQUIRE(m.playAnimation("flipy", "gesture").has_value());
    CHECK(front({106, 91}) == m.handle());
    CHECK(sameRect(room->artworkBounds(m), {98, 88, 9, 12}));
}

// Turning re-resolves an overlay; the completion contract of a playback (looping or not) never
// changes under it.
SCHUIMM_TEST(RiggedActor_RetargetingKeepsOrRenewsThePlaybackByItsLooping)
{
    using animation::PlaybackStatus;
    MirrorScene scene;
    auto room = scene.create();
    ActorInstance& m = actorOf(*room, "m");
    const auto& gesture = channelOf(m, "gesture");
    const auto& face = channelOf(m, "face");
    const auto turn = [&](Facing facing) { REQUIRE(m.setFacing(facing).has_value()); };
    const auto start = [&](std::string_view name) {
        turn(Facing::East);
        REQUIRE(m.stopAnimation("gesture").has_value()); // A fresh playback from the start.
        REQUIRE(m.playAnimation(name, "gesture").has_value());
        room->update(0.35);
    };

    // Compatible, not looping: the same playback (generation), status, position and precedence.
    REQUIRE(m.playAnimation("sway", "face").has_value()); // An unrelated channel.
    const std::uint64_t faceGeneration = face.player.playbackGeneration();
    start("nod");
    std::uint64_t generation = gesture.player.playbackGeneration();
    std::uint64_t precedence = gesture.precedence;
    std::uint64_t position = gesture.player.position();
    turn(Facing::West);
    CHECK_EQ(gesture.player.playbackGeneration(), generation);
    CHECK_EQ(gesture.player.position(), position);
    CHECK_EQ(gesture.precedence, precedence);
    CHECK(gesture.player.status() == PlaybackStatus::Playing);
    CHECK(!gesture.player.clip().loop());
    // Compatible, looping (the face): the same.
    CHECK_EQ(face.player.playbackGeneration(), faceGeneration);
    CHECK(face.player.clip().loop());

    // Incompatible, not looping -> looping: the playback ends (reported) and a new one goes on at
    // the same position, with the same precedence and status.
    start("swing");
    generation = gesture.player.playbackGeneration();
    precedence = gesture.precedence;
    position = gesture.player.position();
    turn(Facing::West);
    CHECK_EQ(gesture.player.playbackGeneration(), generation + 1);
    CHECK_EQ(gesture.reportedGeneration, generation);
    CHECK_EQ(gesture.player.position(), position);
    CHECK_EQ(gesture.precedence, precedence);
    CHECK(gesture.player.status() == PlaybackStatus::Playing);
    CHECK(gesture.player.clip().loop());
    // ...and back, looping -> not looping: again a new playback.
    turn(Facing::East);
    CHECK_EQ(gesture.player.playbackGeneration(), generation + 2);
    CHECK_EQ(gesture.reportedGeneration, generation + 1);
    CHECK(!gesture.player.clip().loop());
    CHECK_EQ(gesture.precedence, precedence);
    CHECK_EQ(face.player.playbackGeneration(), faceGeneration); // Untouched throughout.

    // Paused stays paused, also across an incompatible change.
    start("swing");
    REQUIRE(m.pauseAnimation("gesture").has_value());
    generation = gesture.player.playbackGeneration();
    turn(Facing::West);
    CHECK(gesture.player.status() == PlaybackStatus::Paused);
    CHECK_EQ(gesture.player.playbackGeneration(), generation + 1);
    room->update(0.5);
    CHECK(gesture.player.status() == PlaybackStatus::Paused);

    // Finished and held: stays finished on a non-looping clip; stopped (not replayed) on a
    // looping one, with its generation (already reported).
    start("nod");
    room->update(1.0);
    REQUIRE(gesture.player.status() == PlaybackStatus::Finished);
    generation = gesture.player.playbackGeneration();
    turn(Facing::West);
    CHECK(gesture.player.status() == PlaybackStatus::Finished);
    CHECK_EQ(gesture.player.playbackGeneration(), generation);
    CHECK(m.channels().contributes(1));
    start("swing");
    room->update(1.0);
    REQUIRE(gesture.player.status() == PlaybackStatus::Finished);
    generation = gesture.player.playbackGeneration();
    turn(Facing::West);
    CHECK(gesture.player.status() == PlaybackStatus::Stopped);
    CHECK_EQ(gesture.player.playbackGeneration(), generation);
    CHECK_EQ(gesture.reportedGeneration, generation);

    // Stopped: stays stopped.
    start("swing");
    REQUIRE(m.stopAnimation("gesture").has_value());
    generation = gesture.player.playbackGeneration();
    turn(Facing::West);
    CHECK(gesture.player.status() == PlaybackStatus::Stopped);
    CHECK_EQ(gesture.player.playbackGeneration(), generation);

    // A shorter non-looping clip, past its end: finished at once, the same playback.
    start("reach");
    room->update(0.3); // 6.5 of 10 frames; the west clip has 5.
    generation = gesture.player.playbackGeneration();
    turn(Facing::West);
    CHECK(gesture.player.status() == PlaybackStatus::Finished);
    CHECK_EQ(gesture.player.playbackGeneration(), generation);
    CHECK_EQ(gesture.reportedGeneration, generation);

    // Missing for the new facing: cleared (stopped, no clip); turning back does not replay it.
    start("east_only");
    generation = gesture.player.playbackGeneration();
    turn(Facing::West);
    CHECK(!gesture.player.hasClip());
    CHECK(gesture.player.status() == PlaybackStatus::Stopped);
    CHECK_EQ(gesture.reportedGeneration, generation);
    CHECK(m.flipX()); // Base still turned.
    turn(Facing::East);
    CHECK(gesture.player.hasClip());
    CHECK(gesture.player.status() == PlaybackStatus::Stopped);

    // Every state above restores as captured.
    turn(Facing::West);
    auto other = scene.create();
    ActorInstance& restored = actorOf(*other, "m");
    REQUIRE(restored.restoreState(m.captureState()).has_value());
    CHECK(restored.captureState().channels == m.captureState().channels);
}

// The invariants of saved channel states (AnimationChannels::restored): what no reachable state
// looks like is refused, and nothing changes.
SCHUIMM_TEST(RiggedActor_ImpossibleChannelStatesAreRefused)
{
    using animation::PlaybackStatus;
    MirrorScene scene;
    auto room = scene.create();
    ActorInstance& m = actorOf(*room, "m");
    REQUIRE(m.playAnimation("nod", "gesture").has_value());
    room->update(0.25);
    const ActorInstance::State state = m.captureState();
    REQUIRE(state.channels.channels[1].playback.status == PlaybackStatus::Playing);
    const auto refuses = [&](const char* what, std::string_view message, const std::function<void(ActorInstance::State&)>& change) {
        ActorInstance::State bad = state;
        change(bad);
        auto other = scene.create();
        ActorInstance& target = actorOf(*other, "m");
        const auto before = target.captureState();
        const Status status = target.restoreState(bad);
        if (status) std::fprintf(stderr, "    accepted: %s\n", what);
        CHECK(!status.has_value());
        if (!status) CHECK(contains(status.error().message, message));
        CHECK(target.captureState().channels == before.channels);
    };
    const auto gesture = [](ActorInstance::State& s) -> AnimationChannels::ChannelState& { return s.channels.channels[1]; };
    refuses("playing, reported", "an active playback already reported", [&](auto& s) {
        gesture(s).reportedGeneration = gesture(s).playback.generation;
    });
    refuses("paused, reported", "an active playback already reported", [&](auto& s) {
        gesture(s).playback.status = PlaybackStatus::Paused;
        gesture(s).reportedGeneration = gesture(s).playback.generation;
    });
    refuses("reported ahead", "reported before it started", [&](auto& s) {
        gesture(s).reportedGeneration = gesture(s).playback.generation + 1;
    });
    refuses("generation zero", "an active playback without a generation", [&](auto& s) {
        gesture(s).playback.generation = 0;
        gesture(s).reportedGeneration = 0;
    });
    refuses("finished, unreported", "a finished playback not reported", [&](auto& s) {
        gesture(s).playback.status = PlaybackStatus::Finished;
        gesture(s).playback.position = std::uint64_t{10} * animation::timelineUnitsPerFrame;
    });
    refuses("stopped far behind", "impossible report", [&](auto& s) {
        gesture(s).playback = {true, PlaybackStatus::Stopped, 0, gesture(s).playback.generation + 2};
    });
    refuses("unselected with a history", "a playback without an animation", [&](auto& s) {
        s.channels.channels[2].playback.generation = 3;
        s.channels.channels[2].reportedGeneration = 3;
    });
    refuses("clip dropped", "the animation's clip is missing", [&](auto& s) {
        gesture(s).playback = {false, PlaybackStatus::Stopped, 0, gesture(s).playback.generation};
    });
    refuses("base clip dropped", "", [&](auto& s) {
        s.channels.channels[0].playback = {false, PlaybackStatus::Stopped, 0, s.channels.channels[0].playback.generation};
    });
    refuses("duplicate precedence", "the same precedence", [&](auto& s) {
        gesture(s).precedence = s.channels.channels[0].precedence;
    });
    refuses("counter overflow", "counter out of range", [&](auto& s) { s.channels.nextPrecedence = ~std::uint64_t{0}; });
    refuses("counter zero", "counter out of range", [&](auto& s) { s.channels.nextPrecedence = 0; });
    refuses("generation overflow", "generation out of range", [&](auto& s) {
        gesture(s).playback.generation = ~std::uint64_t{0};
        gesture(s).reportedGeneration = ~std::uint64_t{0} - 1;
    });
    // A channel cleared by turning (no clip for the facing) is a valid state; with a clip there
    // it is not.
    REQUIRE(m.playAnimation("east_only", "face").has_value());
    REQUIRE(m.setFacing(Facing::West).has_value());
    const ActorInstance::State cleared = m.captureState();
    REQUIRE(!cleared.channels.channels[2].playback.hasClip);
    auto other = scene.create();
    REQUIRE(actorOf(*other, "m").restoreState(cleared).has_value());
    ActorInstance::State claimed = cleared;
    claimed.channels.channels[2].playback.hasClip = true;
    CHECK(!actorOf(*other, "m").restoreState(claimed).has_value());
}

// Review correction: picking never converts a point that is not finite. A sprite hit test with a
// NaN or infinite point, a non-finite or empty destination, or an empty source covers nothing.
SCHUIMM_TEST(RiggedActor_SpriteHitTestsRefuseNonFiniteValues)
{
    auto image = Image::create({4, 4});
    REQUIRE(image.has_value());
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) image->pixel(x, y)[3] = 255;
    }
    const AlphaMask mask(*image);
    RoomSprite sprite;
    sprite.source = {0, 0, 4, 4};
    sprite.destination = {0, 0, 4, 4};
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    constexpr float inf = std::numeric_limits<float>::infinity();
    CHECK(sceneSpriteCovers(sprite, {1.5f, 1.5f}, mask));
    for (const Vec2 point : {Vec2{nan, 1.0f}, Vec2{1.0f, nan}, Vec2{inf, 1.0f}, Vec2{1.0f, -inf}, Vec2{nan, nan}}) {
        CHECK(!sceneSpriteCovers(sprite, point, mask));
    }
    for (const RectF destination : {RectF{0, 0, inf, 4}, RectF{0, 0, 4, nan}, RectF{nan, 0, 4, 4}, RectF{0, -inf, 4, 4},
                                    RectF{0, 0, 0, 4}, RectF{0, 0, 4, -4}}) {
        RoomSprite odd = sprite;
        odd.destination = destination;
        CHECK(!sceneSpriteCovers(odd, {1.5f, 1.5f}, mask));
    }
    RoomSprite empty = sprite;
    empty.source = {0, 0, 0, 4};
    CHECK(!sceneSpriteCovers(empty, {1.5f, 1.5f}, mask));
    // A tiny destination: the point maps inside the source, never beyond it.
    RoomSprite tiny = sprite;
    tiny.destination = {0, 0, 1e-38f, 4};
    CHECK(sceneSpriteCovers(tiny, {0.0f, 1.0f}, mask));
}

// The review's case end to end: an arm rotated by -45 degrees with an x scale of 1e-38 is a valid
// node; its sprite's inverse is finite, but mapping room points through it overflows a float.
// Picking anywhere around it stays defined (UBSan: float-cast-overflow) and finds the body.
SCHUIMM_TEST(RiggedActor_PickingANearlySingularNodeStaysDefined)
{
    RigScene scene;
    scene.write("thin.clip.json", R"({ "version": 1, "fps": 10, "length": 10, "loop": true, "tracks": [
        { "node": "arm", "property": "rotation", "keyframes": [ { "frame": 0, "value": -45 } ] },
        { "node": "arm", "property": "scale", "keyframes": [ { "frame": 0, "value": [1e-38, 1] } ] } ] })");
    scene.write("thin.actor.json", R"({ "version": 1, "id": "thin", "rig": "puppet.rig.json",
        "animations": { "idle": { "any": { "clip": "thin.clip.json" } } },
        "default_animation": "idle", "default_facing": "east" })");
    scene.write("test.room.json", R"({ "version": 1, "id": "test", "size": { "width": 200, "height": 200 },
        "actors": [ { "id": "t", "actor": "thin.actor.json", "position": [100, 112] } ] })");
    // The shoulder at (106, 106): on the diagonal, so the inverse's translation cancels and the
    // whole inverse is representable, as in the review.
    auto room = scene.create();
    ActorInstance& thin = actorOf(*room, "t");
    const std::size_t arm = nodeIndex(thin, "arm");
    REQUIRE(thin.pose().nodes()[arm].valid);
    const auto parts = rigParts(thin);
    REQUIRE(parts.size() == 2);
    const auto inverse = parts[1].transform->inverse();
    REQUIRE(inverse.has_value());
    // In float, mapping a room point overflows to NaN; checked, it is finite or refused.
    const Vec2 probe{108.0f, 108.0f};
    const Vec2 unchecked = inverse->apply(probe);
    CHECK(!std::isfinite(unchecked.x) || !std::isfinite(unchecked.y) || inverse->applyChecked(probe).has_value());
    for (float y = 100.0f; y <= 124.0f; y += 0.5f) {
        for (float x = 90.0f; x <= 114.0f; x += 0.5f) (void)room->entityAt({x, y});
    }
    CHECK(room->entityAt({99.5f, 107.5f}).asObject() == thin.handle()); // The body.
    CHECK(room->entityAt({112.0f, 110.0f}).asObject().isNull());
}

// Milestone 4.10 Part III: speed is the channel's. Changing it keeps the playback (generation,
// precedence, position); turning keeps it, also across an incompatible retarget (a new playback).
SCHUIMM_TEST(RiggedActor_ChannelSpeedSurvivesChangesAndTurning)
{
    MirrorScene scene;
    auto room = scene.create();
    ActorInstance& m = actorOf(*room, "m");
    const auto& gesture = channelOf(m, "gesture");
    REQUIRE(m.playAnimation("swing", "gesture").has_value()); // East: not looping; west: looping.
    room->update(0.2);
    const std::uint64_t generation = gesture.player.playbackGeneration();
    const std::uint64_t precedence = gesture.precedence;
    const std::uint64_t position = gesture.player.position();
    const std::uint32_t half = animation::playbackSpeedUnits(0.5).value_or(0);
    REQUIRE(m.setAnimationSpeed("gesture", half).has_value());
    CHECK_EQ(gesture.player.playbackGeneration(), generation);
    CHECK_EQ(gesture.precedence, precedence);
    CHECK_EQ(gesture.player.position(), position);
    CHECK_EQ(m.animationSpeed("gesture").value_or(0), half);
    CHECK_EQ(m.animationSpeed("base").value_or(0), animation::playbackSpeedOne); // Other channels: untouched.
    room->update(0.2); // 0.1 s of clip time at 10 FPS: one frame.
    CHECK_EQ(gesture.player.position(), position + animation::timelineUnitsPerFrame);
    REQUIRE(m.setFacing(Facing::West).has_value()); // Incompatible: a new playback.
    CHECK_EQ(gesture.player.playbackGeneration(), generation + 1);
    CHECK_EQ(gesture.player.speed(), half);
    REQUIRE(m.playAnimation("smile", "gesture").has_value()); // Another animation: still half speed.
    CHECK_EQ(gesture.player.speed(), half);
    CHECK(!m.animationSpeed("nope").has_value());
    CHECK(!m.setAnimationSpeed("nope", half).has_value());
}

namespace {

struct EventNames final : RoomEventListener {
    std::vector<std::string> names;
    void movementEnded(script::ObjectRef, MovementRequestId, MovementOutcome) override {}
    void playbackEnded(script::ObjectRef, bool, std::size_t, std::uint64_t, PlaybackOutcome outcome) override
    {
        names.emplace_back(toString(outcome));
    }
    void animationEvent(script::ObjectRef, bool, std::size_t, std::uint64_t, std::string_view event) override
    {
        names.emplace_back(event);
    }
    void roomDestroyed() override {}
};

} // namespace

// Milestone 4.10 Part III: turning moves a playback to another clip without reaching anything:
// the new clip's events are reached as the playback goes on from the mapped position, and its
// frame 0 only at its next wrap.
SCHUIMM_TEST(RiggedActor_TurningReachesNoEventsOfItsOwn)
{
    MirrorScene scene;
    scene.write("march_e.clip.json", R"({ "version": 1, "fps": 10, "length": 10, "loop": true,
        "events": [ { "frame": 0, "event": "east_zero" }, { "frame": 5, "event": "east_five" } ],
        "tracks": [ { "node": "arm", "property": "rotation", "keyframes": [ { "frame": 0, "value": 5 } ] } ] })");
    scene.write("march_w.clip.json", R"({ "version": 1, "fps": 10, "length": 10, "loop": true,
        "events": [ { "frame": 0, "event": "west_zero" }, { "frame": 5, "event": "west_five" } ],
        "tracks": [ { "node": "arm", "property": "rotation", "keyframes": [ { "frame": 0, "value": -5 } ] } ] })");
    std::string actor(mirrorActor);
    actor.replace(actor.find(R"("flipx": {)"), 10,
                  R"("march": { "east": { "clip": "march_e.clip.json" }, "west": { "clip": "march_w.clip.json" } }, "flipx": {)");
    scene.write("mirror.actor.json", actor);
    auto room = scene.create();
    EventNames events;
    room->setEventListener(&events);
    ActorInstance& m = actorOf(*room, "m");
    room->update(0.1);
    events.names.clear();
    REQUIRE(m.playAnimation("march", "gesture").has_value());
    room->update(0.3); // Frames 0 to 3.
    CHECK(events.names == (std::vector<std::string>{"east_zero"}));
    events.names.clear();
    REQUIRE(m.setFacing(Facing::West).has_value()); // The same playback on the west clip, at frame 3.
    CHECK(events.names.empty());
    room->update(0.3); // 3 to 6.
    CHECK(events.names == (std::vector<std::string>{"west_five"}));
    room->update(0.5); // 6 to 11: the wrap.
    CHECK(events.names == (std::vector<std::string>{"west_five", "west_zero"}));
    // Turning before the first advance keeps the start still to be reached, on the new clip.
    events.names.clear();
    REQUIRE(m.restartAnimation("gesture").has_value());
    REQUIRE(m.setFacing(Facing::East).has_value());
    room->update(0.1);
    CHECK(events.names == (std::vector<std::string>{"replaced", "east_zero"}));    room->setEventListener(nullptr); // The listener goes before the room.
}

namespace {

// A MirrorScene whose actor has "stride": 24 frames at 12 FPS facing east, 16 at 24 FPS facing
// west (both looping, or west not looping), with or without preserve_phase, and "reach_r" in
// the other direction.
struct PhaseScene : MirrorScene {
    explicit PhaseScene(bool preserve, bool westLoops = true)
    {
        write("stride_e.clip.json", R"({ "version": 1, "fps": 12, "length": 24, "loop": true,
            "tracks": [ { "node": "arm", "property": "rotation", "keyframes": [ { "frame": 0, "value": 0 }, { "frame": 24, "value": 240 } ] } ] })");
        write("stride_w.clip.json", concat(R"({ "version": 1, "fps": 24, "length": 16, "loop": )", westLoops ? "true" : "false", R"(,
            "tracks": [ { "node": "arm", "property": "rotation", "keyframes": [ { "frame": 0, "value": 0 }, { "frame": 16, "value": -160 } ] } ] })"));
        std::string actor(mirrorActor);
        actor.replace(actor.find(R"("flipx": {)"), 10,
                      concat(R"("stride": { "east": { "clip": "stride_e.clip.json" }, "west": { "clip": "stride_w.clip.json" })",
                             preserve ? R"(, "preserve_phase": true)" : "", R"( }, "flipx": {)"));
        write("mirror.actor.json", actor);
    }
};

constexpr std::uint64_t U = animation::timelineUnitsPerFrame;

} // namespace

// Milestone 4.10 Part III: preserve_phase maps the normalised phase when the clip changes: frame
// 15 of 24 is frame 10 of 16, on every channel, base included, as the same playback.
SCHUIMM_TEST(RiggedActor_PreservePhaseMapsTheNormalisedPosition)
{
    for (const char* channel : {"base", "gesture"}) {
        PhaseScene scene(true);
        auto room = scene.create();
        ActorInstance& m = actorOf(*room, "m");
        const auto& player = channelOf(m, channel).player;
        REQUIRE(m.playAnimation("stride", channel).has_value());
        room->update(15.0 / 12.0); // Frame 15 of the east clip.
        REQUIRE(player.position() == 15 * U);
        const std::uint64_t generation = player.playbackGeneration();
        const std::uint32_t speed = animation::playbackSpeedUnits(0.75).value_or(0);
        REQUIRE(m.setAnimationSpeed(channel, speed).has_value());
        REQUIRE(m.setFacing(Facing::West).has_value());
        CHECK_EQ(player.position(), 10 * U);
        CHECK_EQ(player.playbackGeneration(), generation); // The same playback.
        CHECK_EQ(player.speed(), speed);
        CHECK(player.status() == animation::PlaybackStatus::Playing);
        // A fraction of a frame: floor(position * 16 / 24), exactly.
        room->update(0.0013);
        const std::uint64_t west = player.position();
        REQUIRE(m.setFacing(Facing::East).has_value());
        CHECK_EQ(player.position(), west * 24 / 16); // Below 2^50: no overflow in the check.
        // Back west: the floor never rounds up, so the phase never moves forward.
        REQUIRE(m.setFacing(Facing::West).has_value());
        CHECK(player.position() <= west);
        CHECK(west - player.position() <= 1);
        room->setEventListener(nullptr);
    }
}

SCHUIMM_TEST(RiggedActor_PreservePhaseEdgesAndWhatItLeavesAlone)
{
    // The last unit before the end maps below the new end: no wrap, no finish.
    {
        PhaseScene scene(true);
        auto room = scene.create();
        ActorInstance& m = actorOf(*room, "m");
        const auto& player = channelOf(m, "gesture").player;
        REQUIRE(m.playAnimation("stride", "gesture").has_value());
        (void)m.update(2 * animation::flicksPerSecond - 1); // 12 units (one flick at 12 FPS) before the end.
        REQUIRE(player.position() == 24 * U - 12);
        REQUIRE(m.setFacing(Facing::West).has_value());
        CHECK_EQ(player.position(), 16 * U - 8);
        CHECK(player.position() < 16 * U);
        CHECK(player.status() == animation::PlaybackStatus::Playing);
    }
    // Paused stays paused at the mapped phase; without preserve_phase base restarts and other
    // channels keep the frame position (wrapped).
    for (const bool preserve : {true, false}) {
        PhaseScene scene(preserve);
        auto room = scene.create();
        ActorInstance& m = actorOf(*room, "m");
        const auto& base = channelOf(m, "base").player;
        const auto& gesture = channelOf(m, "gesture").player;
        REQUIRE(m.playAnimation("stride").has_value());
        REQUIRE(m.playAnimation("stride", "gesture").has_value());
        room->update(18.0 / 12.0); // Frame 18 of 24.
        REQUIRE(m.pauseAnimation("gesture").has_value());
        const std::uint64_t baseGeneration = base.playbackGeneration();
        REQUIRE(m.setFacing(Facing::West).has_value());
        CHECK(gesture.status() == animation::PlaybackStatus::Paused);
        if (preserve) {
            CHECK_EQ(base.position(), 12 * U);
            CHECK_EQ(gesture.position(), 12 * U);
            CHECK_EQ(base.playbackGeneration(), baseGeneration);
        } else {
            CHECK_EQ(base.position(), std::uint64_t{0}); // Restarted: a new playback.
            CHECK_EQ(base.playbackGeneration(), baseGeneration + 1);
            CHECK_EQ(gesture.position(), 2 * U); // 18 wrapped on 16.
        }
    }
    // Stopped and finished playbacks, and explicit requests, start at 0 as before.
    {
        PhaseScene scene(true);
        auto room = scene.create();
        ActorInstance& m = actorOf(*room, "m");
        const auto& gesture = channelOf(m, "gesture").player;
        REQUIRE(m.playAnimation("stride", "gesture").has_value());
        room->update(1.0);
        REQUIRE(m.stopAnimation("gesture").has_value());
        REQUIRE(m.setFacing(Facing::West).has_value());
        CHECK(gesture.status() == animation::PlaybackStatus::Stopped);
        CHECK_EQ(gesture.position(), std::uint64_t{0});
    }
    // Looping changes (west does not loop): a new playback, at the mapped phase.
    {
        PhaseScene scene(true, false);
        auto room = scene.create();
        EventNames events;
        room->setEventListener(&events);
        ActorInstance& m = actorOf(*room, "m");
        const auto& gesture = channelOf(m, "gesture").player;
        REQUIRE(m.playAnimation("stride", "gesture").has_value());
        room->update(21.0 / 12.0);
        const std::uint64_t generation = gesture.playbackGeneration();
        events.names.clear();
        REQUIRE(m.setFacing(Facing::West).has_value());
        CHECK(events.names == (std::vector<std::string>{"replaced"}));
        CHECK_EQ(gesture.playbackGeneration(), generation + 1);
        CHECK_EQ(gesture.position(), 14 * U);
        CHECK(gesture.status() == animation::PlaybackStatus::Playing);
        room->setEventListener(nullptr);
    }
}

// --- Whole-actor rotation (Rooms.md, "Projection and appearance") --------------------------------

namespace {

// A sprite actor: one frame of body.png (4 x 8, pivot at its bottom centre).
constexpr std::string_view stickAnimation = R"({ "version": 1, "clips": {
  "stand": { "fps": 10, "loop": true, "frames": [ { "image": "body.png", "source": [0, 0, 4, 8], "pivot": [2, 8], "hold": 1 } ] } } })";
constexpr std::string_view stickActor = R"({ "version": 1, "id": "stick", "animation_resources": { "main": "stick.anim.json" },
    "animations": { "idle": { "any": { "resource": "main", "clip": "stand" } } },
    "default_animation": "idle", "default_facing": "south" })";

// Turning by 90 degrees clockwise about `anchor` (screen y points down).
Vec2 turned90(Vec2 anchor, Vec2 local) { return {anchor.x - local.y, anchor.y + local.x}; }

} // namespace

// A rig is bounded as it is drawn when it turns: every part's corners turned, then boxed. Two thin
// parts far apart on a diagonal leave the corners of the rig's own box empty, so turning that box
// instead would give a much larger rectangle (automatic speech would stand too high). A turned
// polygon hit area is bounded by its turned points likewise.
SCHUIMM_TEST(ActorRotation_TurnedRigsAreBoundedByTheirTurnedParts)
{
    RigScene scene;
    scene.write("spread.rig.json", R"({ "version": 1, "nodes": [
        { "name": "root" },
        { "name": "low", "parent": "root", "position": [-40, 0], "sprite": { "image": "body.png", "pivot": [2, 8] } },
        { "name": "high", "parent": "root", "position": [40, -40], "sprite": { "image": "body.png", "pivot": [2, 8] } } ] })");
    scene.write("still.clip.json", R"({ "version": 1, "fps": 10, "length": 10, "loop": true, "tracks": [
        { "node": "root", "property": "position", "keyframes": [ { "frame": 0, "value": [0, 0] } ] } ] })");
    scene.write("spread.actor.json", R"({ "version": 1, "id": "spread", "rig": "spread.rig.json",
        "animations": { "idle": { "any": { "clip": "still.clip.json" } } },
        "default_animation": "idle", "default_facing": "south" })");
    scene.write("test.room.json", R"({ "version": 1, "id": "test", "size": { "width": 400, "height": 400 },
        "actors": [
          { "id": "spread", "actor": "spread.actor.json", "position": [200, 200] },
          { "id": "fenced", "actor": "spread.actor.json", "position": [100, 300],
            "hit_area": { "type": "polygon", "points": [[-30, -2], [30, -2], [30, 2], [-30, 2]] } } ] })");
    auto room = scene.create();
    ActorInstance& spread = actorOf(*room, "spread");
    const SceneView view{{400, 400}, {200, 200}, 1.0f, false}; // Room and screen coincide.
    // The parts' corners relative to the ground point: x [-42, -38] y [-8, 0], x [38, 42] y [-48, -40].
    const std::vector<Vec2> corners{{-42, -8}, {-38, -8}, {-38, 0}, {-42, 0}, {38, -48}, {42, -48}, {42, -40}, {38, -40}};
    const auto turnedBox = [](const std::vector<Vec2>& points, Vec2 anchor, float degrees) {
        const double radians = static_cast<double>(degrees) * 3.14159265358979323846 / 180.0;
        const auto c = static_cast<float>(std::cos(radians));
        const auto s = static_cast<float>(std::sin(radians));
        Vec2 low{1e9f, 1e9f};
        Vec2 high{-1e9f, -1e9f};
        for (const Vec2 p : points) {
            const Vec2 q{anchor.x + p.x * c - p.y * s, anchor.y + p.x * s + p.y * c};
            low = {std::min(low.x, q.x), std::min(low.y, q.y)};
            high = {std::max(high.x, q.x), std::max(high.y, q.y)};
        }
        return RectF{low.x, low.y, high.x - low.x, high.y - low.y};
    };
    // Unturned: the rig's own box.
    CHECK(sameRect(room->artworkScreenBounds(spread, view), {158, 152, 84, 48}));
    const std::vector<Vec2> rigBox{{-42, -48}, {42, -48}, {42, 0}, {-42, 0}};
    for (const float degrees : {30.0f, 45.0f, 300.0f}) {
        Appearance a = spread.appearance();
        a.rotation = degrees;
        REQUIRE(spread.setAppearance(a).has_value());
        const auto bounds = room->artworkScreenBounds(spread, view);
        CHECK(sameRect(bounds, turnedBox(corners, {200, 200}, degrees)));
        // Strictly inside the turned box of the whole rig.
        const RectF loose = turnedBox(rigBox, {200, 200}, degrees);
        REQUIRE(bounds.has_value());
        CHECK(bounds->width * bounds->height < loose.width * loose.height - 100.0f);
        // Composition bounds agree (no hit area).
        CHECK(sameRect(room->screenFootprint(spread, view), *bounds));
    }

    // A thin polygon area turned 45 degrees: its turned points, not its turned box.
    ActorInstance& fenced = actorOf(*room, "fenced");
    Appearance a = fenced.appearance();
    a.rotation = 45.0f;
    REQUIRE(fenced.setAppearance(a).has_value());
    const RectF area = turnedBox({{-30, -2}, {30, -2}, {30, 2}, {-30, 2}}, {100, 300}, 45.0f);
    const auto artwork = room->artworkScreenBounds(fenced, view);
    REQUIRE(artwork.has_value());
    const float left = std::min(area.x, artwork->x);
    const float top = std::min(area.y, artwork->y);
    const float right = std::max(area.x + area.width, artwork->x + artwork->width);
    const float bottom = std::max(area.y + area.height, artwork->y + artwork->height);
    CHECK(sameRect(room->screenFootprint(fenced, view), {left, top, right - left, bottom - top}));
}

SCHUIMM_TEST(ActorRotation_TurnsDrawingPickingAndBoundsAboutTheGroundPoint)
{
    RigScene scene;
    scene.write("stick.anim.json", stickAnimation);
    scene.write("stick.actor.json", stickActor);
    scene.write("test.room.json", R"({ "version": 1, "id": "test", "size": { "width": 200, "height": 200 },
        "actors": [
          { "id": "stick", "actor": "stick.actor.json", "position": [100, 100], "rotation": -270 },
          { "id": "puppet", "actor": "puppet.actor.json", "position": [50, 100] },
          { "id": "boxed", "actor": "puppet.actor.json", "position": [150, 50],
            "hit_area": { "type": "rectangle", "position": [-10, -2], "size": [4, 2] } } ] })");
    auto room = scene.create();
    ActorInstance& stick = actorOf(*room, "stick");
    const SceneView view{{200, 200}, {100, 100}, 1.0f, false}; // Room and screen coincide.
    // The placement's rotation, normalized; nothing logical changes.
    CHECK(stick.appearance().rotation == 90.0f);
    CHECK((stick.position() == Vec2{100, 100}));
    CHECK(stick.facing() == Facing::South);
    CHECK(stick.depth() == 100.0f);
    // Drawn turned about the ground point: x [100, 108], y [98, 102].
    const RoomDrawList list = room->drawList(view);
    const RoomDrawItem* drawnStick = nullptr;
    for (const RoomDrawItem& item : list.items) {
        if (item.kind == RoomDrawKind::Actor && &room->actors()[item.index] == &stick) drawnStick = &item;
    }
    REQUIRE(drawnStick != nullptr);
    CHECK(drawnStick->rotation == 90.0f);
    CHECK((drawnStick->anchor == Vec2{100, 100}));
    CHECK(sameRect(room->artworkScreenBounds(stick, view), {100, 98, 8, 4}));
    CHECK(room->entityAt(turned90({100, 100}, {1, -6}), view).asObject() == stick.handle());
    CHECK(room->entityAt({99, 95}, view).asObject().isNull()); // Where the unturned artwork was.
    // Crossing zero either way.
    Appearance a = stick.appearance();
    a.rotation = *normalizeRotation(-10.0f);
    REQUIRE(stick.setAppearance(a).has_value());
    CHECK(stick.appearance().rotation == 350.0f);
    a.rotation = *normalizeRotation(370.0f);
    REQUIRE(stick.setAppearance(a).has_value());
    CHECK(stick.appearance().rotation == 10.0f);

    // A rig turns as a whole: its pose and part transforms stay as they are.
    ActorInstance& puppet = actorOf(*room, "puppet");
    const auto before = room->drawList(view);
    a = puppet.appearance();
    a.rotation = 90.0f;
    REQUIRE(puppet.setAppearance(a).has_value());
    const auto after = room->drawList(view);
    const auto partsOf = [&](const RoomDrawList& l) {
        for (const RoomDrawItem& item : l.items) {
            if (item.kind == RoomDrawKind::Actor && &room->actors()[item.index] == &puppet) return item.parts;
        }
        return std::vector<RoomSprite>{};
    };
    const auto partsBefore = partsOf(before);
    const auto partsAfter = partsOf(after);
    REQUIRE(partsBefore.size() == 2);
    REQUIRE(partsAfter.size() == 2);
    for (std::size_t i = 0; i < 2; ++i) CHECK(*partsBefore[i].transform == *partsAfter[i].transform);
    // Local bounds x [-2, 7], y [-8, 0], turned: x [0, 8], y [-2, 7] from (50, 100).
    CHECK(sameRect(room->artworkScreenBounds(puppet, view), {50, 98, 8, 9}));
    CHECK(room->entityAt(turned90({50, 100}, {1, -4}), view).asObject() == puppet.handle()); // The body.
    CHECK(room->entityAt(turned90({50, 100}, {6, -3}), view).asObject() == puppet.handle()); // The arm.
    CHECK(room->entityAt({56, 97}, view).asObject().isNull()); // The unturned arm.

    // An authored hit area turns and scales (per axis) with the whole actor: x [140, 144] and
    // y [48, 50] become x [150, 152], y [40, 44] at 90 degrees.
    ActorInstance& boxed = actorOf(*room, "boxed");
    a = boxed.appearance();
    a.rotation = 90.0f;
    REQUIRE(boxed.setAppearance(a).has_value());
    CHECK(room->entityAt({151, 42}, view).asObject() == boxed.handle());
    CHECK(room->entityAt({142, 49}, view).asObject().isNull());
    REQUIRE(boxed.setScale({2.0f, 1.0f}).has_value()); // x [-20, -12] before turning.
    CHECK(room->entityAt({151, 35}, view).asObject() == boxed.handle());
    CHECK(room->entityAt({151, 42}, view).asObject().isNull());
    // Its depth is untouched.
    CHECK(boxed.depth() == 50.0f);
}

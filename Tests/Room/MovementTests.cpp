// Actor movement: walking along navigation paths, timing, replacement and cancellation, facing
// and locomotion animation, and room perspective (scale maps, base vs perspective scale,
// perspective-adjusted speed). Headless: images are PNG headers only.

#include "TestAssets.h"
#include "TestFramework.h"
#include "TestImage.h"

#include "Core/Common/GeometryPredicates.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Logging/Logger.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Room/Perspective.h"
#include "Room/RoomInstance.h"
#include "Room/RoomLibrary.h"
#include "Script/Runtime/ScriptHost.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace schuimm;
using namespace schuimm::room;
using navigation::DestinationPolicy;

namespace {

std::span<const std::byte> bytesOf(std::string_view text)
{
    return std::as_bytes(std::span(text.data(), text.size()));
}

bool near(Vec2 a, Vec2 b, double tolerance = 1e-3)
{
    const bool ok = distance(a, b) <= tolerance;
    if (!ok) std::fprintf(stderr, "    (%g, %g) is not near (%g, %g)\n", static_cast<double>(a.x), static_cast<double>(a.y),
                          static_cast<double>(b.x), static_cast<double>(b.y));
    return ok;
}

constexpr std::string_view walkerAnimation = R"({ "version": 1, "clips": {
  "idle_south": { "fps": 60, "loop": true, "frames": [ { "image": "Actors/walker.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "hold": 30 } ] },
  "idle_north": { "fps": 60, "loop": true, "frames": [ { "image": "Actors/walker.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "hold": 30 } ] },
  "idle_east": { "fps": 60, "loop": true, "frames": [ { "image": "Actors/walker.png", "source": [32, 0, 16, 32], "pivot": [8, 32], "hold": 30 } ] },
  "walk_south": { "fps": 60, "loop": true, "frames": [
    { "image": "Actors/walker.png", "source": [0, 32, 16, 32], "pivot": [8, 32], "hold": 6 },
    { "image": "Actors/walker.png", "source": [16, 32, 16, 32], "pivot": [8, 32], "hold": 6 } ] },
  "walk_north": { "fps": 60, "loop": true, "frames": [ { "image": "Actors/walker.png", "source": [32, 32, 16, 32], "pivot": [8, 32], "hold": 6 } ] },
  "walk_east": { "fps": 60, "loop": true, "frames": [ { "image": "Actors/walker.png", "source": [48, 32, 16, 32], "pivot": [8, 32], "hold": 6 } ] },
  "walk_once": { "fps": 60, "loop": false, "frames": [
    { "image": "Actors/walker.png", "source": [0, 32, 16, 32], "pivot": [8, 32], "hold": 6 },
    { "image": "Actors/walker.png", "source": [16, 32, 16, 32], "pivot": [8, 32], "hold": 6 } ] }
} })";

// Three authored directions, west mirrored, diagonals falling back to south.
constexpr std::string_view walkerActor = R"({ "version": 1, "id": "walker",
  "animation_resources": { "main": "Actors/walker.anim.json" },
  "animations": {
    "idle": { "south": { "resource": "main", "clip": "idle_south" }, "north": { "resource": "main", "clip": "idle_north" },
              "east": { "resource": "main", "clip": "idle_east" },
              "west": { "resource": "main", "clip": "idle_east", "flip_x": true }, "fallback": "south" },
    "walk": { "south": { "resource": "main", "clip": "walk_south" }, "north": { "resource": "main", "clip": "walk_north" },
              "east": { "resource": "main", "clip": "walk_east" },
              "west": { "resource": "main", "clip": "walk_east", "flip_x": true }, "fallback": "south" } },
  "default_animation": "idle", "default_facing": "south",
  "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle" } })";

// Walks only south: no clip for other directions and no fallback.
constexpr std::string_view stiffActor = R"({ "version": 1, "id": "stiff",
  "animation_resources": { "main": "Actors/walker.anim.json" },
  "animations": {
    "idle": { "any": { "resource": "main", "clip": "idle_south" } },
    "walk": { "south": { "resource": "main", "clip": "walk_south" } } },
  "default_animation": "idle", "default_facing": "south",
  "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle" } })";

// A fixed-size actor that walks at a constant speed.
constexpr std::string_view steadyActor = R"({ "version": 1, "id": "steady",
  "animation_resources": { "main": "Actors/walker.anim.json" },
  "animations": { "idle": { "any": { "resource": "main", "clip": "idle_south" } },
                  "walk": { "any": { "resource": "main", "clip": "walk_south" } } },
  "default_animation": "idle", "default_facing": "south", "perspective_scale": false,
  "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle", "perspective_speed": false } })";

// A non-looping walk clip.
constexpr std::string_view shufflerActor = R"({ "version": 1, "id": "shuffler",
  "animation_resources": { "main": "Actors/walker.anim.json" },
  "animations": { "idle": { "any": { "resource": "main", "clip": "idle_south" } },
                  "walk": { "any": { "resource": "main", "clip": "walk_once" } } },
  "default_animation": "idle", "default_facing": "south",
  "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle" } })";

// Walk and idle resolve to the same clip.
constexpr std::string_view glideActor = R"({ "version": 1, "id": "glide",
  "animation_resources": { "main": "Actors/walker.anim.json" },
  "animations": { "idle": { "any": { "resource": "main", "clip": "walk_south" } },
                  "walk": { "any": { "resource": "main", "clip": "walk_south" } } },
  "default_animation": "idle", "default_facing": "south",
  "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle" } })";

constexpr std::string_view decorativeActor = R"({ "version": 1, "id": "plant",
  "animation_resources": { "main": "Actors/walker.anim.json" },
  "animations": { "idle": { "any": { "resource": "main", "clip": "idle_south" } } },
  "default_animation": "idle", "default_facing": "south" })";

// 400 x 300, all walkable, no scale map.
constexpr std::string_view flatRoom = R"({ "version": 1, "id": "flat", "size": { "width": 400, "height": 300 },
  "navigation": { "walkable_areas": [ { "id": "floor", "points": [[0, 0], [400, 0], [400, 300], [0, 300]] } ] },
  "actors": [
    { "id": "hero", "actor": "Actors/walker.actor.json", "position": [100, 100] },
    { "id": "guard", "actor": "Actors/walker.actor.json", "position": [300, 250], "walk_speed": 50 },
    { "id": "stiff", "actor": "Actors/stiff.actor.json", "position": [200, 150] },
    { "id": "plant", "actor": "Actors/plant.actor.json", "position": [50, 50] },
    { "id": "shuffler", "actor": "Actors/shuffler.actor.json", "position": [50, 280] },
    { "id": "glide", "actor": "Actors/glide.actor.json", "position": [350, 20] } ] })";

// Far from the origin (float spacing 1/256 px there), with diagonal edges.
constexpr std::string_view farRoom = R"({ "version": 1, "id": "far", "size": { "width": 65536, "height": 65536 },
  "navigation": { "walkable_areas": [
    { "id": "a", "points": [[60000.3, 60000.7], [60800.1, 60100.9], [60700.6, 60900.2], [59900.4, 60800.8]] },
    { "id": "b", "points": [[60500.5, 60400.2], [61300.7, 60300.3], [61400.1, 61100.6], [60600.9, 61200.4]] } ] },
  "actors": [ { "id": "hero", "actor": "Actors/steady.actor.json", "position": [60400, 60450] } ] })";

// A U-shaped floor (the notch, x 160..240 and y 0..200, is not walkable), a separate balcony, and
// a scale map from 0.5 at y 100 to 1.5 at y 300.
constexpr std::string_view uRoom = R"({ "version": 1, "id": "yard", "size": { "width": 600, "height": 300 },
  "scale_map": { "type": "linear", "points": [ { "y": 100, "scale": 0.5 }, { "y": 300, "scale": 1.5 } ] },
  "navigation": { "walkable_areas": [
    { "id": "floor", "points": [[0, 0], [160, 0], [160, 200], [240, 200], [240, 0], [400, 0], [400, 300], [0, 300]] },
    { "id": "balcony", "points": [[450, 0], [600, 0], [600, 100], [450, 100]] } ] },
  "actors": [
    { "id": "hero", "actor": "Actors/walker.actor.json", "position": [80, 100] },
    { "id": "steady", "actor": "Actors/steady.actor.json", "position": [80, 150] } ] })";

constexpr std::string_view noNavigationRoom = R"({ "version": 1, "id": "void", "size": { "width": 100, "height": 100 },
  "actors": [ { "id": "hero", "actor": "Actors/walker.actor.json", "position": [50, 50] } ] })";

struct MovementFixture {
    std::string root = test::makeScratchDirectory("movement");
    Logger logger{LogLevel::Error};
    script::ScriptHost host{logger};
    std::unique_ptr<AssetLocator> locator;
    std::unique_ptr<RoomLibrary> library;

    MovementFixture()
    {
        write("Actors/walker.png", test::opaquePng(64, 64));
        write("Actors/walker.anim.json", bytesOf(walkerAnimation));
        write("Actors/walker.actor.json", bytesOf(walkerActor));
        write("Actors/stiff.actor.json", bytesOf(stiffActor));
        write("Actors/steady.actor.json", bytesOf(steadyActor));
        write("Actors/plant.actor.json", bytesOf(decorativeActor));
        write("Actors/shuffler.actor.json", bytesOf(shufflerActor));
        write("Actors/glide.actor.json", bytesOf(glideActor));
        write("Rooms/Far.room.json", bytesOf(farRoom));
        write("Rooms/Flat.room.json", bytesOf(flatRoom));
        write("Rooms/Yard.room.json", bytesOf(uRoom));
        write("Rooms/Void.room.json", bytesOf(noNavigationRoom));
        locator = std::make_unique<AssetLocator>(AssetLocator::create(root).value());
        library = std::make_unique<RoomLibrary>(*locator);
    }

    void write(std::string_view asset, std::span<const std::byte> bytes) const
    {
        const std::string file = path::join(root, asset);
        REQUIRE(fs::createDirectories(path::parent(file)).has_value());
        REQUIRE(fs::writeFile(file, bytes).has_value());
    }

    std::unique_ptr<RoomInstance> room(std::string_view name)
    {
        auto loaded = library->load(AssetPath::parse(concat("Rooms/", name, ".room.json")).value());
        if (!loaded) std::fprintf(stderr, "%s\n", loaded.error().message.c_str());
        REQUIRE(loaded.has_value());
        auto instance = RoomInstance::create(*loaded, host);
        REQUIRE(instance.has_value());
        return std::move(*instance);
    }
};

std::string clipName(const ActorInstance& actor)
{
    return actor.player().clip().clip().name;
}

// Updates in steps of `step` seconds for `total` seconds (the last step shorter if needed).
void run(RoomInstance& room, double total, double step)
{
    double done = 0.0;
    while (done < total - 1e-12) {
        const double dt = std::min(step, total - done);
        room.update(dt);
        done += dt;
    }
}

} // namespace

// --- Facing ---

SCHUIMM_TEST(Movement_FacingFromDirection)
{
    CHECK(facingFromDirection({1, 0}) == Facing::East);
    CHECK(facingFromDirection({1, -1}) == Facing::NorthEast); // y points down: up is north.
    CHECK(facingFromDirection({0, -1}) == Facing::North);
    CHECK(facingFromDirection({-1, -1}) == Facing::NorthWest);
    CHECK(facingFromDirection({-1, 0}) == Facing::West);
    CHECK(facingFromDirection({-1, 1}) == Facing::SouthWest);
    CHECK(facingFromDirection({0, 1}) == Facing::South);
    CHECK(facingFromDirection({1, 1}) == Facing::SouthEast);
    CHECK(!facingFromDirection({0, 0}).has_value());
    CHECK(!facingFromDirection({std::nanf(""), 1}).has_value());
    // Sector boundaries (22.5 degrees from a compass direction) go counter-clockwise on screen.
    const double t = std::tan(22.5 * 3.14159265358979323846 / 180.0);
    CHECK(facingFromDirection({1, static_cast<float>(-t * 0.999)}) == Facing::East);
    CHECK(facingFromDirection({1, static_cast<float>(-t * 1.001)}) == Facing::NorthEast);
    CHECK(facingFromDirection({1, static_cast<float>(t * 0.999)}) == Facing::East);
    CHECK(facingFromDirection({1, static_cast<float>(t * 1.001)}) == Facing::SouthEast);
    CHECK(facingFromDirection({-100, -1}) == Facing::West);
    CHECK(facingFromDirection({-100, 1}) == Facing::West);
}

// --- Walking ---

SCHUIMM_TEST(Movement_WalksASegmentAtItsSpeedAndArrivesExactly)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& hero = *room->actor("hero");
    const auto request = room->walkTo(hero, {300, 100});
    REQUIRE(request.has_value());
    CHECK(!request->completed);
    CHECK(request->id != 0);
    CHECK(hero.isWalking());
    CHECK(hero.facing() == Facing::East);
    CHECK(clipName(hero) == "walk_east");
    room->update(1.0);
    CHECK(near(hero.position(), {200, 100}));
    room->update(0.5);
    CHECK(near(hero.position(), {250, 100}));
    room->update(5.0); // Much longer than needed: no overshoot.
    CHECK(hero.position() == (Vec2{300, 100}));
    CHECK(hero.movementStatus() == MovementStatus::Completed);
    CHECK(hero.movement().request == request->id);
    // The walk clip plays on until the idle settles (continuous walking), and the walk animation
    // is the one reported until then.
    CHECK(hero.pendingIdle());
    CHECK(room->hasPendingIdles());
    CHECK(clipName(hero) == "walk_east");
    CHECK(hero.animation() == "walk");
    room->settlePendingIdles();
    CHECK(!hero.pendingIdle());
    CHECK(hero.animation() == "idle");
    CHECK(clipName(hero) == "idle_east"); // Idle, keeping the last facing.
    CHECK(hero.facing() == Facing::East);
    room->update(1.0);
    CHECK(hero.position() == (Vec2{300, 100}));
}

SCHUIMM_TEST(Movement_ZeroTimeAndZeroDistance)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& hero = *room->actor("hero");
    const std::string clipBefore = clipName(hero);
    const auto here = room->walkTo(hero, {100, 100});
    REQUIRE(here.has_value());
    CHECK(here->completed);
    CHECK(hero.movementStatus() == MovementStatus::Completed);
    CHECK(clipName(hero) == clipBefore); // No animation change for a walk that never started.
    REQUIRE(room->walkTo(hero, {200, 100}).has_value());
    room->update(0.0);
    CHECK(hero.position() == (Vec2{100, 100}));
    CHECK(hero.isWalking());
}

SCHUIMM_TEST(Movement_FollowsAPathAroundAnObstacle)
{
    MovementFixture fixture;
    const auto room = fixture.room("Yard");
    ActorInstance& steady = *room->actor("steady"); // Constant speed: easy to time.
    const auto request = room->walkTo(steady, {320, 150});
    REQUIRE(request.has_value());
    const auto& path = steady.movement().path;
    REQUIRE(path.size() == 4);
    CHECK(near(path[1], {160, 200}));
    CHECK(near(path[2], {240, 200}));
    double length = 0.0;
    for (std::size_t i = 1; i < path.size(); ++i) {
        CHECK(room->navigation()->isSegmentWalkable(path[i - 1], path[i]));
        length += distance(path[i - 1], path[i]);
    }
    // Past both corners in one update: the remaining time carries over.
    const double toSecondCorner = (distance({80, 150}, {160, 200}) + 80.0) / 100.0;
    room->update(toSecondCorner + 0.1);
    CHECK(near(steady.position(), lerp(path[2], path[3], 10.0 / distance(path[2], path[3])), 1e-2));
    room->update(length / 100.0); // More than enough.
    CHECK(steady.position() == (Vec2{320, 150}));
    CHECK(steady.movementStatus() == MovementStatus::Completed);
}

SCHUIMM_TEST(Movement_UpdateRatesGiveTheSamePositions)
{
    for (const char* actorId : {"steady", "hero"}) { // Constant speed, and perspective speed.
        Vec2 positions[3];
        const double steps[3] = {1.0 / 60.0, 1.0 / 144.0, 2.5};
        for (int i = 0; i < 3; ++i) {
            MovementFixture fixture;
            const auto room = fixture.room("Yard");
            ActorInstance& actor = *room->actor(actorId);
            REQUIRE(room->walkTo(actor, {320, 150}).has_value());
            run(*room, 2.5, steps[i]);
            positions[i] = actor.position();
            CHECK(actor.isWalking());
        }
        CHECK(near(positions[0], positions[1], 1e-2));
        CHECK(near(positions[0], positions[2], 1e-2));
    }
}

SCHUIMM_TEST(Movement_StoppingCancelsAndSelectsIdle)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& hero = *room->actor("hero");
    REQUIRE(room->walkTo(hero, {100, 250}).has_value()); // South.
    room->update(0.5);
    hero.stopWalking();
    CHECK(hero.movementStatus() == MovementStatus::Cancelled);
    CHECK(clipName(hero) == "idle_south");
    const Vec2 stopped = hero.position();
    CHECK(near(stopped, {100, 150}));
    room->update(1.0);
    CHECK(hero.position() == stopped);
    hero.stopWalking(); // Not walking: nothing happens.
    CHECK(hero.movementStatus() == MovementStatus::Cancelled);
}

SCHUIMM_TEST(Movement_ANewRequestReplacesTheWalkFromTheCurrentPosition)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& hero = *room->actor("hero");
    const auto first = room->walkTo(hero, {300, 100});
    REQUIRE(first.has_value());
    room->update(1.0); // At (200, 100).
    const auto second = room->walkTo(hero, {200, 250});
    REQUIRE(second.has_value());
    CHECK(second->id != first->id);
    CHECK(hero.movement().request == second->id);
    CHECK(near(hero.movement().path.front(), {200, 100})); // Not the original start.
    CHECK(hero.facing() == Facing::South);
    room->update(10.0);
    CHECK(hero.position() == (Vec2{200, 250}));
}

SCHUIMM_TEST(Movement_AFailedRequestKeepsTheCurrentWalk)
{
    MovementFixture fixture;
    const auto room = fixture.room("Yard");
    ActorInstance& hero = *room->actor("hero");
    const auto walking = room->walkTo(hero, {80, 280});
    REQUIRE(walking.has_value());
    room->update(0.2);
    const MovementState before = hero.movement();
    const Vec2 position = hero.position();
    const std::string clip = clipName(hero);
    // Strict: the balcony is another walkable area; the notch is not walkable.
    const auto balcony = room->walkTo(hero, {500, 50}, DestinationPolicy::Strict);
    REQUIRE(!balcony.has_value());
    CHECK(balcony.error().code == ErrorCode::NotFound);
    CHECK(!room->walkTo(hero, {200, 100}, DestinationPolicy::Strict).has_value());
    CHECK(!room->walkTo(hero, {std::nanf(""), 0}).has_value());
    CHECK(hero.isWalking());
    CHECK(hero.movement().request == before.request);
    CHECK(hero.movement().path == before.path);
    CHECK(hero.position() == position);
    CHECK(clipName(hero) == clip);
}

SCHUIMM_TEST(Movement_NearestReachableDestinations)
{
    MovementFixture fixture;
    const auto room = fixture.room("Yard");
    ActorInstance& hero = *room->actor("hero");
    // In the notch: to its nearest side. On the balcony: not there (unreachable), but the nearest
    // point of the floor.
    const auto notch = room->walkTo(hero, {165, 100});
    REQUIRE(notch.has_value());
    CHECK(notch->requested == (Vec2{165, 100}));
    CHECK(near(notch->resolved, {160, 100}));
    CHECK(hero.movement().requested == notch->requested);
    CHECK(hero.movement().resolved == notch->resolved);
    const auto balcony = room->walkTo(hero, {500, 50});
    REQUIRE(balcony.has_value());
    CHECK(near(balcony->resolved, {400, 50}));
    room->update(100.0);
    CHECK(near(hero.position(), {400, 50}));
}

SCHUIMM_TEST(Movement_RepositioningCancelsTheWalk)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& hero = *room->actor("hero");
    REQUIRE(room->walkTo(hero, {300, 100}).has_value());
    room->update(0.5);
    REQUIRE(hero.setPosition({50, 280}).has_value());
    CHECK(hero.movementStatus() == MovementStatus::Cancelled);
    CHECK(clipName(hero) == "idle_east");
    room->update(5.0); // Stale waypoints do not pull it back.
    CHECK(hero.position() == (Vec2{50, 280}));
    // Placed outside the walkable area: allowed, but it cannot walk from there.
    REQUIRE(hero.setPosition({-50, 50}).has_value());
    const auto outside = room->walkTo(hero, {100, 100});
    REQUIRE(!outside.has_value());
    CHECK(outside.error().code == ErrorCode::NotFound);
    CHECK(outside.error().message.find("outside the walkable area") != std::string::npos);
    CHECK(hero.position() == (Vec2{-50, 50})); // Not teleported.
}

SCHUIMM_TEST(Movement_ExplicitAnimationRequestsTakeOver)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& hero = *room->actor("hero");
    REQUIRE(room->walkTo(hero, {300, 100}).has_value());
    room->update(0.3);
    REQUIRE(hero.setAnimation("idle", Facing::North).has_value());
    CHECK(hero.movementStatus() == MovementStatus::Cancelled);
    CHECK(clipName(hero) == "idle_north"); // The explicit request, not the idle selection.
    const Vec2 stopped = hero.position();
    room->update(1.0);
    CHECK(hero.position() == stopped);
    // A failed explicit request does not stop a walk.
    REQUIRE(room->walkTo(hero, {300, 200}).has_value());
    CHECK(!hero.playAnimation("dance").has_value());
    CHECK(hero.isWalking());
}

SCHUIMM_TEST(Movement_FacingAndAnimationAlongThePath)
{
    MovementFixture fixture;
    const auto room = fixture.room("Yard");
    ActorInstance& hero = *room->actor("hero");
    REQUIRE(room->walkTo(hero, {320, 100}).has_value());
    // First segment down-right: south-east, which falls back to the south clip.
    CHECK(hero.facing() == Facing::SouthEast);
    CHECK(clipName(hero) == "walk_south");
    // Walk until on the second segment (east), then the third (north-east, falls back to south).
    int guard = 0;
    while (hero.movement().nextWaypoint < 2 && guard++ < 10000) room->update(1.0 / 60.0);
    CHECK(hero.facing() == Facing::East);
    CHECK(clipName(hero) == "walk_east");
    CHECK(!hero.flipX());
    // The walk clip keeps playing: it is not restarted every update.
    const std::uint64_t ticks = hero.player().timelineFrame();
    room->update(1.0 / 60.0);
    CHECK(hero.player().timelineFrame() == (ticks + 1) % 6);
    while (hero.movement().nextWaypoint < 3 && guard++ < 10000) room->update(1.0 / 60.0);
    CHECK(hero.facing() == Facing::NorthEast);
    CHECK(clipName(hero) == "walk_south");
    room->update(100.0);
    room->settlePendingIdles();
    CHECK(hero.facing() == Facing::NorthEast);
    CHECK(clipName(hero) == "idle_south"); // Idle north-east falls back to south as well.
}

SCHUIMM_TEST(Movement_WestUsesTheMirroredEastClip)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& hero = *room->actor("hero");
    REQUIRE(room->walkTo(hero, {20, 100}).has_value());
    CHECK(hero.facing() == Facing::West);
    CHECK(clipName(hero) == "walk_east");
    CHECK(hero.flipX());
    CHECK(hero.renderState().flipX);
    room->update(10.0);
    room->settlePendingIdles();
    CHECK(clipName(hero) == "idle_east");
    CHECK(hero.flipX());
}

SCHUIMM_TEST(Movement_MissingLocomotionAnimations)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& stiff = *room->actor("stiff");
    const Vec2 position = stiff.position();
    const std::string clip = clipName(stiff);
    const auto north = room->walkTo(stiff, {200, 20});
    REQUIRE(!north.has_value());
    CHECK(north.error().code == ErrorCode::NotFound);
    CHECK(north.error().message.find("actor 'stiff': actor 'stiff' animation 'walk' has no clip for facing 'north'") !=
          std::string::npos);
    CHECK(stiff.movementStatus() == MovementStatus::Idle);
    CHECK(stiff.position() == position);
    CHECK(clipName(stiff) == clip);
    CHECK(room->walkTo(stiff, {200, 290}).has_value()); // South works.

    ActorInstance& plant = *room->actor("plant");
    CHECK(!plant.canWalk());
    const auto decorative = room->walkTo(plant, {60, 60});
    REQUIRE(!decorative.has_value());
    CHECK(decorative.error().code == ErrorCode::InvalidState);
    CHECK(decorative.error().message.find("has no movement configuration") != std::string::npos);
    CHECK(!plant.setWalkSpeed(10.0f).has_value());
}

SCHUIMM_TEST(Movement_RoomsWithoutNavigationAndForeignActors)
{
    MovementFixture fixture;
    const auto empty = fixture.room("Void");
    const auto result = empty->walkTo(*empty->actor("hero"), {10, 10});
    REQUIRE(!result.has_value());
    CHECK(result.error().code == ErrorCode::InvalidState);
    CHECK(result.error().message.find("has no walkable areas") != std::string::npos);
    const auto flat = fixture.room("Flat");
    CHECK(flat->walkTo(*empty->actor("hero"), {10, 10}).error().code == ErrorCode::InvalidArgument);
}

SCHUIMM_TEST(Movement_ActorsMoveIndependently)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& hero = *room->actor("hero");
    ActorInstance& guard = *room->actor("guard"); // The same resource, walk_speed 50.
    CHECK(guard.walkSpeed() == 50.0f);
    CHECK(hero.walkSpeed() == 100.0f);
    REQUIRE(room->walkTo(hero, {300, 100}).has_value());
    REQUIRE(room->walkTo(guard, {300, 50}).has_value());
    room->update(1.0);
    CHECK(near(hero.position(), {200, 100}));
    CHECK(near(guard.position(), {300, 200}));
    hero.stopWalking();
    CHECK(guard.isWalking());
    REQUIRE(guard.setWalkSpeed(100.0f).has_value());
    room->update(1.0);
    CHECK(near(guard.position(), {300, 100}));
    CHECK(!guard.setWalkSpeed(0.0f).has_value());
    CHECK(guard.movement().request != hero.movement().request);
}

SCHUIMM_TEST(Movement_DestroyingARoomWhileActorsWalk)
{
    MovementFixture fixture;
    auto room = fixture.room("Yard");
    REQUIRE(room->walkTo(*room->actor("hero"), {320, 100}).has_value());
    room->update(0.5);
    room.reset();
    // A fresh instance starts from the placements, not walking.
    room = fixture.room("Yard");
    CHECK(room->actor("hero")->movementStatus() == MovementStatus::Idle);
    CHECK(room->actor("hero")->position() == (Vec2{80, 100}));
}

// --- Perspective ---

SCHUIMM_TEST(Perspective_EvaluatesScaleMaps)
{
    const ScaleMap map{ScaleMap::Type::Linear, {{100, 0.5f}, {200, 1.0f}, {300, 0.75f}}};
    CHECK(evaluateScaleMap(map, 100) == 0.5f);   // Exact control points.
    CHECK(evaluateScaleMap(map, 200) == 1.0f);
    CHECK(evaluateScaleMap(map, 150) == 0.75f);  // Between.
    CHECK(evaluateScaleMap(map, 250) == 0.875f); // Decreasing.
    CHECK(evaluateScaleMap(map, -1000) == 0.5f); // Clamped, not extrapolated.
    CHECK(evaluateScaleMap(map, 1000) == 0.75f);
    CHECK(perspectiveScaleAt(nullptr, 50) == 1.0f);
}

SCHUIMM_TEST(Perspective_BaseAndPerspectiveScalesAreSeparate)
{
    MovementFixture fixture;
    const auto room = fixture.room("Yard");
    ActorInstance& hero = *room->actor("hero");
    CHECK((hero.scale() == Vec2{1.0f, 1.0f}));
    CHECK(hero.perspectiveScale() == 0.5f); // y 100: the first point.
    CHECK((hero.effectiveScale() == Vec2{0.5f, 0.5f}));
    REQUIRE(hero.setScale({0.8f, 0.8f}).has_value());
    CHECK((hero.scale() == Vec2{0.8f, 0.8f})); // Not overwritten by perspective.
    CHECK(std::fabs(hero.effectiveScale().x - 0.4f) < 1e-6f);
    REQUIRE(hero.setPosition({80, 200}).has_value());
    CHECK(hero.perspectiveScale() == 1.0f); // Derived from the new position.
    CHECK(std::fabs(hero.effectiveScale().x - 0.8f) < 1e-6f);
    // The render state uses the effective scale (frame 16 x 32).
    CHECK(hero.renderState().destination.width == 16.0f * hero.effectiveScale().x);
    // Opting out, per instance or per resource.
    hero.setPerspectiveScaling(false);
    CHECK(hero.perspectiveScale() == 1.0f);
    CHECK((hero.effectiveScale() == Vec2{0.8f, 0.8f}));
    const ActorInstance& steady = *room->actor("steady");
    CHECK(!steady.perspectiveScaling());
    CHECK(steady.effectiveScale() == steady.scale());
    // Base scale limits keep the effective scale finite and non-zero.
    CHECK(!hero.setScale({0.0001f, 0.0001f}).has_value());
    CHECK(!hero.setScale({2000.0f, 2000.0f}).has_value());
}

SCHUIMM_TEST(Perspective_ScalesTheWalkingSpeed)
{
    MovementFixture fixture;
    const auto room = fixture.room("Yard");
    ActorInstance& hero = *room->actor("hero");
    // Straight down x = 80 from y 100 to 300, where s(y) = 0.5 + (y - 100) / 200. Time:
    //   integral dy / (v s(y)) = 200 / v * ln(s(300) / s(100)) = 2 * ln 3 seconds (v = 100).
    const double expected = 2.0 * std::log(3.0);
    REQUIRE(room->walkTo(hero, {80, 300}).has_value());
    run(*room, expected - 0.01, 1.0 / 60.0);
    CHECK(hero.isWalking());
    room->update(0.02);
    CHECK(hero.movementStatus() == MovementStatus::Completed);
    CHECK(hero.position() == (Vec2{80, 300}));

    // Halfway in time, the actor is where the exact solution puts it: s grows exponentially in
    // time, s(t) = 0.5 * 3^(t / T), so y(t) = 100 + 200 (s(t) - 0.5).
    REQUIRE(hero.setPosition({80, 100}).has_value());
    REQUIRE(room->walkTo(hero, {80, 300}).has_value());
    run(*room, expected / 2.0, 1.0 / 144.0);
    const double s = 0.5 * std::sqrt(3.0);
    CHECK(std::fabs(static_cast<double>(hero.position().y) - (100.0 + 200.0 * (s - 0.5))) < 1e-2);

    // Without perspective speed the same distance takes 2 seconds.
    ActorInstance& steady = *room->actor("steady");
    REQUIRE(steady.setPosition({80, 100}).has_value());
    REQUIRE(room->walkTo(steady, {80, 300}).has_value());
    run(*room, 1.99, 1.0 / 60.0);
    CHECK(steady.isWalking());
    room->update(0.02);
    CHECK(steady.movementStatus() == MovementStatus::Completed);
}

SCHUIMM_TEST(Perspective_CrossesScaleMapIntervalsConsistently)
{
    // From the clamped region above y 100 into the linear region and back up: several pieces
    // per segment, any update rate.
    Vec2 positions[2];
    const double steps[2] = {1.0 / 30.0, 0.7};
    for (int i = 0; i < 2; ++i) {
        MovementFixture fixture;
        const auto room = fixture.room("Yard");
        ActorInstance& hero = *room->actor("hero");
        REQUIRE(hero.setPosition({60, 20}).has_value());
        REQUIRE(room->walkTo(hero, {120, 280}).has_value());
        run(*room, 2.1, steps[i]);
        positions[i] = hero.position();
    }
    CHECK(near(positions[0], positions[1], 1e-2));
}

// --- Texture scale maps ---

namespace {

// A grey map of the given values (row order).
std::shared_ptr<const EnvironmentMap> greyMap(int width, int height, std::vector<std::uint8_t> values)
{
    auto map = EnvironmentMap::create({width, height}, EnvironmentMap::Channels::Grey, std::move(values));
    REQUIRE(map.has_value());
    return std::make_shared<const EnvironmentMap>(std::move(*map));
}

// A grey PNG of the given values (row order).
std::vector<std::byte> greyPng(std::uint32_t width, std::uint32_t height, const std::vector<std::uint8_t>& values)
{
    std::vector<std::uint8_t> rgba;
    for (const std::uint8_t value : values) rgba.insert(rgba.end(), {value, value, value, 0xff});
    return test::rgbaPng(width, height, rgba);
}

bool close(double a, double b, double tolerance = 1e-6)
{
    const bool ok = std::fabs(a - b) <= tolerance;
    if (!ok) std::fprintf(stderr, "    %.9g is not close to %.9g\n", a, b);
    return ok;
}

// An independent high-precision walk along `path` at `speed` x perspective scale: the time to
// reach each of many closely spaced points (trapezoid rule on 1 / (v s) in steps of at most
// 0.002 pixels), inverted by interpolation.
class ReferenceWalk {
public:
    ReferenceWalk(const Perspective& perspective, const std::vector<Vec2>& path, double speed)
    {
        const auto inverse = [&](double x, double y) { return 1.0 / (speed * perspective.exactScale(x, y)); };
        xs_.push_back(static_cast<double>(path.front().x));
        ys_.push_back(static_cast<double>(path.front().y));
        times_.push_back(0.0);
        for (std::size_t i = 1; i < path.size(); ++i) {
            const double ax = static_cast<double>(path[i - 1].x);
            const double ay = static_cast<double>(path[i - 1].y);
            const double dx = static_cast<double>(path[i].x) - ax;
            const double dy = static_cast<double>(path[i].y) - ay;
            const double length = std::hypot(dx, dy);
            const auto steps = std::max(1, static_cast<int>(std::ceil(length / 0.002)));
            for (int k = 1; k <= steps; ++k) {
                const double f = static_cast<double>(k) / steps;
                const double x = ax + dx * f;
                const double y = ay + dy * f;
                const double h = length / steps;
                times_.push_back(times_.back() + 0.5 * h * (inverse(xs_.back(), ys_.back()) + inverse(x, y)));
                xs_.push_back(x);
                ys_.push_back(y);
            }
        }
    }

    [[nodiscard]] double duration() const { return times_.back(); }

    [[nodiscard]] Vec2 at(double time) const
    {
        if (time >= times_.back()) return {static_cast<float>(xs_.back()), static_cast<float>(ys_.back())};
        const auto next = static_cast<std::size_t>(std::upper_bound(times_.begin(), times_.end(), time) - times_.begin());
        const std::size_t i = next - 1;
        const double f = (time - times_[i]) / (times_[next] - times_[i]);
        return {static_cast<float>(xs_[i] + (xs_[next] - xs_[i]) * f), static_cast<float>(ys_[i] + (ys_[next] - ys_[i]) * f)};
    }

private:
    std::vector<double> xs_;
    std::vector<double> ys_;
    std::vector<double> times_;
};

// Walks `path` with updates of the given (repeating) lengths, checking every update against the
// reference, and the arrival: exactly at the end, in the update where the reference arrives.
void checkWalk(const Perspective& perspective, const std::vector<Vec2>& path, const std::vector<double>& steps)
{
    constexpr double speed = 120.0;
    const ReferenceWalk reference(perspective, path, speed);
    MovementController controller;
    controller.start(allocateMovementRequest(), path.back(), path.back(), path);
    double time = 0.0;
    for (std::size_t i = 0; controller.isMoving(); ++i) {
        REQUIRE(i < 100000);
        const double step = steps[i % steps.size()];
        const auto moved = controller.advance(step, speed, &perspective);
        time += step;
        if (moved.arrived) {
            CHECK(moved.position == path.back());
            CHECK(time - step <= reference.duration() + 1e-6);
            CHECK(time >= reference.duration() - 1e-6);
        } else {
            CHECK(near(moved.position, reference.at(time)));
        }
    }
}

const std::vector<std::vector<double>> updateRates = {
    {1.0 / 240.0}, {1.0 / 30.0}, {1.0 / 7.0}, {0.013, 0.051, 0.0021, 0.2, 0.033, 1e-5}};

} // namespace

SCHUIMM_TEST(TextureScaleMap_Evaluates)
{
    const Extent2D room{400, 300};
    // Black gives the minimum, white the maximum, grey between.
    for (const auto& [value, expected] : {std::pair{0, 0.5}, std::pair{255, 2.0}, std::pair{51, 0.8}}) {
        const auto perspective = Perspective::texture(greyMap(1, 1, {static_cast<std::uint8_t>(value)}), room, 0.5f, 2.0f);
        CHECK(perspective.kind() == Perspective::Kind::Texture);
        CHECK(close(perspective.exactScale(123, 45), expected, 1e-12));
        CHECK(perspective.scale({-50, 900}) == static_cast<float>(expected)); // Beyond the room: clamped.
    }
    // Equal bounds: constant whatever the image.
    const auto constant = Perspective::texture(greyMap(2, 1, {0, 255}), room, 0.75f, 0.75f);
    CHECK(constant.scale({0, 0}) == 0.75f);
    CHECK(constant.scale({399, 0}) == 0.75f);
    // X only (4 x 1): texel centres at x = 50, 150, 250, 350, bilinear between, clamped outside.
    const auto across = Perspective::texture(greyMap(4, 1, {0, 255, 0, 51}), room, 1.0f, 2.0f);
    CHECK(close(across.exactScale(50, 10), 1.0, 1e-12));
    CHECK(close(across.exactScale(150, 290), 2.0, 1e-12)); // y does not matter.
    CHECK(close(across.exactScale(100, 150), 1.5, 1e-12));
    CHECK(close(across.exactScale(10, 150), 1.0, 1e-12));
    CHECK(close(across.exactScale(390, 150), 1.2, 1e-12));
    // Y only (1 x 3).
    const auto down = Perspective::texture(greyMap(1, 3, {0, 255, 255}), room, 0.5f, 1.5f);
    CHECK(close(down.exactScale(0, 50), 0.5, 1e-12));
    CHECK(close(down.exactScale(399, 100), 1.0, 1e-12));
    CHECK(close(down.exactScale(200, 299), 1.5, 1e-12));
    // Both axes (2 x 2): bilinear in the middle, the mean of the corners.
    const auto both = Perspective::texture(greyMap(2, 2, {0, 51, 102, 255}), room, 0.0f + 1.0f, 2.0f);
    CHECK(close(both.exactScale(200, 150), 1.0 + (0.0 + 0.2 + 0.4 + 1.0) / 4.0, 1e-12));
    CHECK(close(both.exactScale(100, 75), 1.0, 1e-12));
    CHECK(close(both.exactScale(300, 225), 2.0, 1e-12));
    // Non-finite positions sample the first texel; no map gives 1.
    CHECK(close(both.exactScale(std::nan(""), std::nan("")), 1.0, 1e-12));
    CHECK(Perspective{}.scale({5, 5}) == 1.0f);
    CHECK(!Perspective{}.active());
    // A linear perspective is evaluateScaleMap.
    const ScaleMap linear{ScaleMap::Type::Linear, {{100, 0.5f}, {200, 1.0f}}};
    CHECK(Perspective::linear(linear).scale({999, 150}) == evaluateScaleMap(linear, 150));
}

SCHUIMM_TEST(TextureScaleMap_WalkingMatchesAReferenceAtAnyUpdateRate)
{
    const Extent2D room{400, 300};
    const auto perspective = Perspective::texture(
        greyMap(5, 4, {0, 40, 200, 255, 90, 30, 255, 10, 120, 60, 180, 0, 70, 220, 5, 140, 255, 100, 20, 160}), room, 0.4f, 1.6f);
    const std::vector<std::vector<Vec2>> paths = {
        {{10, 150}, {390, 150}},                                         // Horizontal.
        {{200, 5}, {200, 295}},                                          // Vertical.
        {{5, 5}, {395, 295}},                                            // Diagonal.
        {{30, 40}, {350, 60}, {350, 260}, {60, 200}, {60.5f, 200.25f}}, // Several segments, the last tiny.
        {{-80, -50}, {480, 350}},                                        // Starting and ending outside the room.
        {{90, 90}, {90, 90}, {150, 90}},                                 // A degenerate segment.
    };
    for (const auto& path : paths) {
        for (const auto& steps : updateRates) checkWalk(perspective, path, steps);
    }
}

SCHUIMM_TEST(TextureScaleMap_StrongGradients)
{
    // Black next to white with a range of 1000: within one texel the speed changes a thousandfold.
    const Extent2D room{400, 300};
    const auto steep = Perspective::texture(greyMap(2, 2, {0, 255, 255, 0}), room, 0.01f, 10.0f);
    for (const auto& steps : updateRates) {
        checkWalk(steep, {{5, 150}, {395, 150}}, steps);
        checkWalk(steep, {{395, 5}, {5, 295}}, steps);
    }
    // A fine map (many texel lines per segment).
    std::vector<std::uint8_t> noise;
    for (int i = 0; i < 64 * 48; ++i) noise.push_back(static_cast<std::uint8_t>((i * 37 + (i / 64) * 101) % 256));
    const auto fine = Perspective::texture(greyMap(64, 48, std::move(noise)), room, 0.5f, 2.0f);
    for (const auto& steps : updateRates) checkWalk(fine, {{3, 7}, {397, 291}, {13, 280}}, steps);
}

SCHUIMM_TEST(TextureScaleMap_ZeroTimeAndLeftoverTime)
{
    const auto perspective = Perspective::texture(greyMap(2, 1, {0, 255}), {400, 300}, 0.5f, 1.5f);
    MovementController controller;
    controller.start(allocateMovementRequest(), {300, 100}, {300, 100}, {{100, 100}, {200, 100}, {300, 100}});
    CHECK(controller.advance(0.0, 100.0, &perspective).position == (Vec2{100, 100}));
    CHECK(controller.advance(-1.0, 100.0, &perspective).position == (Vec2{100, 100}));
    // One long update crosses the waypoint and carries the leftover time; then arrives exactly.
    const ReferenceWalk reference(perspective, {{100, 100}, {200, 100}, {300, 100}}, 100.0);
    const auto first = controller.advance(reference.duration() * 0.75, 100.0, &perspective);
    CHECK(first.segmentChanged);
    CHECK(near(first.position, reference.at(reference.duration() * 0.75)));
    const auto last = controller.advance(10.0, 100.0, &perspective);
    CHECK(last.arrived);
    CHECK(last.position == (Vec2{300, 100}));
}

// --- Texture maps across the full scale range (0.001 to 1000) ---

namespace {

// An independent high-precision reference for the full scale range: the time to walk each of
// 512 equal parts of every segment by adaptive Simpson in double (a relative tolerance of
// 1e-15, refined wherever the scale changes quickly), and the distance at a time by bisection on
// the same integral. It knows nothing of texel lines or closed forms.
class PreciseWalk {
public:
    PreciseWalk(const Perspective& perspective, const std::vector<Vec2>& path, double speed)
        : perspective_(perspective), path_(path), speed_(speed)
    {
        times_.push_back(0.0);
        for (std::size_t i = 1; i < path.size(); ++i) {
            const double length = segmentLength(i);
            starts_.push_back(times_.size() - 1);
            for (int k = 0; k < parts; ++k) {
                const double l0 = length * k / parts;
                const double l1 = length * (k + 1) / parts;
                times_.push_back(times_.back() + integral(i, l0, l1));
            }
        }
    }

    [[nodiscard]] double duration() const { return times_.back(); }

    // The distance walked along the whole path at `time` (the path's length after arriving).
    [[nodiscard]] double distanceAt(double time) const
    {
        double before = 0.0;
        for (std::size_t i = 1; i < path_.size(); ++i) {
            const double length = segmentLength(i);
            const std::size_t first = starts_[i - 1];
            if (time >= times_[first + parts]) {
                before += length;
                continue;
            }
            std::size_t k = 0;
            while (time >= times_[first + k + 1]) ++k;
            double low = length * k / parts;
            double high = length * (k + 1) / parts;
            double left = time - times_[first + k]; // Still to walk from `low`.
            for (int round = 0; round < 56 && high - low > 1e-12 * length; ++round) {
                const double middle = 0.5 * (low + high);
                const double half = integral(i, low, middle);
                if (half < left) {
                    left -= half;
                    low = middle;
                } else {
                    high = middle;
                }
            }
            return before + 0.5 * (low + high);
        }
        return before;
    }

private:
    static constexpr int parts = 512;

    double segmentLength(std::size_t i) const
    {
        const double dx = static_cast<double>(path_[i].x) - static_cast<double>(path_[i - 1].x);
        const double dy = static_cast<double>(path_[i].y) - static_cast<double>(path_[i - 1].y);
        return std::sqrt(dx * dx + dy * dy);
    }

    double inverse(std::size_t i, double l) const
    {
        const double length = segmentLength(i);
        const double f = length > 0.0 ? l / length : 0.0;
        const double x = static_cast<double>(path_[i - 1].x) + (static_cast<double>(path_[i].x) - static_cast<double>(path_[i - 1].x)) * f;
        const double y = static_cast<double>(path_[i - 1].y) + (static_cast<double>(path_[i].y) - static_cast<double>(path_[i - 1].y)) * f;
        return 1.0 / (speed_ * perspective_.exactScale(x, y));
    }

    double simpson(std::size_t i, double a, double b, double fa, double fm, double fb, double whole,
                        int depth) const
    {
        const double m = 0.5 * (a + b);
        const double lm = inverse(i, 0.5 * (a + m));
        const double rm = inverse(i, 0.5 * (m + b));
        const double left = (m - a) / 6.0 * (fa + 4.0 * lm + fm);
        const double right = (b - m) / 6.0 * (fm + 4.0 * rm + fb);
        if (depth >= 40 || b - a <= 1e-10 * segmentLength(i) || std::fabs(left + right - whole) <= 1e-14 * (left + right)) {
            return left + right + (left + right - whole) / 15.0;
        }
        return simpson(i, a, m, fa, lm, fm, left, depth + 1) + simpson(i, m, b, fm, rm, fb, right, depth + 1);
    }

    double integral(std::size_t i, double a, double b) const
    {
        if (!(b > a)) return 0.0;
        const double fa = inverse(i, a);
        const double fb = inverse(i, b);
        const double fm = inverse(i, 0.5 * (a + b));
        return simpson(i, a, b, fa, fm, fb, (b - a) / 6.0 * (fa + 4.0 * fm + fb), 0);
    }

    const Perspective& perspective_;
    std::vector<Vec2> path_;
    double speed_;
    std::vector<double> times_;
    std::vector<std::size_t> starts_;
};

// The distance a controller has walked along its path (from its state, in double).
double walkedDistance(const MovementController& controller)
{
    const MovementState& state = controller.state();
    if (state.status == MovementStatus::Completed) {
        double total = 0.0;
        for (std::size_t i = 1; i < state.path.size(); ++i) total += distance(state.path[i - 1], state.path[i]);
        return total;
    }
    double total = state.travelled;
    for (std::size_t i = 1; i < state.nextWaypoint; ++i) total += distance(state.path[i - 1], state.path[i]);
    return total;
}

// Walks `path` with updates of the given (repeating) lengths, checking the distance after every
// update against the precise reference (relative 1e-9 of the path's length) and the arrival: in
// the update where the reference arrives, never before (relative 1e-9 of the duration).
void checkPreciseWalk(const Perspective& perspective, const std::vector<Vec2>& path, const PreciseWalk& reference,
                      const std::vector<double>& steps, double speed)
{
    double length = 0.0;
    for (std::size_t i = 1; i < path.size(); ++i) length += distance(path[i - 1], path[i]);
    MovementController controller;
    controller.start(allocateMovementRequest(), path.back(), path.back(), path);
    double time = 0.0;
    double average = 0.0;
    for (const double step : steps) average += step / static_cast<double>(steps.size());
    const auto stride = std::max<std::size_t>(1, static_cast<std::size_t>(reference.duration() / average / 12.0));
    for (std::size_t i = 0; controller.isMoving(); ++i) {
        REQUIRE(i < 2000000);
        const double step = steps[i % steps.size()];
        const auto moved = controller.advance(step, speed, &perspective);
        time += step;
        if (moved.arrived) {
            CHECK(moved.position == path.back());
            CHECK(time >= reference.duration() * (1.0 - 1e-9));
            CHECK(time - step <= reference.duration() * (1.0 + 1e-9));
        } else {
            CHECK(time < reference.duration() * (1.0 + 1e-9));
            if (i % stride != 0) continue; // The reference is slow: about 12 checks per walk.
            const double expected = reference.distanceAt(time);
            if (std::fabs(walkedDistance(controller) - expected) > 1e-9 * length) {
                std::fprintf(stderr, "    at %.12g s: walked %.12g, reference %.12g\n", time, walkedDistance(controller), expected);
            }
            CHECK(std::fabs(walkedDistance(controller) - expected) <= 1e-9 * length);
        }
    }
}

constexpr auto fullMin = static_cast<float>(minScaleMapScale);
constexpr auto fullMax = static_cast<float>(maxScaleMapScale);

// The 2 x 1 map from black to white over the full range: linear in x between the texel centres
// (x = 100 and 300 in a 400-wide room), clamped outside them.
struct FullRangeRamp {
    double low = static_cast<double>(static_cast<float>(minScaleMapScale)); // As Perspective holds it.
    double high = static_cast<double>(static_cast<float>(maxScaleMapScale));
    double k = (high - low) / 200.0; // Scale per pixel from x = 100.
    double speed = 100.0;

    // From x = 100 (scale `low`) to x = 300: time to reach x, and x reached at a time.
    [[nodiscard]] double timeTo(double x) const { return std::log1p(k * (x - 100.0) / low) / (speed * k); }
    [[nodiscard]] double xAt(double time) const { return 100.0 + low * std::expm1(speed * k * time) / k; }
};

} // namespace

SCHUIMM_TEST(TextureScaleMap_TheFullScaleRangeIsWalkedExactly)
{
    // The review's case: from black (0.001) to white (1000) in one texel, 200 pixels.
    static_assert(minScaleMapScale == 0.001 && maxScaleMapScale == 1000.0, "the full scale range");
    const auto ramp = Perspective::texture(greyMap(2, 1, {0, 255}), {400, 300}, fullMin, fullMax);
    const FullRangeRamp exact;
    const double duration = exact.timeTo(300.0);
    CHECK(close(duration, 0.027631, 1e-6));
    // 0.022 s in 1, 2, 10, 100 or 1000 updates: the same place, short of the end.
    for (const int updates : {1, 2, 10, 100, 1000}) {
        MovementController controller;
        controller.start(allocateMovementRequest(), {300, 100}, {300, 100}, {{100, 100}, {300, 100}});
        for (int i = 0; i < updates; ++i) controller.advance(0.022 / updates, exact.speed, &ramp);
        CHECK(controller.isMoving());
        CHECK(close(controller.state().travelled + 100.0, exact.xAt(0.022), 1e-9));
        CHECK(close(controller.state().travelled + 100.0, 111.975, 1e-3));
    }
    // The arrival time: not a nanosecond early, and exactly at the end once the time is there.
    for (const int updates : {1, 3, 1000}) {
        MovementController early;
        early.start(allocateMovementRequest(), {300, 100}, {300, 100}, {{100, 100}, {300, 100}});
        for (int i = 0; i < updates; ++i) early.advance(duration * (1.0 - 1e-9) / updates, exact.speed, &ramp);
        CHECK(early.isMoving());
        MovementController on;
        on.start(allocateMovementRequest(), {300, 100}, {300, 100}, {{100, 100}, {300, 100}});
        for (int i = 0; i < updates; ++i) on.advance(duration * (1.0 + 1e-9) / updates, exact.speed, &ramp);
        CHECK(on.state().status == MovementStatus::Completed);
        CHECK(on.position() == (Vec2{300, 100}));
    }
    // Decreasing (white to black): the same times backwards.
    MovementController back;
    back.start(allocateMovementRequest(), {100, 100}, {100, 100}, {{300, 100}, {100, 100}});
    back.advance(duration - exact.timeTo(250.0), exact.speed, &ramp);
    CHECK(close(back.state().travelled, 50.0, 1e-9));
    back.advance(exact.timeTo(250.0) * (1.0 - 1e-9), exact.speed, &ramp);
    CHECK(back.isMoving());
    back.advance(exact.timeTo(250.0) * 2e-9, exact.speed, &ramp);
    CHECK(back.position() == (Vec2{100, 100}));
    // Increasing and decreasing at any update rate, against the analytic times.
    const std::vector<std::vector<double>> rates = {{1.0 / 240.0}, {1e-4}, {0.0031, 0.011, 1e-5, 0.0007}};
    for (const auto& path : {std::vector<Vec2>{{100, 100}, {300, 100}}, std::vector<Vec2>{{300, 100}, {100, 100}}}) {
        const PreciseWalk reference(ramp, path, exact.speed);
        CHECK(close(reference.duration(), duration, 1e-12));
        for (const auto& steps : rates) checkPreciseWalk(ramp, path, reference, steps, exact.speed);
    }
}

SCHUIMM_TEST(TextureScaleMap_BilinearFieldsMatchAPreciseReference)
{
    const Extent2D room{400, 300};
    const std::vector<std::vector<double>> rates = {{1.0 / 60.0}, {0.0031, 0.011, 1e-5, 0.0007, 0.05}};
    // A genuinely bilinear field (opposite corners black and white) over the full range: diagonal
    // walks see a quadratic scale.
    const auto saddle = Perspective::texture(greyMap(2, 2, {0, 255, 255, 0}), room, fullMin, fullMax);
    for (const auto& path : {std::vector<Vec2>{{100, 75}, {300, 225}}, std::vector<Vec2>{{290, 80}, {110, 220}},
                             std::vector<Vec2>{{120, 210}, {280, 90}, {130, 100}, {270, 200}}, // Several segments.
                             std::vector<Vec2>{{-50, -40}, {450, 340}}}) {                    // Through the clamped edges.
        const PreciseWalk reference(saddle, path, 100.0);
        for (const auto& steps : rates) checkPreciseWalk(saddle, path, reference, steps, 100.0);
    }
    // Extreme gradients around texel lines: black and white alternate (texel centres at x = 50,
    // 150, 250, 350); walks that start just before a line, stop just after one, and cross several.
    const auto stripes = Perspective::texture(greyMap(4, 1, {0, 255, 0, 255}), room, fullMin, fullMax);
    for (const auto& path : {std::vector<Vec2>{{149.999f, 100}, {150.001f, 100}}, std::vector<Vec2>{{140, 100}, {160, 120}},
                             std::vector<Vec2>{{60, 100}, {340, 140}}, std::vector<Vec2>{{350.5f, 100}, {49.5f, 100}}}) {
        const PreciseWalk reference(stripes, path, 100.0);
        for (const auto& steps : rates) checkPreciseWalk(stripes, path, reference, steps, 100.0);
    }
    // A constant texture map: distance is speed times scale times time.
    const auto grey = Perspective::texture(greyMap(3, 2, {128, 128, 128, 128, 128, 128}), room, fullMin, fullMax);
    const double scale = grey.exactScale(200, 150);
    MovementController steady;
    steady.start(allocateMovementRequest(), {350, 250}, {350, 250}, {{50, 50}, {350, 250}});
    steady.advance(0.001, 100.0, &grey);
    CHECK(close(steady.state().travelled, 100.0 * scale * 0.001, 1e-9));
}

SCHUIMM_TEST(TextureScaleMap_OneUpdateOrManyAgree)
{
    // One big update against a thousand small ones, through several segments of a bilinear field
    // and a strong 5 x 4 map: the leftover time carries across the waypoints either way.
    const Extent2D room{400, 300};
    const auto saddle = Perspective::texture(greyMap(2, 2, {0, 255, 255, 0}), room, fullMin, fullMax);
    const auto noisy = Perspective::texture(
        greyMap(5, 4, {0, 40, 200, 255, 90, 30, 255, 10, 120, 60, 180, 0, 70, 220, 5, 140, 255, 100, 20, 160}), room,
        fullMin, fullMax);
    const std::vector<Vec2> path = {{120, 210}, {280, 90}, {130, 100}, {270, 200}, {200, 60}};
    for (const Perspective* perspective : {&saddle, &noisy}) {
        const PreciseWalk reference(*perspective, path, 100.0);
        for (const double fraction : {0.1, 0.5, 0.9, 0.999}) {
            const double time = reference.duration() * fraction;
            MovementController once;
            MovementController often;
            once.start(allocateMovementRequest(), path.back(), path.back(), path);
            often.start(allocateMovementRequest(), path.back(), path.back(), path);
            once.advance(time, 100.0, perspective);
            for (int i = 0; i < 1000; ++i) often.advance(time / 1000.0, 100.0, perspective);
            CHECK(once.state().nextWaypoint == often.state().nextWaypoint);
            CHECK(std::fabs(walkedDistance(once) - walkedDistance(often)) <= 1e-6);
            CHECK(std::fabs(walkedDistance(once) - reference.distanceAt(time)) <= 1e-6);
        }
    }
}

namespace {

constexpr std::string_view slopeRoom = R"({ "version": 1, "id": "slope", "size": { "width": 400, "height": 300 },
  "scale_map": { "type": "texture", "image": "Rooms/slope.png", "min_scale": 0.5, "max_scale": 1.5 },
  "navigation": { "walkable_areas": [ { "id": "floor", "points": [[0, 0], [400, 0], [400, 300], [0, 300]] } ] },
  "actors": [ { "id": "hero", "actor": "Actors/walker.actor.json", "position": [100, 75] },
              { "id": "steady", "actor": "Actors/steady.actor.json", "position": [100, 225] } ] })";

} // namespace

SCHUIMM_TEST(TextureScaleMap_ScalesActorsInRooms)
{
    MovementFixture fixture;
    // 2 x 2: texel centres at x 100, 300 and y 75, 225.
    fixture.write("Rooms/slope.png", greyPng(2, 2, {0, 255, 51, 102}));
    fixture.write("Rooms/Slope.room.json", bytesOf(slopeRoom));
    const auto room = fixture.room("Slope");
    REQUIRE(room->perspective().kind() == Perspective::Kind::Texture);
    ActorInstance& hero = *room->actor("hero");
    CHECK(hero.perspectiveScale() == 0.5f);
    REQUIRE(hero.setPosition({300, 75}).has_value()); // The scale follows x as well as y.
    CHECK(hero.perspectiveScale() == 1.5f);
    REQUIRE(hero.setScale({2.0f, 2.0f}).has_value());
    CHECK((hero.effectiveScale() == Vec2{3.0f, 3.0f}));
    REQUIRE(hero.setScale({1.0f, 1.0f}).has_value());
    // Walking: the speed follows the map (base scale has no effect), matching the reference.
    REQUIRE(hero.setPosition({20, 40}).has_value());
    REQUIRE(room->walkTo(hero, {380, 260}).has_value());
    const ReferenceWalk reference(room->perspective(), {{20, 40}, {380, 260}}, 100.0);
    run(*room, reference.duration() * 0.5, 1.0 / 60.0);
    CHECK(near(hero.position(), reference.at(reference.duration() * 0.5)));
    // Changing the walk speed mid-walk: the rest goes at the new speed.
    REQUIRE(hero.setWalkSpeed(200.0f).has_value());
    const ReferenceWalk rest(room->perspective(), {hero.position(), {380, 260}}, 200.0);
    run(*room, rest.duration() - 0.01, 1.0 / 60.0);
    CHECK(hero.isWalking());
    room->update(0.02);
    CHECK(hero.position() == (Vec2{380, 260}));
    // Without perspective speed: length / speed, whatever the map.
    ActorInstance& steady = *room->actor("steady");
    CHECK(steady.perspectiveScale() == 1.0f);
    REQUIRE(room->walkTo(steady, {300, 225}).has_value());
    run(*room, 1.99, 1.0 / 60.0);
    CHECK(steady.isWalking());
    room->update(0.02);
    CHECK(steady.movementStatus() == MovementStatus::Completed);
}

SCHUIMM_TEST(TextureScaleMap_RejectsColourAndMissingImages)
{
    MovementFixture fixture;
    fixture.write("Rooms/Slope.room.json", bytesOf(slopeRoom));
    auto missing = fixture.library->load(AssetPath::parse("Rooms/Slope.room.json").value());
    REQUIRE(!missing.has_value());
    CHECK(missing.error().message.contains("scale_map.image"));
    fixture.write("Rooms/slope.png", test::rgbaPng(2, 1, {10, 10, 10, 255, 10, 20, 10, 255}));
    auto coloured = fixture.library->load(AssetPath::parse("Rooms/Slope.room.json").value());
    REQUIRE(!coloured.has_value());
    if (!coloured.has_value()) std::fprintf(stderr, "%s\n", coloured.error().message.c_str());
    CHECK(coloured.error().message.contains(
        "scale_map.image: 'Rooms/slope.png': a scale map must be greyscale, but pixel (1, 0) has colour (10, 20, 10)"));
}

// --- Room drawing ---

namespace {

constexpr std::string_view sceneRoom = R"({ "version": 1, "id": "scene", "size": { "width": 400, "height": 300 },
  "scale_map": { "type": "linear", "points": [ { "y": 0, "scale": 0.5 }, { "y": 300, "scale": 2.0 } ] },
  "layers": [ { "id": "back", "sprite": "Rooms/back.png", "position": [0, 0] },
              { "id": "pillar", "sprite": "Rooms/pillar.png", "position": [100, 150], "pivot": [10, 60] },
             { "id": "rug", "sprite": "Rooms/rug.png", "position": [200, 200] } ],
  "objects": [ { "id": "chest", "sprite": "Rooms/chest.png", "position": [300, 150], "pivot": [12, 20] },
               { "id": "hotspot", "position": [50, 50] } ],
  "navigation": { "walkable_areas": [ { "id": "floor", "points": [[0, 100], [400, 100], [400, 300], [0, 300]] } ] },
  "actors": [ { "id": "hero", "actor": "Actors/walker.actor.json", "position": [150, 150] },
              { "id": "far", "actor": "Actors/walker.actor.json", "position": [150, 120] },
              { "id": "near", "actor": "Actors/walker.actor.json", "position": [150, 250] } ] })";

std::unique_ptr<RoomInstance> sceneRoomInstance(MovementFixture& fixture)
{
    fixture.write("Rooms/back.png", test::opaquePng(400, 300));
    fixture.write("Rooms/pillar.png", test::opaquePng(20, 60));
    fixture.write("Rooms/rug.png", test::opaquePng(50, 10));
    fixture.write("Rooms/chest.png", test::opaquePng(24, 20));
    fixture.write("Rooms/Scene.room.json", bytesOf(sceneRoom));
    return fixture.room("Scene");
}

} // namespace

SCHUIMM_TEST(RoomDrawing_LayersObjectsAndActorsInOneOrder)
{
    MovementFixture fixture;
    const auto room = sceneRoomInstance(fixture);
    const RoomDrawList list = room->drawList();
    // Depths: back 0 (layer), far 120, pillar 150 (layer), chest 150 (object), hero 150 (actor),
    // rug 200 (layer), near 250. At equal depth: layers, then objects, then actors.
    REQUIRE(list.items.size() == 7);
    const RoomDrawKind expected[] = {RoomDrawKind::Layer, RoomDrawKind::Actor, RoomDrawKind::Layer, RoomDrawKind::Object,
                                     RoomDrawKind::Actor, RoomDrawKind::Layer, RoomDrawKind::Actor};
    for (std::size_t i = 0; i < 7; ++i) CHECK(list.items[i].kind == expected[i]);
    CHECK_EQ(list.items[0].index, std::size_t{0}); // back
    CHECK(list.items[0].sprite->destination == (RectF{0, 0, 400, 300}));
    CHECK_EQ(list.items[1].index, std::size_t{1}); // far
    CHECK_EQ(list.items[4].index, std::size_t{0}); // hero
    CHECK_EQ(list.items[6].index, std::size_t{2}); // near
    // Pivots: the pillar and the chest stand on their positions; the rug's default pivot is its corner.
    CHECK(list.items[2].sprite->destination == (RectF{90, 90, 20, 60}));
    CHECK(list.items[3].sprite->destination == (RectF{288, 130, 24, 20}));
    CHECK(list.items[5].sprite->destination == (RectF{200, 200, 50, 10}));
    // Actors at their effective scale around their feet: s(150) = 1.25, s(250) = 1.75.
    const RectF hero = list.items[4].sprite->destination;
    CHECK(std::fabs(hero.width - 16.0f * 1.25f) < 1e-4f);
    CHECK(std::fabs(hero.x + 8.0f * 1.25f - 150.0f) < 1e-4f);
    CHECK(std::fabs(hero.y + hero.height - 150.0f) < 1e-4f);
    CHECK(std::fabs(list.items[6].sprite->destination.height - 32.0f * 1.75f) < 1e-4f);
}

namespace {

// A railing (artwork y 50..150) whose diagonal depth line runs from (0, 100) to (200, 200), two actors at y 150 either
// side of x 100, a chest with a negative depth and an actor placed with an explicit depth.
constexpr std::string_view depthRoom = R"({ "version": 1, "id": "depth", "size": { "width": 400, "height": 300 },
  "layers": [ { "id": "railing", "sprite": "Rooms/railing.png", "position": [0, 100], "pivot": [0, 50], "blocks_picking": true,
                "depth_line": [[0, 0], [200, 100]] } ],
  "objects": [ { "id": "chest", "sprite": "Rooms/chest.png", "position": [300, 280], "pivot": [12, 20], "depth": -5 } ],
  "actors": [ { "id": "left", "actor": "Actors/walker.actor.json", "position": [50, 150] },
              { "id": "right", "actor": "Actors/walker.actor.json", "position": [150, 150] },
              { "id": "high", "actor": "Actors/walker.actor.json", "position": [350, 20], "depth": 500 } ] })";

std::vector<std::string> drawnNames(const RoomInstance& room)
{
    std::vector<std::string> names;
    for (const RoomDrawItem& item : room.drawList().items) {
        if (item.kind == RoomDrawKind::Layer) names.push_back(room.layers()[item.index].id());
        else if (item.kind == RoomDrawKind::Object) names.push_back(room.objects()[item.index].id());
        else names.push_back(room.actors()[item.index].id());
    }
    return names;
}

} // namespace

SCHUIMM_TEST(RoomDepth_LinesScalarDepthsAndPickingShareOneOrder)
{
    MovementFixture fixture;
    fixture.write("Rooms/railing.png", test::opaquePng(200, 100));
    fixture.write("Rooms/chest.png", test::opaquePng(24, 20));
    fixture.write("Rooms/Depth.room.json", bytesOf(depthRoom));
    const auto room = fixture.room("Depth");
    // The chest (depth -5) first although it stands lowest; "high" (depth 500) last although it
    // stands highest. The railing's boundary is 125 at x 50 (left is in front) and 175 at x 150
    // (right is behind).
    CHECK(drawnNames(*room) == (std::vector<std::string>{"chest", "right", "railing", "left", "high"}));
    CHECK(room->layer("railing")->depth() == 100.0f);
    CHECK(room->object("chest")->depth() == -5.0f);
    CHECK(room->actor("high")->depth() == 500.0f);
    CHECK(room->actor("left")->depth() == 150.0f);

    // Picking walks the same order: the blocking railing hides "right", not "left".
    CHECK(room->entityAt({150, 140}).asObject().isNull());
    CHECK(room->entityAt({50, 140}).asObject() == room->actor("left")->handle());
    room->layer("railing")->setBlocksPicking(false);
    CHECK(room->entityAt({150, 140}).asObject() == room->actor("right")->handle());
    room->layer("railing")->setBlocksPicking(true);

    // Moved down and right, its artwork no longer overlaps the actors: the baseline decides.
    SceneryLayer& railing = *room->layer("railing");
    REQUIRE(railing.setPosition({100, 200}).has_value());
    CHECK(railing.depth() == 200.0f);
    CHECK(drawnNames(*room) == (std::vector<std::string>{"chest", "left", "right", "railing", "high"}));
    REQUIRE(railing.setPosition({0, 100}).has_value());
    // A new reference depth shifts the whole boundary and keeps the line.
    REQUIRE(railing.setDepth(20).has_value());
    CHECK(railing.depth() == 20.0f);
    CHECK(drawnNames(*room) == (std::vector<std::string>{"chest", "railing", "left", "right", "high"}));
    REQUIRE(railing.setPosition({0, 180}).has_value()); // Moving keeps the offset: reference 100.
    CHECK(railing.depth() == 100.0f);
    CHECK(drawnNames(*room) == (std::vector<std::string>{"chest", "right", "railing", "left", "high"}));

    // A scalar depth stays when moved; ground y follows the actor.
    ActorInstance& high = *room->actor("high");
    REQUIRE(high.setPosition({350, 290}).has_value());
    CHECK(high.depth() == 500.0f);
    CHECK(!room->actor("left")->setDepth(-1e7f).has_value());
    CHECK(!room->actor("left")->setDepth(std::numeric_limits<float>::quiet_NaN()).has_value());
    CHECK(room->actor("left")->depth() == 150.0f);
    CHECK(room->reportedDepthCycles().empty());
}

SCHUIMM_TEST(RoomDepth_ContradictionsAreDrawnInAFallbackOrderAndReportedOnce)
{
    MovementFixture fixture;
    fixture.write("Rooms/plank.png", test::opaquePng(100, 100));
    // "flat" at 120, "slope" with boundary 2x, an actor at x 90, depth 150 (see the composition
    // tests): flat -> actor -> slope -> flat.
    fixture.write("Rooms/Cycle.room.json", bytesOf(std::string_view(R"({ "version": 1, "id": "cycle", "size": { "width": 400, "height": 300 },
  "layers": [ { "id": "flat", "sprite": "Rooms/plank.png", "position": [0, 120], "pivot": [0, 50], "depth_line": [[0, 0], [100, 0]] },
              { "id": "slope", "sprite": "Rooms/plank.png", "position": [0, 100], "pivot": [0, 50],
                "depth_line": [[0, -100], [100, 100]] } ],
  "actors": [ { "id": "hero", "actor": "Actors/walker.actor.json", "position": [90, 150] } ] })")));
    const auto room = fixture.room("Cycle");
    const auto first = drawnNames(*room);
    CHECK(first == (std::vector<std::string>{"slope", "flat", "hero"}));
    for (int i = 0; i < 3; ++i) CHECK(drawnNames(*room) == first);
    (void)room->entityAt({90, 140});
    REQUIRE(room->reportedDepthCycles().size() == 1);
    CHECK_EQ(*room->reportedDepthCycles().begin(), std::string("actor 'hero', layer 'flat', layer 'slope'"));
}

SCHUIMM_TEST(RoomDepth_ActorsAndObjectsKeepTheirOrderBesideADepthLine)
{
    MovementFixture fixture;
    fixture.write("Rooms/crate.png", test::opaquePng(40, 80));
    fixture.write("Rooms/ramp.png", test::opaquePng(35, 60));
    // The hero (depth 150, artwork x 92..108, y 118..150) overlaps the crate (depth 200, x 100..140,
    // y 120..200). The ramp (reference 300, boundary 50) overlaps only the hero, which is in front
    // of it. The hero must stay behind the crate: ramp, hero, crate.
    fixture.write("Rooms/Beside.room.json", bytesOf(std::string_view(R"({ "version": 1, "id": "beside", "size": { "width": 400, "height": 300 },
  "layers": [ { "id": "ramp", "sprite": "Rooms/ramp.png", "position": [60, 160], "pivot": [0, 60], "depth": 300,
                "depth_line": [[0, -250], [35, -250]] } ],
  "objects": [ { "id": "crate", "sprite": "Rooms/crate.png", "position": [120, 200], "pivot": [20, 80] } ],
  "actors": [ { "id": "hero", "actor": "Actors/walker.actor.json", "position": [100, 150] } ] })")));
    const auto room = fixture.room("Beside");
    CHECK(drawnNames(*room) == (std::vector<std::string>{"ramp", "hero", "crate"}));
    // Picking agrees: where both are, the crate is in front.
    CHECK(room->entityAt({104, 140}).asObject() == room->object("crate")->handle());
    CHECK(room->entityAt({95, 140}).asObject() == room->actor("hero")->handle());
    CHECK(room->reportedDepthCycles().empty());
    // Walked in front of the crate (and clear of the ramp, which then follows the baseline), the
    // hero is drawn after it.
    REQUIRE(room->actor("hero")->setPosition({100, 210}).has_value());
    CHECK(drawnNames(*room) == (std::vector<std::string>{"crate", "hero", "ramp"}));
}

SCHUIMM_TEST(RoomDepth_TransparentEntitiesAddNoConstraints)
{
    MovementFixture fixture;
    fixture.write("Rooms/plank.png", test::opaquePng(100, 100));
    // The contradiction of RoomDepth_ContradictionsAreDrawnInAFallbackOrderAndReportedOnce, with
    // the slope fully transparent: it is not drawn, constrains nothing, and no cycle is reported.
    fixture.write("Rooms/Cycle.room.json", bytesOf(std::string_view(R"({ "version": 1, "id": "cycle", "size": { "width": 400, "height": 300 },
  "layers": [ { "id": "flat", "sprite": "Rooms/plank.png", "position": [0, 120], "pivot": [0, 50], "depth_line": [[0, 0], [100, 0]] },
              { "id": "slope", "sprite": "Rooms/plank.png", "position": [0, 100], "pivot": [0, 50], "opacity": 0,
                "depth_line": [[0, -100], [100, 100]] } ],
  "actors": [ { "id": "hero", "actor": "Actors/walker.actor.json", "position": [90, 150] } ] })")));
    const auto room = fixture.room("Cycle");
    CHECK(drawnNames(*room) == (std::vector<std::string>{"flat", "hero"}));
    (void)room->entityAt({90, 140});
    CHECK(room->reportedDepthCycles().empty());

    // An artwork-free region is picked at any opacity, so it keeps its place in the order: behind
    // the blocking railing (boundary 175 at x 150), it is hidden by it.
    fixture.write("Rooms/railing.png", test::opaquePng(200, 100));
    fixture.write("Rooms/Zone.room.json", bytesOf(std::string_view(R"({ "version": 1, "id": "zone", "size": { "width": 400, "height": 300 },
  "layers": [ { "id": "railing", "sprite": "Rooms/railing.png", "position": [0, 100], "pivot": [0, 50], "blocks_picking": true,
                "depth_line": [[0, 0], [200, 100]] } ],
  "objects": [ { "id": "zone", "position": [150, 150], "opacity": 0,
                 "hit_area": { "type": "rectangle", "position": [-10, -20], "size": [20, 20] } } ] })")));
    const auto zoned = fixture.room("Zone");
    CHECK(zoned->entityAt({150, 140}).asObject().isNull());
    zoned->layer("railing")->setBlocksPicking(false);
    CHECK(zoned->entityAt({150, 140}).asObject() == zoned->object("zone")->handle());
}

// Review follow-up: a depth line's reference moves with its entity, also past the limit of a
// supplied depth, and every such state is restorable.
SCHUIMM_TEST(RoomDepth_MovingALineEntityAfterSetDepthStaysRestorable)
{
    MovementFixture fixture;
    fixture.write("Rooms/plank.png", test::opaquePng(10, 10));
    fixture.write("Rooms/Far.room.json", bytesOf(std::string_view(R"({ "version": 1, "id": "far", "size": { "width": 400, "height": 300 },
  "layers": [ { "id": "fence", "sprite": "Rooms/plank.png", "position": [0, 0], "depth_line": [[0, 0], [10, 5]] } ],
  "objects": [ { "id": "wall", "sprite": "Rooms/plank.png", "position": [0, 0], "depth_line": [[0, 0], [10, -5]] } ] })")));
    const auto room = fixture.room("Far");
    constexpr float limit = maxEntityDepth; // 2^20, also the coordinate limit.
    const auto check = [&](auto& entity, float sign) {
        REQUIRE(entity.setPosition({400, -sign * limit}).has_value());
        REQUIRE(entity.setDepth(sign * limit).has_value());
        REQUIRE(entity.setPosition({400, sign * limit}).has_value());
        CHECK(entity.depth() == sign * 3.0f * limit); // The boundary moved with it.
        const auto state = entity.captureState();
        REQUIRE(entity.setPosition({0, 0}).has_value());
        REQUIRE(entity.restoreState(state).has_value());
        CHECK(entity.depth() == sign * 3.0f * limit);
        CHECK(entity.captureState().depth == state.depth);
        // A supplied depth keeps its limit.
        CHECK(!entity.setDepth(sign * (limit + 1.0f)).has_value());
        CHECK(!entity.setDepth(sign * 3.0f * limit).has_value());
        // A stored offset no supplied depth and move could make is refused, as is a non-finite one.
        auto beyond = state;
        beyond.depth = sign * (2.0f * limit + 1.0f);
        CHECK(!entity.restoreState(beyond).has_value());
        beyond.depth = std::numeric_limits<float>::infinity();
        CHECK(!entity.restoreState(beyond).has_value());
        CHECK(entity.depth() == sign * 3.0f * limit); // Unchanged by a refused restore.
    };
    for (const float sign : {1.0f, -1.0f}) {
        check(*room->layer("fence"), sign);
        check(*room->object("wall"), sign);
    }
    CHECK(EntityDepth::valid(2.0f * limit, true, limit));
    CHECK(!EntityDepth::valid(2.0f * limit, false, 0));  // Without a line, a stored depth is a supplied one.
    CHECK(!EntityDepth::valid(-2.0f * limit, true, -1.5f * limit)); // Offset fine, reference beyond 3·2^20.
}

SCHUIMM_TEST(RoomDrawing_RuntimeStateAndReadOnlyDrawing)
{
    MovementFixture fixture;
    const auto room = sceneRoomInstance(fixture);
    // Objects use their runtime position and visibility; actors their runtime visibility.
    RoomObject& chest = *room->object("chest");
    REQUIRE(chest.setPosition({300, 260}).has_value());
    RoomDrawList list = room->drawList();
    CHECK(list.items.back().kind == RoomDrawKind::Object); // Now in front of everything.
    chest.setVisible(false);
    room->actor("near")->setVisible(false);
    list = room->drawList();
    CHECK_EQ(list.items.size(), std::size_t{5}); // Three layers, two actors.
    for (const RoomDrawItem& item : list.items) CHECK(!(item.kind == RoomDrawKind::Object));
    // Drawing changes nothing: no movement, no animation.
    ActorInstance& hero = *room->actor("hero");
    REQUIRE(room->walkTo(hero, {300, 150}).has_value());
    const Vec2 before = hero.position();
    const std::uint64_t ticks = hero.player().timelineFrame();
    for (int i = 0; i < 5; ++i) (void)room->drawList();
    CHECK(hero.position() == before);
    CHECK(hero.player().timelineFrame() == ticks);
}

// --- Review follow-ups: final facing, entering locomotion, cancel position, precision ---

SCHUIMM_TEST(Movement_FinalFacingDoesNotDependOnTheUpdateRate)
{
    // Around the notch: the last segment (east, after a south-east one) starts close to the end,
    // so a single large update passes the corner and arrives in the same advance.
    for (const double step : {1.0 / 60.0, 100.0}) {
        MovementFixture fixture;
        const auto room = fixture.room("Yard");
        ActorInstance& hero = *room->actor("hero");
        REQUIRE(room->walkTo(hero, {320, 230}).has_value());
        REQUIRE(hero.movement().path.size() >= 3);
        run(*room, 100.0, step);
        room->settlePendingIdles();
        CHECK(hero.movementStatus() == MovementStatus::Completed);
        const Vec2 last = hero.movement().path.back() - hero.movement().path[hero.movement().path.size() - 2];
        CHECK(hero.facing() == facingFromDirection(last));
        CHECK(clipName(hero) == (hero.facing() == Facing::East ? "idle_east" : "idle_south"));
    }
}

SCHUIMM_TEST(Movement_StartingAWalkPlaysTheWalkClip)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& hero = *room->actor("hero");
    // The walk clip already selected but stopped: a new walk plays it.
    REQUIRE(hero.setAnimation("walk", Facing::East).has_value());
    hero.stopAnimation();
    REQUIRE(room->walkTo(hero, {300, 100}).has_value());
    CHECK(clipName(hero) == "walk_east");
    CHECK(hero.playbackStatus() == animation::PlaybackStatus::Playing);
    // Paused during the walk: a new walk resumes it (it continues, it does not restart).
    room->update(0.1);
    hero.pauseAnimation();
    const std::uint64_t ticks = hero.player().timelineFrame();
    REQUIRE(room->walkTo(hero, {350, 100}).has_value());
    CHECK(hero.playbackStatus() == animation::PlaybackStatus::Playing);
    CHECK(hero.player().timelineFrame() == ticks);
    // A turn during a walk keeps an unchanged clip as it is (here: west, the same clip mirrored).
    room->update(0.1);
    hero.pauseAnimation();
    REQUIRE(room->walkTo(hero, {20, 100}).has_value()); // A new walk: resumed again.
    CHECK(hero.flipX());
    CHECK(hero.playbackStatus() == animation::PlaybackStatus::Playing);
}

SCHUIMM_TEST(Movement_NonLoopingWalkClipsHoldTheirLastFrame)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& shuffler = *room->actor("shuffler");
    REQUIRE(room->walkTo(shuffler, {350, 280}).has_value());
    room->update(1.0); // 60 ticks: the 12-tick clip finished, the walk goes on.
    CHECK(shuffler.isWalking());
    CHECK(shuffler.playbackStatus() == animation::PlaybackStatus::Finished);
    CHECK_EQ(shuffler.player().frameIndex(), std::size_t{1});
    // A new walk starts the finished clip again.
    REQUIRE(room->walkTo(shuffler, {350, 200}).has_value());
    CHECK(shuffler.playbackStatus() == animation::PlaybackStatus::Playing);
    CHECK_EQ(shuffler.player().timelineFrame(), std::uint64_t{0});
}

SCHUIMM_TEST(Movement_WalkAndIdleSharingAClipKeepPlaying)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& glide = *room->actor("glide");
    REQUIRE(room->walkTo(glide, {350, 60}).has_value());
    room->update(0.25);
    const std::uint64_t ticks = glide.player().timelineFrame();
    room->update(1.1); // Arrives: idle is the same clip, which keeps playing (66 ticks: not a whole loop).
    CHECK(glide.movementStatus() == MovementStatus::Completed);
    CHECK(clipName(glide) == "walk_south");
    CHECK(glide.playbackStatus() == animation::PlaybackStatus::Playing);
    CHECK(glide.player().timelineFrame() != ticks);
}

SCHUIMM_TEST(Movement_ControllerPositionAfterCancelling)
{
    MovementController controller;
    CHECK(controller.position() == (Vec2{0, 0}));
    controller.start(7, {100, 0}, {100, 0}, {{0, 0}, {100, 0}});
    (void)controller.advance(0.4, 100.0, nullptr);
    CHECK(controller.position() == (Vec2{40, 0}));
    controller.cancel();
    CHECK(controller.state().status == MovementStatus::Cancelled);
    CHECK(controller.position() == (Vec2{40, 0})); // Where it stopped, not the path start.
    CHECK(!controller.advance(1.0, 100.0, nullptr).arrived);
    CHECK(controller.position() == (Vec2{40, 0}));

    // The actor and its controller agree after stopWalking.
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& hero = *room->actor("hero");
    REQUIRE(room->walkTo(hero, {300, 100}).has_value());
    room->update(0.5);
    hero.stopWalking();
    const MovementState& state = hero.movement();
    const Vec2 a = state.path[state.nextWaypoint - 1];
    const Vec2 b = state.path[state.nextWaypoint];
    CHECK(near(lerp(a, b, state.travelled / distance(a, b)), hero.position()));
}

SCHUIMM_TEST(Movement_WalkingOnDiagonalEdgesFarFromTheOrigin)
{
    MovementFixture fixture;
    const auto room = fixture.room("Far");
    ActorInstance& hero = *room->actor("hero");
    // Outside, beyond a diagonal edge: resolved onto it. From there (a float position on the
    // boundary) the actor can walk again.
    for (const Vec2 outside : {Vec2{60400, 59000}, Vec2{62000, 60700}, Vec2{59000, 60400}, Vec2{60700, 62000}}) {
        const auto there = room->walkTo(hero, outside);
        REQUIRE(there.has_value());
        room->update(1000.0);
        CHECK(hero.movementStatus() == MovementStatus::Completed);
        CHECK(hero.position() == there->resolved);
        CHECK(room->navigation()->contains(hero.position()));
        const auto again = room->walkTo(hero, {60600, 60500});
        if (!again) std::fprintf(stderr, "%s\n", again.error().message.c_str());
        REQUIRE(again.has_value());
        room->update(1000.0);
        CHECK(hero.position() == (Vec2{60600, 60500}));
    }
}

// --- Operation events (RoomEvents.h) ---------------------------------------------------------------

namespace {

struct RecordingListener final : RoomEventListener {
    std::vector<std::string> events;
    int destroyed = 0;

    void movementEnded(script::ObjectRef actor, MovementRequestId request, MovementOutcome outcome) override
    {
        events.push_back(concat("walk #", actor.id, ".", request, " ", toString(outcome)));
    }
    void playbackEnded(script::ObjectRef entity, bool isActor, std::size_t channel, std::uint64_t generation,
                       PlaybackOutcome outcome) override
    {
        // Base keeps the old wording; other channels are named by index.
        events.push_back(concat(isActor ? "actor" : "object", " #", entity.id, channel == 0 ? "" : concat(" c", channel), " g",
                                generation, " ", toString(outcome)));
    }
    void roomDestroyed() override { ++destroyed; }

    [[nodiscard]] std::size_t count(std::string_view part) const
    {
        return static_cast<std::size_t>(
            std::count_if(events.begin(), events.end(), [&](const std::string& e) { return e.find(part) != std::string::npos; }));
    }
};

} // namespace

SCHUIMM_TEST(Movement_EveryEndedRequestIsReportedOnceWithItsOutcome)
{
    MovementFixture fixture;
    auto room = fixture.room("Flat");
    RecordingListener listener;
    room->setEventListener(&listener);
    ActorInstance& hero = *room->actor("hero");
    const auto walk = [&](Vec2 to) { return room->walkTo(hero, to).value().id; };
    const std::string id = concat("walk #", hero.handle().id, ".");

    const MovementRequestId arrive = walk({150, 100});
    run(*room, 1.0, 0.1);
    CHECK_EQ(listener.count(concat(id, arrive, " completed")), std::size_t{1});

    const MovementRequestId replaced = walk({300, 100});
    const MovementRequestId stopped = walk({300, 200}); // Replaces the walk in progress.
    CHECK_EQ(listener.count(concat(id, replaced, " replaced")), std::size_t{1});
    room->update(0.1);
    hero.stopWalking();
    hero.stopWalking(); // Not walking any more: nothing more to report.
    CHECK_EQ(listener.count(concat(id, stopped, " stopped")), std::size_t{1});

    const MovementRequestId moved = walk({300, 200});
    REQUIRE(hero.setPosition({200, 200}).has_value());
    CHECK_EQ(listener.count(concat(id, moved, " stopped")), std::size_t{1});

    const MovementRequestId animated = walk({100, 200});
    REQUIRE(hero.playAnimation("idle").has_value()); // An explicit animation stops the walk.
    CHECK_EQ(listener.count(concat(id, animated, " stopped")), std::size_t{1});

    // A request that needs no walking completes at once, and replaces a walk in progress.
    const MovementRequestId walking = walk({300, 250});
    const MovementRequestId here = walk(hero.position());
    CHECK_EQ(listener.count(concat(id, walking, " replaced")), std::size_t{1});
    CHECK_EQ(listener.count(concat(id, here, " completed")), std::size_t{1});
    CHECK_EQ(listener.count("walk #"), std::size_t{7}); // Exactly one event per request.

    // Walking switches clips (idle -> walk -> idle): each switch reports the playback it ended.
    CHECK(listener.count(concat("actor #", hero.handle().id)) >= std::size_t{2});
    CHECK_EQ(listener.count(" finished"), std::size_t{0}); // Looping clips never finish.
    // A failed request reports nothing.
    const std::size_t before = listener.events.size();
    CHECK(!room->walkTo(*room->actor("plant"), {60, 60}).has_value());
    CHECK_EQ(listener.events.size(), before);

    room.reset();
    CHECK_EQ(listener.destroyed, 1);
}

SCHUIMM_TEST(Movement_ActorsOutsideARoomReportNothing)
{
    MovementFixture fixture;
    auto room = fixture.room("Flat");
    RecordingListener listener;
    room->setEventListener(&listener);
    room->setEventListener(nullptr); // Detached: nothing is reported.
    REQUIRE(room->walkTo(*room->actor("hero"), {150, 100}).has_value());
    run(*room, 1.0, 0.1);
    CHECK(listener.events.empty());
    room.reset();
    CHECK_EQ(listener.destroyed, 0);
}

// --- Forced walking ---

SCHUIMM_TEST(Movement_ForcedWalksIgnoreTheWalkableAreas)
{
    MovementFixture fixture;
    RecordingListener listener; // Outlives the room, which reports its destruction.
    const auto room = fixture.room("Yard");
    room->setEventListener(&listener);
    ActorInstance& steady = *room->actor("steady"); // 100 px/s, no perspective speed.
    // Straight through the notch, which walk_to would go around.
    const auto request = room->forceWalk(steady, {300, 150});
    REQUIRE(request.has_value());
    CHECK(!request->completed);
    CHECK(request->resolved == (Vec2{300, 150}));
    CHECK(steady.movement().mode == MovementMode::Forced);
    CHECK_EQ(steady.movement().path.size(), std::size_t{2});
    CHECK(steady.facing() == Facing::East);
    room->update(1.0);
    CHECK(near(steady.position(), {180, 150})); // Inside the notch.
    CHECK(!room->navigation()->contains(steady.position()));
    // Never replanned, unlike a nearest-reachable walk.
    CHECK(room->replanWalk(steady, request->id, {300, 100}).error().code == ErrorCode::InvalidState);
    CHECK(steady.movement().request == request->id);
    room->update(1.2);
    CHECK(steady.position() == (Vec2{300, 150}));
    CHECK(steady.movementStatus() == MovementStatus::Completed);
    CHECK_EQ(listener.count(concat("walk #", steady.handle().id, ".", request->id, " completed")), std::size_t{1});

    // Out of the room, and back in.
    REQUIRE(room->forceWalk(steady, {700, -50}).has_value());
    room->update(100.0);
    CHECK(steady.position() == (Vec2{700, -50}));
    // walk_to cannot start out there; force_walk_to can.
    CHECK(room->walkTo(steady, {300, 150}).error().code == ErrorCode::NotFound);
    REQUIRE(room->forceWalk(steady, {100, 250}).has_value());
    room->update(100.0);
    CHECK(steady.position() == (Vec2{100, 250}));
    CHECK(room->walkTo(steady, {300, 250}).has_value()); // Back on the floor.
    CHECK(steady.movement().mode == MovementMode::Navigated);

    // A room without walkable areas.
    const auto empty = fixture.room("Void");
    ActorInstance& hero = *empty->actor("hero");
    CHECK(empty->walkTo(hero, {80, 50}).error().code == ErrorCode::InvalidState);
    REQUIRE(empty->forceWalk(hero, {80, 50}).has_value());
    empty->update(10.0);
    CHECK(hero.position() == (Vec2{80, 50}));
}

SCHUIMM_TEST(Movement_RestoredStatesKeepTheirInvariants)
{
    const float limit = maxActorCoordinate;
    const auto valid = [&](const MovementState& state) { return MovementController::valid(state, limit); };
    // Every state a controller reaches is valid: idle, moving (navigated and forced), cancelled,
    // completed by arriving and completed at once, also on a texture map.
    const auto ramp = Perspective::texture(greyMap(2, 2, {0, 255, 255, 0}), {400, 300}, 0.001f, 1000.0f);
    CHECK(valid(MovementState{}));
    for (const MovementMode mode : {MovementMode::Navigated, MovementMode::Forced}) {
        const std::vector<Vec2> path = mode == MovementMode::Forced ? std::vector<Vec2>{{100, 75}, {300, 225}}
                                                                    : std::vector<Vec2>{{100, 75}, {200, 75}, {300, 225}};
        MovementController walk;
        walk.start(allocateMovementRequest(), {300, 225}, {300, 225}, path, mode);
        CHECK(valid(walk.state()));
        walk.advance(0.01, 100.0, &ramp);
        CHECK(walk.isMoving());
        CHECK(valid(walk.state()));
        MovementController cancelled = walk;
        cancelled.cancel();
        CHECK(valid(cancelled.state()));
        walk.advance(100.0, 100.0, &ramp);
        CHECK(walk.state().status == MovementStatus::Completed);
        CHECK(valid(walk.state()));
        MovementController immediate;
        immediate.completeImmediately(allocateMovementRequest(), {50, 60}, mode == MovementMode::Forced ? Vec2{50, 60} : Vec2{52, 60},
                                      mode);
        CHECK(valid(immediate.state()));
    }

    // And none that cannot be advanced or did not come from a request.
    MovementState moving;
    moving.status = MovementStatus::Moving;
    moving.request = 1;
    moving.requested = moving.resolved = {300, 100};
    moving.path = {{100, 100}, {300, 100}};
    moving.nextWaypoint = 1;
    moving.mode = MovementMode::Forced;
    CHECK(valid(moving));
    const auto refused = [&](auto change) {
        MovementState state = moving;
        change(state);
        return !valid(state);
    };
    for (const MovementStatus status : {MovementStatus::Moving, MovementStatus::Cancelled}) {
        const auto as = [status](MovementState& state) { state.status = status; };
        CHECK(refused([&](MovementState& m) { as(m); m.nextWaypoint = 2; }));  // == path.size(): past the end.
        CHECK(refused([&](MovementState& m) { as(m); m.nextWaypoint = 7; }));
        CHECK(refused([&](MovementState& m) { as(m); m.nextWaypoint = 0; }));
        CHECK(refused([&](MovementState& m) { as(m); m.path.clear(); }));
        CHECK(refused([&](MovementState& m) { as(m); m.path = {{300, 100}}; }));
        CHECK(refused([&](MovementState& m) { as(m); m.travelled = -1.0; }));
        CHECK(refused([&](MovementState& m) { as(m); m.travelled = std::nan(""); }));
        CHECK(refused([&](MovementState& m) { as(m); m.travelled = 200.5; })); // Beyond its segment.
        CHECK(refused([&](MovementState& m) { as(m); m.path[0].x = std::numeric_limits<float>::infinity(); }));
        CHECK(refused([&](MovementState& m) { as(m); m.path[0].x = 2.0f * limit; }));
        CHECK(refused([&](MovementState& m) { as(m); m.requested.y = std::nanf(""); }));
        CHECK(refused([&](MovementState& m) { as(m); m.path[1] = {300, 140}; })); // Not ending at resolved.
        CHECK(refused([&](MovementState& m) { as(m); m.request = 0; }));
        // Forced: one straight line to the point asked for.
        CHECK(refused([&](MovementState& m) { as(m); m.path = {{100, 100}, {200, 150}, {300, 100}}; }));
        CHECK(refused([&](MovementState& m) { as(m); m.requested = {310, 100}; }));
        // Navigated walks may have several waypoints and a resolved point apart from the request.
        CHECK(!refused([&](MovementState& m) {
            as(m);
            m.mode = MovementMode::Navigated;
            m.path = {{100, 100}, {200, 150}, {300, 100}};
            m.nextWaypoint = 2;
            m.requested = {310, 100};
        }));
    }
    CHECK(refused([](MovementState& m) { m.status = static_cast<MovementStatus>(9); }));
    CHECK(refused([](MovementState& m) { m.mode = static_cast<MovementMode>(5); }));
    // Idle is the default state, nothing else.
    CHECK(refused([](MovementState& m) { m = MovementState{}; m.path = {{1, 1}}; }));
    CHECK(refused([](MovementState& m) { m = MovementState{}; m.mode = MovementMode::Forced; }));
    CHECK(refused([](MovementState& m) { m = MovementState{}; m.request = 3; }));
    CHECK(refused([](MovementState& m) { m = MovementState{}; m.resolved = {4, 4}; }));
    // Completed: arrived (the whole path walked) or at once (the destination alone).
    const auto completed = [](MovementState& m) {
        m.status = MovementStatus::Completed;
        m.nextWaypoint = 2;
    };
    CHECK(!refused(completed));
    CHECK(refused([&](MovementState& m) { completed(m); m.nextWaypoint = 1; }));
    CHECK(refused([&](MovementState& m) { completed(m); m.travelled = 3.0; }));
    CHECK(refused([&](MovementState& m) { completed(m); m.path = {{100, 100}, {200, 150}, {300, 100}}; m.nextWaypoint = 3; }));
    CHECK(!refused([&](MovementState& m) { completed(m); m.path = {{300, 100}}; m.nextWaypoint = 0; }));
    CHECK(refused([&](MovementState& m) { completed(m); m.path = {{301, 100}}; m.nextWaypoint = 0; }));
    CHECK(refused([&](MovementState& m) { completed(m); m.path = {}; m.nextWaypoint = 0; }));
}

SCHUIMM_TEST(Movement_AWalkingActorIsRestoredOnItsPath)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& hero = *room->actor("hero");
    REQUIRE(room->forceWalk(hero, {300, 100}).has_value());
    room->update(0.5);
    REQUIRE(hero.isWalking());
    const ActorInstance::State walking = hero.captureState();
    // Off its path: refused, and the actor is left as it was.
    ActorInstance::State off = walking;
    off.position.y += 10.0f;
    const Vec2 before = hero.position();
    CHECK(!hero.restoreState(off).has_value());
    CHECK(hero.position() == before);
    CHECK(hero.isWalking());
    // Moved after a walk was cancelled or completed: fine, those say nothing of the position.
    REQUIRE(hero.setPosition({20, 280}).has_value()); // Cancels the walk.
    CHECK(hero.movementStatus() == MovementStatus::Cancelled);
    CHECK(hero.restoreState(hero.captureState()).has_value());
    REQUIRE(room->forceWalk(hero, hero.position()).has_value());
    REQUIRE(hero.setPosition({40, 280}).has_value());
    CHECK(hero.movementStatus() == MovementStatus::Completed);
    CHECK(hero.restoreState(hero.captureState()).has_value());
    // The walking state itself restores.
    CHECK(hero.restoreState(walking).has_value());
    CHECK(hero.isWalking());
    CHECK(hero.position() == walking.position);
}

SCHUIMM_TEST(Movement_ForcedWalksAreValidatedFirst)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    const auto other = fixture.room("Flat");
    ActorInstance& hero = *room->actor("hero");
    ActorInstance& stiff = *room->actor("stiff");
    CHECK(room->forceWalk(*other->actor("hero"), {200, 100}).error().code == ErrorCode::InvalidArgument);
    CHECK(room->forceWalk(*room->actor("plant"), {200, 100}).error().code == ErrorCode::InvalidState);
    const float nan = std::nanf("");
    const float inf = std::numeric_limits<float>::infinity();
    for (const Vec2 bad : {Vec2{nan, 0}, Vec2{0, inf}, Vec2{-inf, 0}, Vec2{maxActorCoordinate * 2, 0},
                           Vec2{0, -maxActorCoordinate * 2}}) {
        CHECK(room->forceWalk(hero, bad).error().code == ErrorCode::InvalidArgument);
    }
    CHECK(room->forceWalk(hero, {maxActorCoordinate, 100}).has_value()); // The limit itself is fine.
    // Walks only south: a line east has no walk clip, and the refusal leaves the walk alone.
    const auto south = room->forceWalk(stiff, {200, 280});
    REQUIRE(south.has_value());
    room->update(0.1);
    const Vec2 there = stiff.position();
    CHECK(room->forceWalk(stiff, {380, 150}).error().code == ErrorCode::NotFound);
    CHECK(stiff.isWalking());
    CHECK(stiff.movement().request == south->id);
    CHECK(stiff.position() == there);
    CHECK(clipName(stiff) == "walk_south");

    // Zero distance: complete at once, with no animation change for an actor that stands.
    ActorInstance& guard = *room->actor("guard");
    const std::uint64_t generation = guard.player().playbackGeneration();
    const auto here = room->forceWalk(guard, guard.position());
    REQUIRE(here.has_value());
    CHECK(here->completed);
    CHECK(guard.movementStatus() == MovementStatus::Completed);
    CHECK(guard.movement().mode == MovementMode::Forced);
    CHECK(!guard.pendingIdle());
    CHECK(guard.player().playbackGeneration() == generation);
    CHECK(clipName(guard) == "idle_south");
}

SCHUIMM_TEST(Movement_ForcedWalksMoveLikeWalksAndEndLikeThem)
{
    // Over a straight walkable line both kinds of walk take the same positions (perspective speed
    // included) at any update rate.
    for (const double step : {1.0 / 60.0, 1.0 / 7.0}) {
        MovementFixture navigated;
        MovementFixture forced;
        const auto a = navigated.room("Yard");
        const auto b = forced.room("Yard");
        ActorInstance& walker = *a->actor("hero");
        ActorInstance& pusher = *b->actor("hero");
        REQUIRE(a->walkTo(walker, {80, 280}).has_value());
        REQUIRE(b->forceWalk(pusher, {80, 280}).has_value());
        CHECK_EQ(walker.movement().path.size(), std::size_t{2});
        for (int i = 0; i < 400; ++i) {
            a->update(step);
            b->update(step);
            CHECK(walker.position() == pusher.position());
            CHECK(clipName(walker) == clipName(pusher));
        }
        CHECK(pusher.position() == (Vec2{80, 280}));
    }

    MovementFixture fixture;
    auto room = fixture.room("Flat");
    RecordingListener listener;
    room->setEventListener(&listener);
    ActorInstance& hero = *room->actor("hero");
    const std::string id = concat("walk #", hero.handle().id, ".");
    const auto force = [&](Vec2 to) { return room->forceWalk(hero, to).value().id; };
    const MovementRequestId replaced = force({300, 100});
    const MovementRequestId walked = room->walkTo(hero, {300, 200}).value().id;
    CHECK_EQ(listener.count(concat(id, replaced, " replaced")), std::size_t{1});
    CHECK(hero.movement().mode == MovementMode::Navigated);
    const MovementRequestId forcedOver = force({100, 250});
    CHECK_EQ(listener.count(concat(id, walked, " replaced")), std::size_t{1});
    room->update(0.1);
    hero.stopWalking();
    CHECK_EQ(listener.count(concat(id, forcedOver, " stopped")), std::size_t{1});
    CHECK(clipName(hero) == "idle_south");
    const MovementRequestId moved = force({300, 200});
    REQUIRE(hero.setPosition({200, 200}).has_value());
    CHECK_EQ(listener.count(concat(id, moved, " stopped")), std::size_t{1});
    // A pauseable actor stays put while the game is paused.
    REQUIRE(room->forceWalk(hero, {300, 200}).has_value());
    room->update(1.0, true);
    CHECK(hero.position() == (Vec2{200, 200}));
    room->update(0.5);
    CHECK(near(hero.position(), {250, 200}));
    // Destroying the room ends the walk without reports.
    const std::size_t before = listener.events.size();
    room.reset();
    CHECK_EQ(listener.events.size(), before);
    CHECK_EQ(listener.destroyed, 1);
}

// --- Continuous walking ---

SCHUIMM_TEST(Movement_ArrivingLeavesTheIdlePendingAndTheWalkClipPlaying)
{
    // hero walks south (walk_south: two 6-tick frames, so the frame and time are visible).
    for (const bool forcedFirst : {false, true}) {
        for (const bool forcedNext : {false, true}) {
            MovementFixture fixture;
            const auto room = fixture.room("Flat");
            ActorInstance& hero = *room->actor("hero");
            const auto walk = [&](bool forced, Vec2 to) {
                return forced ? room->forceWalk(hero, to) : room->walkTo(hero, to);
            };
            REQUIRE(walk(forcedFirst, {100, 150}).has_value());
            const std::uint64_t generation = hero.player().playbackGeneration();
            const std::uint64_t selection = hero.animationSelection();
            room->update(0.55); // Arrives after 0.5 s; the clip plays all 33 ticks.
            CHECK(hero.movementStatus() == MovementStatus::Completed);
            CHECK(hero.pendingIdle());
            CHECK(clipName(hero) == "walk_south");
            const std::uint64_t elapsed = hero.player().timelineFrame();
            const std::size_t frame = hero.player().frameIndex();
            const std::uint64_t remainder = hero.player().position();
            CHECK_EQ(elapsed, std::uint64_t{33 % 12});
            // The next request in the same frame continues the clip exactly as it was.
            REQUIRE(walk(forcedNext, {100, 250}).has_value());
            CHECK(!hero.pendingIdle());
            CHECK(!room->hasPendingIdles());
            CHECK(clipName(hero) == "walk_south");
            CHECK(hero.player().playbackGeneration() == generation);
            CHECK(hero.player().timelineFrame() == elapsed);
            CHECK(hero.player().frameIndex() == frame);
            CHECK(hero.player().position() == remainder);
            CHECK(hero.animationSelection() == selection);
            CHECK(hero.animation() == "walk");
            // And then advances by exactly the frame time.
            room->update(1.0 / 60.0);
            CHECK(hero.player().timelineFrame() == (elapsed + 1) % 12);
            CHECK(hero.player().playbackGeneration() == generation);
        }
    }
}

SCHUIMM_TEST(Movement_PendingIdlesSettleOrGiveWay)
{
    MovementFixture fixture;
    const auto room = fixture.room("Flat");
    ActorInstance& hero = *room->actor("hero");
    const auto arrive = [&](Vec2 to) {
        REQUIRE(room->walkTo(hero, to).has_value());
        room->update(100.0);
        REQUIRE(hero.pendingIdle());
    };
    // Settled by the next room update, before anything advances.
    arrive({100, 150});
    room->update(1.0 / 60.0);
    CHECK(!hero.pendingIdle());
    CHECK(clipName(hero) == "idle_south");
    CHECK_EQ(hero.player().timelineFrame(), std::uint64_t{1});
    // Another direction: the clip changes as a turn does.
    arrive({300, 150});
    CHECK(clipName(hero) == "walk_east");
    REQUIRE(room->walkTo(hero, {300, 50}).has_value());
    CHECK(clipName(hero) == "walk_north");
    room->update(100.0);
    // A facing change settles in the new facing.
    REQUIRE(hero.setFacing(Facing::West).has_value());
    CHECK(!hero.pendingIdle());
    CHECK(clipName(hero) == "idle_east");
    CHECK(hero.flipX());
    // An explicit animation wins: the pending idle never replaces it.
    arrive({300, 150});
    REQUIRE(hero.setAnimation("walk", Facing::North).has_value());
    room->settlePendingIdles();
    room->update(0.1);
    CHECK(clipName(hero) == "walk_north");
    arrive({300, 50});
    const std::uint64_t selection = hero.animationSelection();
    REQUIRE(hero.playAnimation("walk").has_value()); // Walk is still playing: it continues.
    CHECK(hero.animationSelection() == selection);
    CHECK(!hero.pendingIdle());
    room->update(0.1);
    CHECK(clipName(hero) == "walk_north");
    // Stopping, pausing and the playback controls settle first and act on the idle clip.
    arrive({300, 150});
    hero.stopWalking();
    CHECK(clipName(hero) == "idle_south");
    arrive({300, 250});
    hero.pauseAnimation();
    CHECK(clipName(hero) == "idle_south");
    CHECK(hero.playbackStatus() == animation::PlaybackStatus::Paused);
    // A request that needs no walking keeps the idle pending; one mid-walk makes it pending.
    REQUIRE(room->walkTo(hero, {300, 150}).has_value());
    room->update(100.0);
    REQUIRE(room->walkTo(hero, hero.position()).value().completed);
    CHECK(hero.pendingIdle());
    CHECK(clipName(hero) == "walk_north");
    REQUIRE(room->walkTo(hero, {100, 150}).has_value());
    room->update(0.1);
    REQUIRE(room->forceWalk(hero, hero.position()).value().completed);
    CHECK(hero.pendingIdle());
    CHECK(clipName(hero) == "walk_east");
    // Teleporting settles too.
    REQUIRE(hero.setPosition({50, 50}).has_value());
    CHECK(!hero.pendingIdle());
    CHECK(clipName(hero) == "idle_east");
}

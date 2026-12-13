// Actors: actor resources (format, validation, directional resolution), actor instances
// (identity, state, playback, render state) and their integration with rooms (placements,
// ownership, handles, lifetime, drawing order).

#include "ScriptTestSupport.h"
#include "TestAssets.h"
#include "TestFramework.h"
#include "TestImage.h"

#include "Adventure/AdventureInterface.h"
#include "Adventure/GameBuild.h"
#include "Animation/AnimationResourceLoader.h"
#include "Animation/AnimationTime.h"
#include "Core/Logging/Logger.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Room/ActorInstance.h"
#include "Room/ActorResourceLoader.h"
#include "Room/RoomInstance.h"
#include "Room/RoomLibrary.h"
#include "Room/RoomResourceLoader.h"
#include "Script/Bytecode/BytecodeWriter.h"

#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <vector>

using namespace schuimm;
using namespace schuimm::room;
using animation::PlaybackStatus;

namespace {

// Animation time for `n` frames of the 60 FPS clips used here.
constexpr std::uint64_t ticks(std::uint64_t n)
{
    return n * animation::flicksPerSecond / 60;
}

std::span<const std::byte> bytesOf(std::string_view text)
{
    return std::as_bytes(std::span(text.data(), text.size()));
}

bool contains(std::string_view text, std::string_view part)
{
    if (text.find(part) != std::string_view::npos) return true;
    std::fprintf(stderr, "    message: %.*s\n    expected to contain: %.*s\n", static_cast<int>(text.size()),
                 text.data(), static_cast<int>(part.size()), part.data());
    return false;
}

// --- Shared test content ---------------------------------------------------------------------

// Image sizes: hero.png 256 x 128, glow.png 16 x 16.
constexpr std::string_view heroAnimation = R"({ "version": 1, "clips": {
  "idle_south": { "fps": 60, "loop": true, "frames": [
    { "image": "Actors/Hero/hero.png", "source": [0, 0, 32, 64], "pivot": [16, 60], "hold": 10 },
    { "image": "Actors/Hero/hero.png", "source": [32, 0, 40, 72], "pivot": [20, 70], "hold": 10 } ] },
  "idle_north": { "fps": 60, "loop": true, "frames": [
    { "image": "Actors/Hero/hero.png", "source": [72, 0, 32, 64], "pivot": [16, 60], "hold": 20 } ] },
  "idle_west": { "fps": 60, "loop": true, "frames": [
    { "image": "Actors/Hero/hero.png", "source": [104, 0, 30, 64], "pivot": [10, 60], "hold": 10 },
    { "image": "Actors/Hero/hero.png", "source": [134, 0, 30, 64], "pivot": [10, 60], "hold": 10 } ] },
  "wave_south": { "fps": 60, "loop": false, "frames": [
    { "image": "Actors/Hero/hero.png", "source": [0, 64, 48, 64], "pivot": [24, 60], "hold": 6 },
    { "image": "Actors/Hero/hero.png", "source": [48, 64, 48, 64], "pivot": [24, 60], "hold": 6 } ] },
  "glow": { "fps": 60, "loop": true, "frames": [ { "image": "Actors/Hero/glow.png", "hold": 5 } ] }
} })";

constexpr std::string_view heroActor = R"({
  "version": 1,
  "id": "hero",
  "animation_resources": { "main": "Actors/Hero/hero.anim.json" },
  "animations": {
    "idle": {
      "south": { "resource": "main", "clip": "idle_south" },
      "north": { "resource": "main", "clip": "idle_north" },
      "west": { "resource": "main", "clip": "idle_west" },
      "east": { "resource": "main", "clip": "idle_west", "flip_x": true },
      "fallback": "south"
    },
    "wave": { "south": { "resource": "main", "clip": "wave_south" }, "fallback": "south" },
    "glow": { "any": { "resource": "main", "clip": "glow" } },
    "look_up": { "north": { "resource": "main", "clip": "idle_north" } }
  },
  "default_animation": "idle",
  "default_facing": "south"
})";

Result<Extent2D> fakeImageSize(const AssetPath& image)
{
    if (image.view() == "Actors/Hero/hero.png") return Extent2D{256, 128};
    if (image.view() == "Actors/Hero/glow.png") return Extent2D{16, 16};
    return makeError(ErrorCode::NotFound, concat("asset '", image.view(), "' does not exist"));
}

std::shared_ptr<const animation::AnimationResource> heroAnimationResource()
{
    static const auto resource = [] {
        auto decoded = animation::decodeAnimationResource(bytesOf(heroAnimation), "hero.anim.json", fakeImageSize, {}); // No spritesheets.
        REQUIRE(decoded.has_value());
        return std::make_shared<const animation::AnimationResource>(std::move(*decoded));
    }();
    return resource;
}

const AnimationResolver fakeAnimations = [](const AssetPath& path) -> Result<std::shared_ptr<const animation::AnimationResource>> {
    if (path.view() == "Actors/Hero/hero.anim.json") return heroAnimationResource();
    return makeError(ErrorCode::NotFound, concat("asset '", path.view(), "' does not exist"));
};

Result<ActorResource> decodeActor(std::string_view text)
{
    return decodeActorResource(bytesOf(text), "hero.actor.json", fakeAnimations);
}

std::shared_ptr<const ActorResource> heroResource()
{
    auto actor = decodeActor(heroActor);
    if (!actor) std::fprintf(stderr, "%s\n", actor.error().message.c_str());
    REQUIRE(actor.has_value());
    return std::make_shared<const ActorResource>(std::move(*actor));
}

// heroActor with `json` (a JSON fragment "key": value) spliced in after the version.
std::string actorWith(std::string_view fragment)
{
    std::string text(heroActor);
    text.insert(text.find("\"version\": 1,") + 13, concat("\n  ", fragment, ","));
    return text;
}

// heroActor with `from` replaced by `to` (once).
std::string actorReplacing(std::string_view from, std::string_view to)
{
    std::string text(heroActor);
    const std::size_t at = text.find(from);
    REQUIRE(at != std::string::npos);
    text.replace(at, from.size(), to);
    return text;
}

#define CHECK_ACTOR_ERROR(text, expectedCode, expected)                                            \
    do {                                                                                           \
        const auto result_ = decodeActor(text);                                                    \
        CHECK(!result_.has_value());                                                               \
        if (!result_.has_value()) {                                                                \
            CHECK(result_.error().code == (expectedCode));                                         \
            CHECK(contains(result_.error().message, expected));                                    \
        }                                                                                          \
    } while (false)

std::unique_ptr<ActorInstance> makeActor(std::string id, const std::shared_ptr<const ActorResource>& resource,
                                         Vec2 position = {100, 200})
{
    auto actor = ActorInstance::create(std::move(id), resource, defaultActorConfiguration(*resource, position));
    REQUIRE(actor.has_value());
    return std::move(*actor);
}

std::string clipName(const ActorInstance& actor)
{
    return actor.player().clip().clip().name;
}

} // namespace

// --- Actor resources ---

SCHUIMM_TEST(Actor_DecodesAResource)
{
    const auto actor = heroResource();
    CHECK(actor->id == "hero");
    CHECK(!actor->script.has_value());
    CHECK_EQ(actor->animationResources.size(), std::size_t{1});
    CHECK(actor->animationResources.at("main").resource == heroAnimationResource()); // Referenced, not copied.
    CHECK_EQ(actor->animations.size(), std::size_t{4});
    CHECK(actor->defaultAnimation == "idle");
    CHECK(actor->defaultFacing == Facing::South);
    CHECK((actor->defaultScale == Vec2{1.0f, 1.0f}));
}

SCHUIMM_TEST(Actor_ScriptReferenceIsOptionalAndChecked)
{
    // A script source: the identity of the actor's behaviour in the game program, not a file the
    // runtime reads (so it is not checked to exist here).
    const auto withScript = decodeActor(actorWith(R"("script": "Actors/Hero/hero.sch")"));
    REQUIRE(withScript.has_value());
    CHECK(withScript->script == AssetPath::parse("Actors/Hero/hero.sch").value());
    CHECK(decodeActor(actorWith(R"("script": "Actors/Hero/missing.sch")")).has_value());
    CHECK_ACTOR_ERROR(actorWith(R"("script": "Actors/Hero/hero.schb")"), ErrorCode::InvalidData,
                      "script: must name a script source (.sch)");
    // null is the same as omitted.
    CHECK(decodeActor(actorWith(R"("script": null)")).has_value());
}

SCHUIMM_TEST(Actor_ResolutionOrder)
{
    const auto actor = heroResource();
    const auto clip = [&](std::string_view animation, Facing facing) {
        auto resolved = actor->resolve(animation, facing);
        REQUIRE(resolved.has_value());
        return std::make_pair(resolved->clip.clip().name, resolved->flipX);
    };
    // 1. Explicit mappings, with explicit mirroring.
    CHECK(clip("idle", Facing::North) == std::make_pair(std::string("idle_north"), false));
    CHECK(clip("idle", Facing::West) == std::make_pair(std::string("idle_west"), false));
    CHECK(clip("idle", Facing::East) == std::make_pair(std::string("idle_west"), true));
    // 2. Direction-independent.
    for (const Facing facing : allFacings) CHECK(clip("glow", facing) == std::make_pair(std::string("glow"), false));
    // 3. The fallback facing's mapping.
    CHECK(clip("idle", Facing::NorthEast) == std::make_pair(std::string("idle_south"), false));
    CHECK(clip("wave", Facing::West) == std::make_pair(std::string("wave_south"), false));
    // 4. Nothing else: no other facing is chosen silently.
    const auto missing = actor->resolve("look_up", Facing::South);
    REQUIRE(!missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);
    CHECK(contains(missing.error().message, "actor 'hero' animation 'look_up' has no clip for facing 'south'"));
    const auto unknown = actor->resolve("dance", Facing::South);
    REQUIRE(!unknown.has_value());
    CHECK(contains(unknown.error().message, "actor 'hero' has no animation 'dance'"));
}

SCHUIMM_TEST(Actor_InvalidResources)
{
    CHECK_ACTOR_ERROR("{", ErrorCode::InvalidData, "hero.actor.json: invalid JSON at line 1");
    CHECK_ACTOR_ERROR(actorReplacing("\"version\": 1", "\"version\": 2"), ErrorCode::InvalidData,
                      "version: unsupported actor resource version 2 (this engine reads version 1)");
    CHECK_ACTOR_ERROR(actorReplacing("\"id\": \"hero\",", ""), ErrorCode::InvalidData, "id: missing required property");
    CHECK_ACTOR_ERROR(actorReplacing("\"id\": \"hero\"", "\"id\": \"the hero\""), ErrorCode::InvalidData,
                      "id: invalid identifier 'the hero'");
    CHECK_ACTOR_ERROR(actorWith(R"("speed": 3)"), ErrorCode::InvalidData, "speed: unknown property");
    CHECK_ACTOR_ERROR(actorWith(R"("id": "again")"), ErrorCode::InvalidData, "id: duplicate property 'id'");
    // Animation resources.
    CHECK_ACTOR_ERROR(actorReplacing(R"({ "main": "Actors/Hero/hero.anim.json" })", "{}"), ErrorCode::InvalidData,
                      "animation_resources: an actor needs at least one animation resource");
    CHECK_ACTOR_ERROR(actorReplacing(R"("main": "Actors/Hero/hero.anim.json")",
                                     R"("main": "Actors/Hero/hero.anim.json", "extra": "Actors/Hero/none.anim.json")"),
                      ErrorCode::NotFound,
                      "hero.actor.json: animation_resources.extra: asset 'Actors/Hero/none.anim.json' does not exist");
    CHECK_ACTOR_ERROR(actorReplacing(R"("main": "Actors)", R"("1main": "Actors)"), ErrorCode::InvalidData,
                      "animation_resources.1main: invalid animation resource name '1main'");
    // Mappings.
    CHECK_ACTOR_ERROR(actorReplacing(R"("resource": "main", "clip": "idle_north")",
                                     R"("resource": "other", "clip": "idle_north")"),
                      ErrorCode::InvalidData,
                      "animations.idle.north.resource: no animation resource 'other' in animation_resources");
    CHECK_ACTOR_ERROR(actorReplacing(R"("clip": "idle_north")", R"("clip": "idle_up")"), ErrorCode::InvalidData,
                      "animations.idle.north.clip: animation resource 'Actors/Hero/hero.anim.json' has no clip 'idle_up'");
    CHECK_ACTOR_ERROR(actorReplacing(R"("flip_x": true)", R"("flip_x": "yes")"), ErrorCode::InvalidData,
                      "animations.idle.east.flip_x: expected true or false, found a string");
    CHECK_ACTOR_ERROR(actorReplacing(R"("clip": "idle_north" })", R"("clip": "idle_north", "speed": 2 })"),
                      ErrorCode::InvalidData, "animations.idle.north.speed: unknown property");
    // Facings and fallbacks.
    CHECK_ACTOR_ERROR(actorReplacing(R"("north": { "resource")", R"("up": { "resource")"), ErrorCode::InvalidData,
                      "animations.idle.up: unknown property (expected a facing name, \"any\" or \"fallback\")");
    CHECK_ACTOR_ERROR(actorReplacing(R"("fallback": "south")", R"("fallback": "southwards")"), ErrorCode::InvalidData,
                      "animations.idle.fallback: unknown facing 'southwards'");
    CHECK_ACTOR_ERROR(actorReplacing(R"("fallback": "south")", R"("fallback": "south_west")"), ErrorCode::InvalidData,
                      "animations.idle.fallback: facing 'south_west' has no clip in this animation");
    CHECK_ACTOR_ERROR(actorReplacing(R"("glow": { "any": { "resource": "main", "clip": "glow" } })",
                                     R"("glow": { "any": { "resource": "main", "clip": "glow" }, "south": { "resource": "main", "clip": "glow" } })"),
                      ErrorCode::InvalidData, "animations.glow.south: not allowed in an animation that uses \"any\"");
    CHECK_ACTOR_ERROR(actorReplacing(R"("glow": { "any": { "resource": "main", "clip": "glow" } })", R"("glow": {})"),
                      ErrorCode::InvalidData, "animations.glow: an animation needs a clip for at least one facing, or \"any\"");
    CHECK_ACTOR_ERROR(actorReplacing(R"("glow": { "any": { "resource": "main", "clip": "glow" } })",
                                     R"("glow": { "fallback": "south" })"),
                      ErrorCode::InvalidData, "animations.glow: an animation needs a clip");
    CHECK_ACTOR_ERROR(actorReplacing(R"("glow": {)", R"("glow-2": {)"), ErrorCode::InvalidData,
                      "animations.glow-2: invalid animation name 'glow-2'");
    // Defaults.
    CHECK_ACTOR_ERROR(actorReplacing(R"("default_animation": "idle")", R"("default_animation": "dance")"),
                      ErrorCode::InvalidData, "default_animation: no animation 'dance'");
    CHECK_ACTOR_ERROR(actorReplacing(R"("default_facing": "south")", R"("default_facing": "down")"),
                      ErrorCode::InvalidData, "default_facing: unknown facing 'down'");
    CHECK_ACTOR_ERROR(actorReplacing(R"("default_animation": "idle")", R"("default_animation": "look_up")"),
                      ErrorCode::InvalidData,
                      "default_facing: the default animation does not resolve: actor 'hero' animation 'look_up' has no clip for facing 'south'");
    // The same animation is fine as a default with a facing it has a clip for.
    std::string lookingUp = actorReplacing(R"("default_animation": "idle")", R"("default_animation": "look_up")");
    lookingUp.replace(lookingUp.find(R"("default_facing": "south")"), 25, R"("default_facing": "north")");
    CHECK(decodeActor(lookingUp).has_value());
}

SCHUIMM_TEST(Actor_DefaultScale)
{
    const auto scaled = decodeActor(actorWith(R"("default_scale": 0.75)"));
    REQUIRE(scaled.has_value());
    CHECK((scaled->defaultScale == Vec2{0.75f, 0.75f}));
    for (const char* bad : {"0", "-1", "1e4", "\"1\"", "1e-50"}) {
        const auto result = decodeActor(actorWith(concat(R"("default_scale": )", bad)));
        if (result.has_value()) {
            SCHUIMM_TEST_FAIL_(concat("default_scale ", bad, " was accepted"), false);
            continue;
        }
        CHECK(contains(result.error().message, "default_scale: "));
    }
    CHECK_ACTOR_ERROR(actorWith(R"("default_scale": 1e-50)"), ErrorCode::InvalidData,
                      "default_scale: must be a number from 0.001 to 1000, found 1e-50");
    CHECK(decodeActor(actorWith(R"("default_scale": 0.001)")).has_value());
    // One number per axis.
    const auto stretched = decodeActor(actorWith(R"("default_scale": [0.5, 2])"));
    REQUIRE(stretched.has_value());
    CHECK((stretched->defaultScale == Vec2{0.5f, 2.0f}));
    for (const char* bad : {"[]", "[1]", "[1, 2, 3]", "[1, \"2\"]", "[1, 0]", "[-1, 1]", "[1, 1001]", "{}"}) {
        const auto result = decodeActor(actorWith(concat(R"("default_scale": )", bad)));
        if (result.has_value()) {
            SCHUIMM_TEST_FAIL_(concat("default_scale ", bad, " was accepted"), false);
            continue;
        }
        CHECK(contains(result.error().message, "default_scale"));
    }
    CHECK_ACTOR_ERROR(actorWith(R"("default_scale": "big")"), ErrorCode::InvalidData,
                      "default_scale: a scale is a number, or [x, y] for each axis");
}

// --- Actor instances ---

SCHUIMM_TEST(Actor_IdentityIsImmutable)
{
    static_assert(!std::is_copy_constructible_v<ActorInstance>);
    static_assert(!std::is_move_constructible_v<ActorInstance>);
    static_assert(!std::is_copy_assignable_v<ActorInstance>);
    static_assert(!std::is_move_assignable_v<ActorInstance>);
    static_assert(std::is_same_v<decltype(ActorInstance::create("a", nullptr, {})),
                                 Result<std::unique_ptr<ActorInstance>>>);
    static_assert(std::is_same_v<decltype(std::declval<const ActorInstance&>().handle()), script::ObjectRef>);
    static_assert(std::is_same_v<decltype(std::declval<ActorInstance&>().id()), const std::string&>);
    static_assert(std::is_same_v<decltype(std::declval<ActorInstance&>().resource()), const ActorResource&>);
}

SCHUIMM_TEST(Actor_CreatedFromTheResourceDefaults)
{
    const auto resource = heroResource();
    const auto actorOwner = makeActor("hero", resource);
    const ActorInstance& actor = *actorOwner;
    CHECK(actor.id() == "hero");
    CHECK(!actor.handle().isNull());
    CHECK(&actor.resource() == resource.get());
    CHECK(actor.position() == (Vec2{100, 200}));
    CHECK(actor.facing() == Facing::South);
    CHECK(actor.visible());
    CHECK((actor.scale() == Vec2{1.0f, 1.0f}));
    CHECK(actor.animation() == "idle");
    CHECK(clipName(actor) == "idle_south");
    CHECK(actor.playbackStatus() == PlaybackStatus::Playing);
}

SCHUIMM_TEST(Actor_CreationValidatesTheConfiguration)
{
    const auto resource = heroResource();
    ActorConfiguration configuration = defaultActorConfiguration(*resource, {0, 0});
    configuration.animation = "look_up";
    auto failed = ActorInstance::create("guard", resource, configuration);
    REQUIRE(!failed.has_value());
    CHECK(failed.error().code == ErrorCode::NotFound);
    CHECK(contains(failed.error().message, "actor 'guard': actor 'hero' animation 'look_up' has no clip for facing 'south'"));
    configuration.facing = Facing::North;
    CHECK(ActorInstance::create("guard", resource, configuration).has_value());

    configuration = defaultActorConfiguration(*resource, {0, 0});
    configuration.scale = {0.0f, 1.0f};
    CHECK(!ActorInstance::create("guard", resource, configuration).has_value());
    configuration = defaultActorConfiguration(*resource, {std::nanf(""), 0});
    CHECK(!ActorInstance::create("guard", resource, configuration).has_value());
    CHECK(!ActorInstance::create("guard", nullptr, configuration).has_value());
}

SCHUIMM_TEST(Actor_InstancesSharingAResourceAreIndependent)
{
    const auto resource = heroResource();
    const auto aOwner = makeActor("guard_01", resource, {10, 10});
    ActorInstance& a = *aOwner;
    const auto bOwner = makeActor("guard_02", resource, {20, 20});
    ActorInstance& b = *bOwner;
    CHECK(a.handle() != b.handle());
    CHECK(&a.resource() == &b.resource());
    REQUIRE(a.setFacing(Facing::West).has_value());
    REQUIRE(a.setPosition({50, 60}).has_value());
    a.setVisible(false);
    REQUIRE(a.setScale({2.0f, 2.0f}).has_value());
    a.update(ticks(15));
    b.update(ticks(3));
    CHECK(b.facing() == Facing::South);
    CHECK(b.position() == (Vec2{20, 20}));
    CHECK(b.visible());
    CHECK((b.scale() == Vec2{1.0f, 1.0f}));
    CHECK(clipName(a) == "idle_west");
    CHECK(clipName(b) == "idle_south");
    CHECK_EQ(a.player().timelineFrame(), std::uint64_t{15});
    CHECK_EQ(b.player().timelineFrame(), std::uint64_t{3});
}

SCHUIMM_TEST(Actor_PlayingTheCurrentAnimationDoesNotRestart)
{
    const auto actorOwner = makeActor("hero", heroResource());
    ActorInstance& actor = *actorOwner;
    actor.update(ticks(7));
    REQUIRE(actor.playAnimation("idle").has_value());
    CHECK_EQ(actor.player().timelineFrame(), std::uint64_t{7});
    REQUIRE(actor.playAnimation("wave").has_value());
    CHECK(clipName(actor) == "wave_south");
    CHECK_EQ(actor.player().timelineFrame(), std::uint64_t{0});
    CHECK(actor.update(ticks(12)));
    CHECK(actor.playbackStatus() == PlaybackStatus::Finished);
    CHECK_EQ(actor.player().frameIndex(), std::size_t{1}); // Stays on its last frame.
    CHECK(!actor.update(ticks(12)));
    // A finished clip requested again starts over.
    REQUIRE(actor.playAnimation("wave").has_value());
    CHECK(actor.playbackStatus() == PlaybackStatus::Playing);
    actor.restartAnimation();
    CHECK_EQ(actor.player().timelineFrame(), std::uint64_t{0});
}

SCHUIMM_TEST(Actor_AnimationSelectionIdentifiesTheLogicalRequest)
{
    const auto owner = makeActor("hero", heroResource());
    ActorInstance& actor = *owner;
    std::uint64_t selection = actor.animationSelection();
    const auto changed = [&] {
        const bool result = actor.animationSelection() != selection;
        selection = actor.animationSelection();
        return result;
    };
    // A facing change keeps the selection, even when it changes the clip (and the playback).
    const std::uint64_t playback = actor.player().playbackGeneration();
    REQUIRE(actor.setFacing(Facing::West).has_value());
    CHECK(clipName(actor) == "idle_west");
    CHECK(actor.player().playbackGeneration() != playback);
    CHECK(!changed());
    // Another animation is a new selection; the animation that is already playing is not.
    REQUIRE(actor.playAnimation("wave").has_value());
    CHECK(changed());
    REQUIRE(actor.playAnimation("wave").has_value());
    CHECK(!changed());
    REQUIRE(actor.setAnimation("wave", Facing::South).has_value());
    CHECK(!changed());
    // A finished animation played again, an explicit restart and a stop are new requests.
    CHECK(actor.update(ticks(100)));
    REQUIRE(actor.setAnimation("wave", Facing::South).has_value()); // Re-asserting: still finished.
    CHECK(!changed());
    REQUIRE(actor.playAnimation("wave").has_value());
    CHECK(changed());
    actor.restartAnimation();
    CHECK(changed());
    actor.stopAnimation();
    CHECK(changed());
    actor.stopAnimation(); // Already stopped: nothing changes.
    CHECK(!changed());
    // A failed request changes nothing.
    CHECK(!actor.playAnimation("missing").has_value());
    CHECK(!changed());
    REQUIRE(actor.setAnimation("idle", Facing::South).has_value());
    CHECK(changed());
}

SCHUIMM_TEST(Actor_FacingChanges)
{
    const auto actorOwner = makeActor("hero", heroResource());
    ActorInstance& actor = *actorOwner;
    actor.update(ticks(5));
    // A different clip starts from its beginning.
    REQUIRE(actor.setFacing(Facing::West).has_value());
    CHECK(clipName(actor) == "idle_west");
    CHECK(!actor.flipX());
    CHECK_EQ(actor.player().timelineFrame(), std::uint64_t{0});
    actor.update(ticks(13));
    // The same clip, mirrored: playback continues.
    REQUIRE(actor.setFacing(Facing::East).has_value());
    CHECK(clipName(actor) == "idle_west");
    CHECK(actor.flipX());
    CHECK_EQ(actor.player().timelineFrame(), std::uint64_t{13});
    // Pausing survives a facing change that keeps the clip.
    actor.pauseAnimation();
    REQUIRE(actor.setFacing(Facing::West).has_value());
    CHECK(actor.playbackStatus() == PlaybackStatus::Paused);
    actor.resumeAnimation();
    // A direction-independent animation keeps playing across every facing.
    REQUIRE(actor.playAnimation("glow").has_value());
    actor.update(ticks(3));
    for (const Facing facing : allFacings) REQUIRE(actor.setFacing(facing).has_value());
    CHECK_EQ(actor.player().timelineFrame(), std::uint64_t{3});
}

SCHUIMM_TEST(Actor_FailedChangesPreserveTheState)
{
    const auto actorOwner = makeActor("hero", heroResource());
    ActorInstance& actor = *actorOwner;
    REQUIRE(actor.setFacing(Facing::East).has_value());
    actor.update(ticks(4));
    const auto before = [&] {
        return std::make_tuple(actor.facing(), actor.animation(), clipName(actor), actor.flipX(),
                               actor.player().timelineFrame(), actor.playbackStatus());
    };
    const auto state = before();

    const auto unknown = actor.playAnimation("dance");
    REQUIRE(!unknown.has_value());
    CHECK(unknown.error().code == ErrorCode::NotFound);
    CHECK(actor.playAnimation("look_up").error().code == ErrorCode::NotFound); // No clip facing east.
    CHECK(before() == state);

    REQUIRE(actor.setFacing(Facing::North).has_value());
    REQUIRE(actor.playAnimation("look_up").has_value());
    const auto lookUp = before();
    const auto turn = actor.setFacing(Facing::South);
    REQUIRE(!turn.has_value());
    CHECK(contains(turn.error().message, "no clip for facing 'south'"));
    CHECK(before() == lookUp);

    const Vec2 position = actor.position();
    CHECK(actor.setPosition({std::numeric_limits<float>::infinity(), 0}).error().code == ErrorCode::InvalidArgument);
    CHECK(!actor.setPosition({0, 2e6f}).has_value());
    CHECK(actor.position() == position);
    CHECK(!actor.setScale({0.0f, 0.0f}).has_value());
    CHECK(!actor.setScale({-1.0f, -1.0f}).has_value());
    CHECK(!actor.setScale({std::nanf(""), std::nanf("")}).has_value());
    CHECK(!actor.setScale({2000.0f, 2000.0f}).has_value());
    CHECK((actor.scale() == Vec2{1.0f, 1.0f}));
}

SCHUIMM_TEST(Actor_StopPauseResume)
{
    const auto actorOwner = makeActor("hero", heroResource());
    ActorInstance& actor = *actorOwner;
    actor.update(ticks(12));
    actor.pauseAnimation();
    actor.update(ticks(100));
    CHECK_EQ(actor.player().timelineFrame(), std::uint64_t{12});
    actor.resumeAnimation();
    actor.stopAnimation();
    CHECK(actor.playbackStatus() == PlaybackStatus::Stopped);
    CHECK_EQ(actor.player().frameIndex(), std::size_t{0});
    actor.update(ticks(5));
    CHECK_EQ(actor.player().timelineFrame(), std::uint64_t{0});
    // Requesting the stopped clip again starts it.
    REQUIRE(actor.playAnimation("idle").has_value());
    CHECK(actor.playbackStatus() == PlaybackStatus::Playing);
}

SCHUIMM_TEST(Actor_SetAnimationChangesAnimationAndFacingTogether)
{
    // idle has only a south clip, walk only a north one: neither single change can get from
    // idle-south to walk-north.
    const auto resource = decodeActor(R"({ "version": 1, "id": "mover",
      "animation_resources": { "main": "Actors/Hero/hero.anim.json" },
      "animations": {
        "idle": { "south": { "resource": "main", "clip": "idle_south" } },
        "walk": { "north": { "resource": "main", "clip": "idle_north" },
                  "north_west": { "resource": "main", "clip": "idle_north", "flip_x": true } } },
      "default_animation": "idle", "default_facing": "south" })");
    REQUIRE(resource.has_value());
    const auto shared = std::make_shared<const ActorResource>(*resource);
    const auto owner = makeActor("mover", shared);
    ActorInstance& actor = *owner;
    actor.update(ticks(7));
    const auto state = [&] {
        return std::make_tuple(actor.facing(), actor.animation(), clipName(actor), actor.flipX(),
                               actor.player().timelineFrame(), actor.playbackStatus());
    };
    const auto before = state();

    CHECK(!actor.setFacing(Facing::North).has_value());   // idle has no north clip
    CHECK(!actor.playAnimation("walk").has_value());      // walk has no south clip
    CHECK(state() == before);
    CHECK(!actor.setAnimation("walk", Facing::South).has_value());
    CHECK(!actor.setAnimation("run", Facing::North).has_value());
    CHECK(state() == before);

    REQUIRE(actor.setAnimation("walk", Facing::North).has_value());
    CHECK(actor.animation() == "walk");
    CHECK(actor.facing() == Facing::North);
    CHECK(clipName(actor) == "idle_north");
    CHECK_EQ(actor.player().timelineFrame(), std::uint64_t{0}); // A different clip starts over.

    // The same clip, mirrored: continues, even while paused.
    actor.update(ticks(5));
    actor.pauseAnimation();
    REQUIRE(actor.setAnimation("walk", Facing::NorthWest).has_value());
    CHECK(actor.flipX());
    CHECK(actor.playbackStatus() == PlaybackStatus::Paused);
    CHECK_EQ(actor.player().timelineFrame(), std::uint64_t{5});
    actor.resumeAnimation();

    // Back to idle-south in one step.
    REQUIRE(actor.setAnimation("idle", Facing::South).has_value());
    CHECK(clipName(actor) == "idle_south");
    CHECK(!actor.flipX());
}

SCHUIMM_TEST(Actor_SetAnimationDoesNotRestartAFinishedClipButPlayAnimationDoes)
{
    const auto owner = makeActor("hero", heroResource());
    ActorInstance& actor = *owner;
    REQUIRE(actor.playAnimation("wave").has_value());
    CHECK(actor.update(ticks(100)));
    // Re-asserting the same animation (as movement code would) leaves it finished.
    REQUIRE(actor.setAnimation("wave", Facing::South).has_value());
    CHECK(actor.playbackStatus() == PlaybackStatus::Finished);
    REQUIRE(actor.setAnimation("wave", Facing::West).has_value()); // Fallback: the same clip.
    CHECK(actor.playbackStatus() == PlaybackStatus::Finished);
    // "Play this" starts it again.
    REQUIRE(actor.playAnimation("wave").has_value());
    CHECK(actor.playbackStatus() == PlaybackStatus::Playing);
    CHECK_EQ(actor.player().timelineFrame(), std::uint64_t{0});
}

// --- Render state ---

SCHUIMM_TEST(Actor_RenderStatePlacesThePivotOnTheGroundPoint)
{
    const auto actorOwner = makeActor("hero", heroResource(), {100, 200});
    ActorInstance& actor = *actorOwner;
    // Frame 0 of idle_south: source [0, 0, 32, 64], pivot [16, 60].
    ActorRenderState state = actor.renderState();
    CHECK(state.image == AssetPath::parse("Actors/Hero/hero.png").value());
    CHECK(state.source == (RectI{0, 0, 32, 64}));
    CHECK(state.destination == (RectF{84, 140, 32, 64}));
    CHECK(!state.flipX);

    // Frame 1 is larger, with another pivot: the ground point does not move.
    actor.update(ticks(10));
    state = actor.renderState();
    CHECK(state.source == (RectI{32, 0, 40, 72}));
    CHECK(state.destination == (RectF{80, 130, 40, 72}));
    CHECK(state.destination.x + state.pivot.x == 100.0f);
    CHECK(state.destination.y + state.pivot.y == 200.0f);
}

SCHUIMM_TEST(Actor_RenderStateMirroringAndScale)
{
    const auto actorOwner = makeActor("hero", heroResource(), {100, 200});
    ActorInstance& actor = *actorOwner;
    REQUIRE(actor.setFacing(Facing::West).has_value());
    // idle_west frame 0: source [104, 0, 30, 64], pivot [10, 60].
    CHECK(actor.renderState().destination == (RectF{90, 140, 30, 64}));
    REQUIRE(actor.setFacing(Facing::East).has_value());
    // Mirrored: the pivot is 30 - 10 = 20 pixels from the left edge.
    ActorRenderState state = actor.renderState();
    CHECK(state.flipX);
    CHECK(state.destination == (RectF{80, 140, 30, 64}));
    // Scaled about the ground point.
    REQUIRE(actor.setScale({2.0f, 2.0f}).has_value());
    state = actor.renderState();
    CHECK(state.destination == (RectF{60, 80, 60, 128}));
    CHECK(state.destination.x + (30.0f - state.pivot.x) * state.scale.x == 100.0f);
    CHECK(state.destination.y + state.destination.height - (64.0f - state.pivot.y) * state.scale.y == 200.0f);
    // Each axis on its own, about the ground point; the mirrored pivot stays on it.
    REQUIRE(actor.setScale({2.0f, 0.5f}).has_value());
    CHECK(actor.renderState().destination == (RectF{60, 170, 60, 32}));
    REQUIRE(actor.setFacing(Facing::West).has_value());
    CHECK(actor.renderState().destination == (RectF{80, 170, 60, 32}));
    CHECK((actor.effectiveScale() == Vec2{2.0f, 0.5f})); // No perspective here.
}

SCHUIMM_TEST(Actor_RenderingDoesNotAdvancePlayback)
{
    const auto actorOwner = makeActor("hero", heroResource());
    ActorInstance& actor = *actorOwner;
    actor.update(ticks(3));
    const ActorRenderState first = actor.renderState();
    for (int i = 0; i < 10; ++i) {
        const ActorRenderState again = actor.renderState();
        CHECK(again.source == first.source);
        CHECK(again.destination == first.destination);
    }
    CHECK_EQ(actor.player().timelineFrame(), std::uint64_t{3});
}

// --- Rooms with actors ---

namespace {

const char* const heroWithScript = R"({
  "version": 1, "id": "hero", "script": "Actors/Hero/hero.sch",
  "animation_resources": { "main": "Actors/Hero/hero.anim.json" },
  "animations": {
    "idle": { "south": { "resource": "main", "clip": "idle_south" },
              "west": { "resource": "main", "clip": "idle_west" },
              "east": { "resource": "main", "clip": "idle_west", "flip_x": true }, "fallback": "south" },
    "wave": { "south": { "resource": "main", "clip": "wave_south" } },
    "glow": { "any": { "resource": "main", "clip": "glow" } } },
  "default_animation": "idle", "default_facing": "south", "default_scale": 0.5 })";

const char* const hallRoom = R"({
  "version": 1, "id": "hall", "size": { "width": 800, "height": 600 },
  "objects": [ { "id": "door", "position": [700, 300] } ],
  "actors": [
    { "id": "hero", "actor": "Actors/Hero/hero.actor.json", "position": [400, 500] },
    { "id": "guard_01", "actor": "Actors/Hero/hero.actor.json", "position": [200, 450], "facing": "east",
      "animation": "idle", "scale": 0.85 },
    { "id": "guard_02", "actor": "Actors/Hero/hero.actor.json", "position": [600, 450], "facing": "west",
      "visible": false },
    { "id": "door", "actor": "Actors/Hero/hero.actor.json", "position": [700, 300], "animation": "glow" } ] })";

const char* const gardenRoom = R"({
  "version": 1, "id": "garden", "size": { "width": 800, "height": 600 },
  "actors": [ { "id": "hero", "actor": "Actors/Hero/hero.actor.json", "position": [120, 550], "facing": "west" } ] })";

struct ActorRoomFixture {
    std::string root = test::makeScratchDirectory("actors");
    Logger logger{LogLevel::Error};
    script::ScriptHost host{logger};
    // The game program with the hero's actor script (setProgram replaces it).
    std::shared_ptr<const script::Program> program;

    ActorRoomFixture()
    {
        setProgram({});
        writeBytes("Actors/Hero/hero.png", test::opaquePng(256, 128));
        writeBytes("Actors/Hero/glow.png", test::opaquePng(16, 16));
        writeText("Actors/Hero/hero.anim.json", heroAnimation);
        writeText("Actors/Hero/hero.actor.json", heroWithScript);
        writeText("Rooms/Hall.room.json", hallRoom);
        writeText("Rooms/Garden.room.json", gardenRoom);
    }

    void writeText(std::string_view asset, std::string_view text) const { writeBytes(asset, bytesOf(text)); }

    void writeBytes(std::string_view asset, std::span<const std::byte> bytes) const
    {
        const std::string file = path::join(root, asset);
        REQUIRE(fs::createDirectories(path::parent(file)).has_value());
        REQUIRE(fs::writeFile(file, bytes).has_value());
    }

    [[nodiscard]] AssetLocator locator() const { return AssetLocator::create(root).value(); }

    // Compiles the hero's actor script and `more` into the game program, linked with the host.
    void setProgram(std::vector<script::test::FileSpec> more)
    {
        more.push_back({"Actors/Hero/hero.sch", "actor:\n\tvar waves = 0\n\tfunc wave():\n\t\twaves += 1\n",
                        script::ScriptRole::Actor});
        const script::test::Project project = script::test::compileFiles(more);
        if (!project.result.success) std::fprintf(stderr, "%s", project.diagnostics().c_str());
        REQUIRE(project.result.success);
        auto linked = script::Program::link(project.result.module, host.natives(), "game.schb");
        REQUIRE(linked.has_value());
        program = *linked;
    }
};

AssetPath asset(std::string_view text)
{
    return AssetPath::parse(text).value();
}

std::unique_ptr<RoomInstance> instantiate(RoomLibrary& library, script::ScriptHost& host, std::string_view room)
{
    auto loaded = library.load(asset(room));
    if (!loaded) std::fprintf(stderr, "%s\n", loaded.error().message.c_str());
    REQUIRE(loaded.has_value());
    auto instance = RoomInstance::create(*loaded, host);
    if (!instance) std::fprintf(stderr, "%s\n", instance.error().message.c_str());
    REQUIRE(instance.has_value());
    return std::move(*instance);
}

Result<LoadedRoom> loadRoomText(ActorRoomFixture& fixture, RoomLibrary& library, std::string_view text)
{
    fixture.writeText("Rooms/Test.room.json", text);
    library.unloadAll();
    return library.load(asset("Rooms/Test.room.json"));
}

} // namespace

SCHUIMM_TEST(RoomActors_RoomsWithoutActorsAreUnchanged)
{
    const auto version1 = decodeRoomResource(
        bytesOf(R"({ "version": 1, "id": "empty", "size": { "width": 10, "height": 10 } })"), "Empty.room.json");
    REQUIRE(version1.has_value());
    CHECK(version1->actors.empty());
    const auto emptyActors = decodeRoomResource(
        bytesOf(R"({ "version": 1, "id": "empty", "size": { "width": 10, "height": 10 }, "actors": [] })"),
        "Empty.room.json");
    REQUIRE(emptyActors.has_value());
    CHECK(emptyActors->actors.empty());

    ActorRoomFixture fixture;
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    fixture.writeText("Rooms/Empty.room.json", R"({ "version": 1, "id": "empty", "size": { "width": 10, "height": 10 } })");
    const auto instance = instantiate(library, fixture.host, "Rooms/Empty.room.json");
    CHECK(instance->actors().empty());
    CHECK(instance->drawList().items.empty());
    instance->update(1.0);
}

SCHUIMM_TEST(RoomActors_PlacementsAndDefaults)
{
    ActorRoomFixture fixture;
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    const auto loaded = library.load(asset("Rooms/Hall.room.json"));
    REQUIRE(loaded.has_value());
    const auto& placements = loaded->resource->actors;
    REQUIRE(placements.size() == 4);
    CHECK(placements[1].facing == Facing::East);
    CHECK((placements[1].scale == Vec2{0.85f, 0.85f}));
    CHECK(placements[2].visible == false);
    CHECK(!placements[0].facing.has_value());
    REQUIRE(loaded->actors.size() == 4);
    // One shared actor resource for all four placements.
    CHECK(loaded->actors[0] == loaded->actors[3]);
    CHECK(loaded->actors[0]->script == asset("Actors/Hero/hero.sch"));
    CHECK_EQ(library.actors().actorCount(), std::size_t{1});
    CHECK_EQ(library.actors().animationCount(), std::size_t{1});
    CHECK_EQ(library.actors().imageCount(), std::size_t{2});

    const auto room = RoomInstance::create(*loaded, fixture.host).value();
    REQUIRE(room->actors().size() == 4);
    const ActorInstance& hero = room->actors()[0];
    CHECK(hero.id() == "hero");
    CHECK(hero.facing() == Facing::South);   // Resource default.
    CHECK((hero.scale() == Vec2{0.5f, 0.5f}));              // Resource default.
    CHECK(hero.animation() == "idle");        // Resource default.
    CHECK(hero.visible());                    // Runtime default.
    const ActorInstance& guard = room->actors()[1];
    CHECK(guard.facing() == Facing::East);
    CHECK(guard.flipX());
    CHECK((guard.scale() == Vec2{0.85f, 0.85f}));
    CHECK(!room->actors()[2].visible());
    CHECK(room->actors()[3].animation() == "glow");
}

SCHUIMM_TEST(RoomActors_InvalidPlacements)
{
    ActorRoomFixture fixture;
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    const auto errorOf = [&](std::string_view actors) {
        const std::string text =
            concat(R"({ "version": 1, "id": "test", "size": { "width": 100, "height": 100 }, "actors": [ )", actors, " ] }");
        const auto result = loadRoomText(fixture, library, text);
        CHECK(!result.has_value());
        return result.has_value() ? std::string("<valid>") : result.error().message;
    };
    const std::string hero = R"("actor": "Actors/Hero/hero.actor.json", "position": [1, 2])";
    CHECK(contains(errorOf(concat(R"({ "id": "a", )", hero, R"( }, { "id": "a", )", hero, " }")),
                   "Rooms/Test.room.json: actors[1].id: duplicate identifier 'a' (first used by actors[0])"));
    CHECK(contains(errorOf(concat(R"({ "id": "1a", )", hero, " }")), "actors[0].id: invalid identifier '1a'"));
    CHECK(contains(errorOf(R"({ "id": "a", "position": [1, 2] })"), "actors[0].actor: missing required property"));
    CHECK(contains(errorOf(R"({ "id": "a", "actor": "Actors/Hero/hero.actor.json" })"),
                   "actors[0].position: missing required property"));
    CHECK(contains(errorOf(R"({ "id": "a", "actor": "Actors/Hero/hero.actor.json", "position": [1e9, 2] })"),
                   "actors[0].position[0]: coordinate 1000000000.0 is out of range"));
    CHECK(contains(errorOf(concat(R"({ "id": "a", )", hero, R"(, "facing": "up" })")), "actors[0].facing: unknown facing 'up'"));
    CHECK(contains(errorOf(concat(R"({ "id": "a", )", hero, R"(, "scale": 0 })")), "actors[0].scale: must be a number from 0.001 to 1000, found 0"));
    CHECK(contains(errorOf(concat(R"({ "id": "a", )", hero, R"(, "scale": 1e-50 })")),
                   "actors[0].scale: must be a number from 0.001 to 1000, found 1e-50"));
    CHECK(contains(errorOf(concat(R"({ "id": "a", )", hero, R"(, "visible": "no" })")),
                   "actors[0].visible: expected true or false, found a string"));
    CHECK(contains(errorOf(concat(R"({ "id": "a", )", hero, R"(, "colour": "red" })")), "actors[0].colour: unknown property"));
    // Asset references.
    const std::string missing = errorOf(R"({ "id": "a", "actor": "Actors/Nobody/nobody.actor.json", "position": [1, 2] })");
    CHECK(contains(missing, "Rooms/Test.room.json: actors[0].actor: asset 'Actors/Nobody/nobody.actor.json'"));
    // Resolution against the actor resource.
    CHECK(contains(errorOf(concat(R"({ "id": "a", )", hero, R"(, "animation": "dance" })")),
                   "Rooms/Test.room.json: actors[0] ('a'): actor 'hero' has no animation 'dance'"));
    CHECK(contains(errorOf(concat(R"({ "id": "a", )", hero, R"(, "animation": "wave", "facing": "north" })")),
                   "actors[0] ('a'): actor 'hero' animation 'wave' has no clip for facing 'north' and no fallback"));
    // Actors may start outside the room.
    CHECK(loadRoomText(fixture, library,
                       concat(R"({ "version": 1, "id": "test", "size": { "width": 100, "height": 100 }, "actors": [ { "id": "a", "actor": "Actors/Hero/hero.actor.json", "position": [-500, 9000] } ] })"))
              .has_value());
}

SCHUIMM_TEST(RoomActors_BrokenActorResourcesFailTheRoom)
{
    ActorRoomFixture fixture;
    fixture.writeText("Actors/Hero/hero.actor.json", R"({ "version": 1, "id": "hero" })");
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    const auto result = library.load(asset("Rooms/Garden.room.json"));
    REQUIRE(!result.has_value());
    CHECK(contains(result.error().message,
                   "Rooms/Garden.room.json: actors[0] ('hero'): Actors/Hero/hero.actor.json: animation_resources: missing required property"));
    // Its script not in the program, or an image missing.
    fixture.writeText("Actors/Hero/hero.actor.json", heroWithScript);
    RoomLibrary unscripted(locator);
    const auto noScript = unscripted.load(asset("Rooms/Garden.room.json"));
    REQUIRE(!noScript.has_value());
    CHECK(noScript.error().code == ErrorCode::InvalidState);
    CHECK(contains(noScript.error().message,
                   "actors[0] ('hero'): Actors/Hero/hero.actor.json: script 'Actors/Hero/hero.sch' needs the game's program"));
    REQUIRE(fs::remove(path::join(fixture.root, "Actors/Hero/glow.png")).has_value());
    const auto noImage = library.load(asset("Rooms/Garden.room.json"));
    REQUIRE(!noImage.has_value());
    CHECK(contains(noImage.error().message,
                   "Actors/Hero/hero.anim.json: clips.glow.frames[0].image: "));
}

SCHUIMM_TEST(RoomActors_LookupAndHandles)
{
    ActorRoomFixture fixture;
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    const auto room = instantiate(library, fixture.host, "Rooms/Hall.room.json");

    ActorInstance* guard = room->actor("guard_01");
    REQUIRE(guard != nullptr);
    CHECK(room->actor(guard->handle()) == guard);
    CHECK(room->actor("nobody") == nullptr);
    CHECK(room->actor(script::ObjectRef{}) == nullptr);

    // "door" is both an object and an actor: separate kinds, unambiguous lookups.
    const RoomObject* doorObject = room->object("door");
    const ActorInstance* doorActor = room->actor("door");
    REQUIRE(doorObject != nullptr);
    REQUIRE(doorActor != nullptr);
    CHECK(doorObject->handle() != doorActor->handle());
    CHECK(room->object(doorActor->handle()) == nullptr);
    CHECK(room->actor(doorObject->handle()) == nullptr);

    // Handles are unique across all objects and actors.
    std::set<std::uint64_t> handles;
    for (const RoomObject& object : room->objects()) handles.insert(object.handle().id);
    for (const ActorInstance& actor : room->actors()) handles.insert(actor.handle().id);
    CHECK_EQ(handles.size(), room->objects().size() + room->actors().size());
    CHECK(handles.count(0) == 0);
}

SCHUIMM_TEST(RoomActors_ActorsCannotBeMovedOutAndObjectsOnlyCopied)
{
    static_assert(!std::is_move_constructible_v<ActorInstance>);
    ActorRoomFixture fixture;
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    const auto room = instantiate(library, fixture.host, "Rooms/Hall.room.json");

    // Actors stay where they are: stable addresses, reachable through the view.
    const ActorInstance* hero = room->actor("hero");
    CHECK(&room->actors()[0] == hero);
    CHECK_EQ(room->actors().size(), std::size_t{4});

    // "Moving" a room object out copies it: the room's object keeps its state.
    RoomObject& door = room->objects()[0];
    door.flags["open"] = true;
    const RoomObject taken = std::move(room->objects()[0]);
    CHECK(taken.flags.at("open"));
    CHECK(door.flags.count("open") == 1);
    CHECK(door.handle() == taken.handle());
    CHECK(room->object(door.handle()) == &door);
}

SCHUIMM_TEST(RoomActors_RecreatingARoomStartsFromItsPlacements)
{
    ActorRoomFixture fixture;
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);

    auto hall = instantiate(library, fixture.host, "Rooms/Hall.room.json");
    ActorInstance* hero = hall->actor("hero");
    REQUIRE(hero != nullptr);
    const script::ObjectRef oldHero = hero->handle();
    const script::ObjectRef oldDoor = hall->object("door")->handle();
    const auto sharedActor = hero->sharedResource();
    // Change everything a visit can change.
    REQUIRE(hero->setPosition({1, 1}).has_value());
    REQUIRE(hero->setFacing(Facing::West).has_value());
    REQUIRE(hero->setScale({3.0f, 3.0f}).has_value());
    hero->setVisible(false);
    REQUIRE(hero->playAnimation("glow").has_value());
    hall->update(0.5);

    // Leave: the room (and its actors) is destroyed before the next one is created.
    std::weak_ptr<const RoomResource> hallResource = hall->sharedResource();
    hall.reset();
    auto garden = instantiate(library, fixture.host, "Rooms/Garden.room.json");
    ActorInstance* gardenHero = garden->actor("hero");
    REQUIRE(gardenHero != nullptr);
    // The same textual id and resource in another room: another instance.
    CHECK(gardenHero->handle() != oldHero);
    CHECK(gardenHero->sharedResource() == sharedActor);
    CHECK(gardenHero->position() == (Vec2{120, 550}));
    CHECK(gardenHero->facing() == Facing::West);
    CHECK(garden->actor(oldHero) == nullptr);
    garden.reset();

    // Back to the hall: fresh actors from the authored placements, nothing retained.
    hall = instantiate(library, fixture.host, "Rooms/Hall.room.json");
    hero = hall->actor("hero");
    REQUIRE(hero != nullptr);
    CHECK(hero->handle() != oldHero);
    CHECK(hall->actor(oldHero) == nullptr);
    CHECK(hall->object(oldDoor) == nullptr);
    CHECK(hero->position() == (Vec2{400, 500}));
    CHECK(hero->facing() == Facing::South);
    CHECK((hero->scale() == Vec2{0.5f, 0.5f}));
    CHECK(hero->visible());
    CHECK(hero->animation() == "idle");
    CHECK_EQ(hero->player().timelineFrame(), std::uint64_t{0});
    // The immutable resources were reused, not reloaded.
    CHECK(hero->sharedResource() == sharedActor);
    CHECK(hall->sharedResource() == hallResource.lock());
    CHECK_EQ(library.actors().actorCount(), std::size_t{1});
}

SCHUIMM_TEST(RoomActors_DestroyingARoomReleasesItsActors)
{
    ActorRoomFixture fixture;
    const AssetLocator locator = fixture.locator();
    std::weak_ptr<const ActorResource> actorResource;
    {
        RoomLibrary library(locator, fixture.program);
        auto hall = instantiate(library, fixture.host, "Rooms/Hall.room.json");
        actorResource = hall->actors()[0].sharedResource();
        library.unloadAll();
        CHECK(!actorResource.expired()); // The room's actors keep it alive.
        hall.reset();
        CHECK(actorResource.expired()); // Released with the actors.
    }
}

SCHUIMM_TEST(RoomActors_FailedActorCreationPublishesNoRoom)
{
    ActorRoomFixture fixture;
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    auto loaded = library.load(asset("Rooms/Hall.room.json")).value();

    LoadedRoom missingActors = loaded;
    missingActors.actors.pop_back();
    const auto mismatch = RoomInstance::create(missingActors, fixture.host);
    REQUIRE(!mismatch.has_value());
    CHECK(contains(mismatch.error().message, "room 'hall': 4 actor placements but 3 actor resources"));

    RoomResource broken = *loaded.resource;
    broken.actors[2].animation = "dance";
    LoadedRoom brokenRoom = loaded;
    brokenRoom.resource = std::make_shared<const RoomResource>(broken);
    const auto failed = RoomInstance::create(brokenRoom, fixture.host);
    REQUIRE(!failed.has_value());
    CHECK(contains(failed.error().message, "room 'hall': actors[2] ('guard_02'): actor 'hero' has no animation 'dance'"));

    LoadedRoom nullActor = loaded;
    nullActor.actors[1] = nullptr;
    CHECK(!RoomInstance::create(nullActor, fixture.host).has_value());
}

SCHUIMM_TEST(RoomActors_ActorsDoNotSatisfyObjectLinking)
{
    ActorRoomFixture fixture;
    // The script declares "hero", which the room has only as an actor.
    fixture.setProgram({{"Rooms/Hall.sch", "object hero:\n\tfunc look_at():\n\t\tprint(\"me\")\n", script::ScriptRole::Room}});
    fixture.writeText("Rooms/Garden.room.json", R"({
      "version": 1, "id": "garden", "size": { "width": 800, "height": 600 }, "script": "Rooms/Hall.sch",
      "actors": [ { "id": "hero", "actor": "Actors/Hero/hero.actor.json", "position": [120, 550] } ] })");
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    const auto result = library.load(asset("Rooms/Garden.room.json"));
    REQUIRE(!result.has_value());
    CHECK(contains(result.error().message, "declares object 'hero', which room 'garden' does not define"));
}

SCHUIMM_TEST(RoomActors_UpdateAdvancesEveryActorByTheSameTicks)
{
    ActorRoomFixture fixture;
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    const auto room = instantiate(library, fixture.host, "Rooms/Hall.room.json");
    for (int i = 0; i < 7; ++i) room->update(1.0 / 60.0);
    // guard_02 is invisible but animates all the same.
    for (const ActorInstance& actor : room->actors()) {
        CHECK_EQ(actor.player().timelineFrame(), actor.animation() == "glow" ? std::uint64_t{2} : std::uint64_t{7});
    }
    // Fractions of a tick carry over between updates.
    room->update(0.5 / 60.0);
    CHECK_EQ(room->actors()[0].player().timelineFrame(), std::uint64_t{7});
    room->update(0.6 / 60.0);
    CHECK_EQ(room->actors()[0].player().timelineFrame(), std::uint64_t{8});
}

SCHUIMM_TEST(RoomActors_DrawListIsSortedAndSkipsInvisibleActors)
{
    ActorRoomFixture fixture;
    const AssetLocator locator = fixture.locator();
    RoomLibrary library(locator, fixture.program);
    const auto room = instantiate(library, fixture.host, "Rooms/Hall.room.json");
    // y: hero 500, guard_01 450, guard_02 450 (invisible), door 300. The door object has no sprite.
    RoomDrawList list = room->drawList();
    auto& items = list.items;
    REQUIRE(items.size() == 3);
    for (const RoomDrawItem& item : items) CHECK(item.kind == RoomDrawKind::Actor);
    CHECK_EQ(items[0].index, std::size_t{3});
    CHECK_EQ(items[1].index, std::size_t{1});
    CHECK_EQ(items[2].index, std::size_t{0});
    CHECK(items[2].depth == 500.0f);

    // Equal depths keep placement order.
    room->actors()[2].setVisible(true);
    list = room->drawList();
    REQUIRE(items.size() == 4);
    CHECK_EQ(items[1].index, std::size_t{1});
    CHECK_EQ(items[2].index, std::size_t{2});

    // Moving an actor changes the order; drawing twice changes nothing.
    REQUIRE(room->actors()[3].setPosition({700, 599}).has_value());
    const RoomDrawList first = room->drawList();
    const RoomDrawList second = room->drawList();
    CHECK_EQ(first.items.back().index, std::size_t{3});
    REQUIRE(first.items.size() == second.items.size());
    for (std::size_t i = 0; i < first.items.size(); ++i) {
        CHECK_EQ(first.items[i].sequence, second.items[i].sequence);
        CHECK(first.items[i].sprite->source == second.items[i].sprite->source);
        CHECK(first.items[i].sprite->destination == second.items[i].sprite->destination);
    }
    CHECK_EQ(room->actors()[0].player().timelineFrame(), std::uint64_t{0});
}

// --- The ActorDemo's authored content ---

namespace {

void copyTree(const std::string& from, const std::string& to)
{
    REQUIRE(fs::createDirectories(to).has_value());
    const auto entries = fs::listDirectory(from);
    REQUIRE(entries.has_value());
    for (const fs::DirectoryEntry& entry : *entries) {
        const std::string source = path::join(from, entry.name);
        const std::string target = path::join(to, entry.name);
        if (entry.type == fs::FileType::Directory) {
            copyTree(source, target);
        } else if (entry.type == fs::FileType::Regular) {
            const auto bytes = fs::readFile(source);
            REQUIRE(bytes.has_value());
            REQUIRE(fs::writeFile(target, *bytes).has_value());
        }
    }
}

} // namespace

SCHUIMM_TEST(RoomActors_DemoRoomsAreValid)
{
    // A copy of the demo's assets and its game, compiled by the game build. The program links
    // against stand-ins for the adventure natives: the room layer does not run them here.
    const std::string root = test::makeScratchDirectory("actordemo");
    copyTree(SCHUIMM_ACTOR_DEMO_ASSET_DIR, root);
    Logger logger{LogLevel::Error};
    script::ScriptHost host{logger};
    std::unordered_map<std::string, script::NativeImplementation> standIns;
    for (const script::NativeDeclaration& declaration : adventure::adventureInterface().functions) {
        standIns[declaration.name] = [](script::NativeContext&, std::span<const script::Value>) {
            return script::NativeResult::error("not available in this test");
        };
    }
    REQUIRE(host.natives().bind(adventure::adventureInterface(), std::move(standIns)).has_value());
    // The authored identifiers resolve to null references: no entity exists for these stand-ins.
    for (const script::ScriptType type : {script::ScriptType::Actor, script::ScriptType::Object, script::ScriptType::Item,
                                          script::ScriptType::Interface, script::ScriptType::Room,
                                          script::ScriptType::Layer}) {
        script::ExternalResolver resolver;
        resolver.slot = [](std::string_view) -> Result<std::uint32_t> { return 0u; };
        resolver.load = [type](std::uint32_t) { return script::Program::nullValue(type); };
        REQUIRE(host.natives().bindExternals(type, std::move(resolver)).has_value());
    }
    auto build = adventure::compileGame(AssetLocator::create(root).value(), AssetPath::parse("ActorDemo.game.json").value());
    REQUIRE(build.has_value());
    if (!(*build)->result.success) std::fprintf(stderr, "%s", script::formatDiagnostics((*build)->result).c_str());
    REQUIRE((*build)->result.success);
    auto program = script::Program::load(script::writeBytecode((*build)->result.module).value(), host.natives(), "game.schb");
    REQUIRE(program.has_value());
    const AssetLocator locator = AssetLocator::create(root).value();
    RoomLibrary library(locator, *program);
    auto hall = instantiate(library, host, "Rooms/Hall.room.json");
    CHECK_EQ(hall->actors().size(), std::size_t{8});
    CHECK(hall->actor("puppet")->isRigged());
    // The striders differ only in preserve_phase; the puppet talks on a channel of its own.
    CHECK(hall->actor("strider")->resource().animations.at("walk").preservePhase);
    CHECK(!hall->actor("strider_plain")->resource().animations.at("walk").preservePhase);
    CHECK(hall->actor("puppet")->resource().speech.channel == "speech");
    const script::ObjectRef hallHero = hall->actor("visitor")->handle();
    hall.reset();
    auto garden = instantiate(library, host, "Rooms/Garden.room.json");
    CHECK_EQ(garden->actors().size(), std::size_t{3});
    // The same actor resource and instance id in both rooms (a recurring actor); separate instances.
    CHECK(garden->actor("visitor")->handle() != hallHero);
    CHECK(garden->actor("visitor")->resource().id == "walker");
    CHECK(!garden->actor("lamp")->visible());
    CHECK_EQ(library.actors().actorCount(), std::size_t{5});
    // The walker's, the lamp's and the striders' animations and the garden door's; their images
    // (walker, two lamps, strider, door), the puppet's two pages and the two rooms' backgrounds;
    // the puppet's rig and its eleven clips.
    CHECK_EQ(library.actors().animationCount(), std::size_t{4});
    CHECK_EQ(library.actors().imageCount(), std::size_t{9});
    CHECK_EQ(library.actors().rigCount(), std::size_t{1});
    CHECK_EQ(library.actors().keyframeClipCount(), std::size_t{11});
    // Every directional combination the demo uses resolves.
    ActorInstance& hero = *garden->actor("visitor");
    for (const Facing facing : allFacings) CHECK(hero.setFacing(facing).has_value());
    CHECK(hero.playAnimation("wave").has_value());
}

SCHUIMM_TEST(ActorLoader_InteractionPointsAreIndependentForAllEightFacings)
{
    const auto decoded = decodeActor(actorWith(R"("interaction": {
        "north": {"offset": [1, -1]}, "north_east": {"offset": [2, -2]},
        "east": {"offset": [3, -3]}, "south_east": {"offset": [4, -4]},
        "south": {"offset": [5, -5]}, "south_west": {"offset": [6, -6]},
        "west": {"offset": [7, -7]}, "north_west": {"offset": [8, -8], "direction": "south_east"}
    })"));
    REQUIRE(decoded.has_value());
    for (const Facing facing : allFacings) {
        const auto index = facingIndex(facing);
        const auto x = static_cast<float>(index + 1);
        CHECK(decoded->interaction[index].offset == (Vec2{x, -x}));
    }
    CHECK(decoded->interaction[facingIndex(Facing::NorthWest)].direction == Facing::SouthEast);

    const auto partial = decodeActor(actorWith(R"("interaction": {"north": {"direction": "south"}, "west": {}})"));
    REQUIRE(partial.has_value());
    CHECK(!partial->interaction[facingIndex(Facing::North)].offset);
    CHECK(partial->interaction[facingIndex(Facing::North)].direction == Facing::South);
    CHECK(partial->interaction[facingIndex(Facing::West)] == InteractionPoint{});
    CHECK(partial->interaction[facingIndex(Facing::East)] == InteractionPoint{});

    CHECK_ACTOR_ERROR(actorWith(R"("interaction": {"any": {"offset": [1, 2]}})"),
                      ErrorCode::InvalidData, "interaction.any: unknown facing 'any'");
    CHECK_ACTOR_ERROR(actorWith(R"("interaction": {"west": {"direction": "up"}})"),
                      ErrorCode::InvalidData, "interaction.west.direction: unknown facing 'up'");
    CHECK_ACTOR_ERROR(actorWith(R"("interaction": {"west": {"offset": [1e9, 0]}})"),
                      ErrorCode::InvalidData, "interaction.west.offset[0]:");
    CHECK_ACTOR_ERROR(actorWith(R"("interaction": {"west": {"event": "use"}})"),
                      ErrorCode::InvalidData, "interaction.west.event: unknown property");
}

SCHUIMM_TEST(ActorLoader_ReadsSpeechStyles)
{
    const auto decoded = decodeActor(actorWith(R"("speech": {"color": "#FFFF80", "font": "speech", "outline_color": "#000000C0",
        "outline_width": 3, "offset": [0, -180], "animation": "idle"})"));
    REQUIRE(decoded.has_value());
    CHECK(decoded->speech.color == std::optional<std::uint32_t>(0xFFFF80FF));
    CHECK(decoded->speech.outlineColor == std::optional<std::uint32_t>(0x000000C0));
    CHECK(decoded->speech.outlineWidth == std::optional<int>(3));
    CHECK(decoded->speech.offset == std::optional<Vec2>(Vec2{0, -180}));
    CHECK(decoded->speech.font == std::optional<std::string>("speech"));
    CHECK(decoded->speech.animation == std::optional<std::string>("idle"));
    // Without "speech": nothing set, everything from the game.
    CHECK(decodeActor(heroActor)->speech == SpeechStyle{});
    const auto fails = [](std::string_view fragment, std::string_view message) {
        const auto result = decodeActor(actorWith(fragment));
        if (result) return false;
        if (!result.error().message.contains(message)) {
            std::fprintf(stderr, "  got: %s\n", result.error().message.c_str());
            return false;
        }
        return true;
    };
    CHECK(fails(R"("speech": {"animation": "talk"})", "speech.animation: no animation 'talk'"));
    CHECK(fails(R"("speech": {"color": "yellow"})", "speech.color: 'yellow' is not a colour"));
    CHECK(fails(R"("speech": {"outline_width": 99})", "speech.outline_width:"));
    CHECK(fails(R"("speech": {"offset": [0]})", "speech.offset"));
    CHECK(fails(R"("speech": {"size": 3})", "speech.size: unknown property"));
    // The channel of the talking animation: base by default, "base" or a declared channel.
    CHECK(decoded->speech.channel == std::nullopt);
    const auto onChannel = decodeActor(actorWith(R"("channels": ["face"], "speech": {"animation": "wave", "channel": "face"})"));
    REQUIRE(onChannel.has_value());
    CHECK(onChannel->speech.channel == std::optional<std::string>("face"));
    const auto onBase = decodeActor(actorWith(R"("speech": {"animation": "wave", "channel": "base"})"));
    REQUIRE(onBase.has_value());
    CHECK(onBase->speech.channel == std::optional<std::string>("base"));
    CHECK(fails(R"("speech": {"animation": "wave", "channel": "face"})",
                "speech.channel: no animation channel 'face' (declare it in \"channels\", or use \"base\")"));
    CHECK(fails(R"("speech": {"channel": "base"})", "speech.channel: a speech channel needs a speech animation"));
    CHECK(fails(R"("speech": {"animation": "wave", "channel": 3})", "speech.channel"));
}

// --- Playback channels (AnimationChannels.h) ---

namespace {

// The hero with a gesture and a face channel; wave releases when it finishes.
std::shared_ptr<const ActorResource> channelHero()
{
    std::string text = actorReplacing(R"("wave": { "south": { "resource": "main", "clip": "wave_south" }, "fallback": "south" })",
                                      R"("wave": { "on_finish": "release", "south": { "resource": "main", "clip": "wave_south" },
                                                   "fallback": "south" },
    "bow": { "any": { "resource": "main", "clip": "wave_south" } })");
    text.insert(text.find("\"version\": 1,") + 13, R"(
  "channels": ["gesture", "face"],)");
    auto decoded = decodeActor(text);
    if (!decoded) std::fprintf(stderr, "%s\n", decoded.error().message.c_str());
    REQUIRE(decoded.has_value());
    return std::make_shared<const ActorResource>(std::move(*decoded));
}

// The source rectangle of the sprite the actor shows.
RectI shownSource(const ActorInstance& actor)
{
    const auto shown = actor.channels().shown();
    REQUIRE(shown.has_value());
    return shown->sprite->source;
}

} // namespace

SCHUIMM_TEST(ActorAnimation_PreservePhaseIsAnOptionalBoolean)
{
    const auto text = [](std::string_view value) {
        return actorReplacing(R"("glow": { "any")", concat(R"("glow": { "preserve_phase": )", value, R"(, "any")"));
    };
    const auto with = [&](std::string_view value) { return decodeActor(text(value)); };
    const auto yes = with("true");
    REQUIRE(yes.has_value());
    CHECK(yes->animations.at("glow").preservePhase);
    CHECK(!yes->animations.at("wave").preservePhase); // Off unless asked for.
    CHECK(!with("false")->animations.at("glow").preservePhase);
    // Next to directional clips, and resolved with every clip of the animation.
    const auto directional = decodeActor(actorReplacing(R"("wave": { "south")", R"("wave": { "preserve_phase": true, "south")"));
    REQUIRE(directional.has_value());
    const auto resolved = directional->resolve("wave", Facing::North);
    REQUIRE(resolved.has_value());
    CHECK(resolved->preservePhase);
    CHECK_ACTOR_ERROR(text("1"), ErrorCode::InvalidData, "animations.glow.preserve_phase: expected true or false");
    CHECK_ACTOR_ERROR(text(R"("yes")"), ErrorCode::InvalidData, "animations.glow.preserve_phase: expected true or false");
}

SCHUIMM_TEST(ActorChannels_AreDeclaredAndChecked)
{
    const auto hero = channelHero();
    CHECK(hero->channels == (std::vector<std::string>{"gesture", "face"}));
    CHECK(hero->animations.at("wave").end == AnimationEnd::Release);
    CHECK(hero->animations.at("bow").end == AnimationEnd::Hold);
    const auto actor = makeActor("hero", hero);
    REQUIRE(actor->channels().size() == 3);
    CHECK_EQ(actor->channels().channel(0).name, std::string("base"));
    CHECK_EQ(actor->channels().channel(2).name, std::string("face"));
    CHECK(actor->channels().channel(1).animation.empty());
    CHECK(!actor->channels().channel(1).player.hasClip());

    CHECK_ACTOR_ERROR(actorWith(R"("channels": ["base"])"), ErrorCode::InvalidData,
                      "channels[0]: 'base' is always there: do not declare it");
    CHECK_ACTOR_ERROR(actorWith(R"("channels": ["gesture", "gesture"])"), ErrorCode::InvalidData,
                      "channels[1]: channel 'gesture' is declared twice");
    CHECK_ACTOR_ERROR(actorWith(R"("channels": ["2nd"])"), ErrorCode::InvalidData, "channels[0]: invalid channel name '2nd'");
    CHECK_ACTOR_ERROR(actorWith(R"("channels": "gesture")"), ErrorCode::InvalidData, "channels");
    CHECK_ACTOR_ERROR(actorWith(R"("channels": ["a","b","c","d","e","f","g","h","i","j","k","l","m","n","o","p"])"),
                      ErrorCode::InvalidData, "at most 15 channels besides base, found 16");
    CHECK_ACTOR_ERROR(actorReplacing(R"("glow": { "any")", R"("glow": { "on_finish": "fade", "any")"), ErrorCode::InvalidData,
                      "animations.glow.on_finish: unknown completion 'fade' (expected \"hold\" or \"release\")");
    // Unknown channels are errors, and nothing changes.
    ActorInstance& a = *actor;
    const auto played = a.playAnimation("wave", "gesturre");
    REQUIRE(!played.has_value());
    CHECK(played.error().code == ErrorCode::NotFound);
    CHECK(contains(played.error().message, "actor 'hero' has no animation channel 'gesturre'"));
    CHECK(!a.stopAnimation("x").has_value());
    CHECK(!a.pauseAnimation("x").has_value());
    CHECK(!a.resumeAnimation("x").has_value());
    CHECK(!a.restartAnimation("x").has_value());
    CHECK(a.playAnimation("wave", "base").has_value()); // base by name.
    CHECK_EQ(a.animation(), std::string("wave"));
}

SCHUIMM_TEST(ActorChannels_TheLatestStartedChannelIsShown)
{
    const auto owner = makeActor("hero", channelHero());
    ActorInstance& actor = *owner;
    const RectI idle0{0, 0, 32, 64};
    const RectI wave0{0, 64, 48, 64};
    const RectI glow{0, 0, 16, 16};
    CHECK(shownSource(actor) == idle0);
    actor.update(ticks(3));
    REQUIRE(actor.playAnimation("bow", "gesture").has_value());
    CHECK(shownSource(actor) == wave0);
    // base goes on underneath: its own timeline, not shown.
    actor.update(ticks(4));
    CHECK_EQ(actor.player().timelineFrame(), std::uint64_t{7});
    CHECK_EQ(actor.channels().channel(1).player.timelineFrame(), std::uint64_t{4});
    CHECK_EQ(actor.animation(), std::string("idle"));
    // Requesting base's current animation again is a no-op: no new precedence.
    REQUIRE(actor.playAnimation("idle").has_value());
    CHECK(shownSource(actor) == wave0);
    // Pausing and resuming keep precedence.
    actor.pauseAnimation();
    actor.resumeAnimation();
    REQUIRE(actor.pauseAnimation("gesture").has_value());
    REQUIRE(actor.resumeAnimation("gesture").has_value());
    CHECK(shownSource(actor) == wave0);
    // A new request on base takes the newest precedence and wins.
    REQUIRE(actor.playAnimation("glow").has_value());
    CHECK(shownSource(actor) == glow);
    CHECK(actor.channels().channel(1).player.status() == PlaybackStatus::Playing); // Still playing, not shown.
    // Restarting gesture makes it the latest again.
    REQUIRE(actor.restartAnimation("gesture").has_value());
    CHECK(shownSource(actor) == wave0);
    // bow holds its last frame when it finishes, and still wins.
    actor.update(ticks(12));
    CHECK(actor.channels().channel(1).player.status() == PlaybackStatus::Finished);
    CHECK((shownSource(actor) == RectI{48, 64, 48, 64}));
    // Stopping removes the channel's contribution: base shows again.
    REQUIRE(actor.stopAnimation("gesture").has_value());
    CHECK(shownSource(actor) == glow);
    // A stopped base with nothing else contributing shows the first frame of its clip, as ever.
    actor.stopAnimation();
    CHECK(shownSource(actor) == glow);
    REQUIRE(actor.playAnimation("idle").has_value());
    CHECK(shownSource(actor) == idle0);
}

SCHUIMM_TEST(ActorChannels_ReleaseStopsContributingWhenFinished)
{
    const auto owner = makeActor("hero", channelHero());
    ActorInstance& actor = *owner;
    REQUIRE(actor.playAnimation("wave", "face").has_value());
    CHECK((shownSource(actor) == RectI{0, 64, 48, 64}));
    const std::uint64_t generation = actor.channels().channel(2).player.playbackGeneration();
    CHECK(actor.update(ticks(12)));
    // Finished (an operation waiting for it completes) and released: base shows again.
    CHECK(actor.channels().channel(2).player.status() == PlaybackStatus::Finished);
    CHECK_EQ(actor.channels().channel(2).player.playbackGeneration(), generation);
    CHECK(!actor.channels().contributes(2));
    CHECK((shownSource(actor) == RectI{32, 0, 40, 72})); // base's idle, 12 frames in.
    // Played again, it starts over and is the latest.
    REQUIRE(actor.playAnimation("wave", "face").has_value());
    CHECK((shownSource(actor) == RectI{0, 64, 48, 64}));
}

SCHUIMM_TEST(ActorChannels_TurningKeepsTheirPlaybacks)
{
    const auto owner = makeActor("hero", channelHero());
    ActorInstance& actor = *owner;
    REQUIRE(actor.playAnimation("idle", "gesture").has_value());
    actor.update(ticks(7));
    const std::uint64_t generation = actor.channels().channel(1).player.playbackGeneration();
    const std::uint64_t precedence = actor.channels().channel(1).precedence;
    // Turning re-resolves every channel: the same playback goes on, at the same position, on the
    // facing's clip, with its mirroring; it is not a request, so precedence stays.
    REQUIRE(actor.setFacing(Facing::East).has_value());
    const auto& gesture = actor.channels().channel(1);
    CHECK_EQ(gesture.player.clip().clip().name, std::string("idle_west"));
    CHECK_EQ(gesture.player.playbackGeneration(), generation);
    CHECK_EQ(gesture.player.timelineFrame(), std::uint64_t{7});
    CHECK(gesture.flipX);
    CHECK_EQ(gesture.precedence, precedence);
    CHECK(actor.flipX());
    // A position past the new clip's end wraps on a looping clip.
    actor.update(ticks(15)); // 22 of idle_west's 20 frames: wrapped to 2.
    CHECK_EQ(gesture.player.timelineFrame(), std::uint64_t{2});
    REQUIRE(actor.setFacing(Facing::North).has_value()); // idle_north: 20 frames.
    CHECK_EQ(gesture.player.timelineFrame(), std::uint64_t{2});
    // An animation without a clip for the new facing stops on its channel; turning never fails.
    REQUIRE(actor.playAnimation("look_up", "face").has_value());
    REQUIRE(actor.setFacing(Facing::South).has_value());
    const auto& face = actor.channels().channel(2);
    CHECK(!face.player.hasClip());
    CHECK(face.player.status() == PlaybackStatus::Stopped);
    CHECK_EQ(face.animation, std::string("look_up"));
    // Turning back finds its clip again, stopped (it is not replayed by turning).
    REQUIRE(actor.setFacing(Facing::North).has_value());
    CHECK(face.player.hasClip());
    CHECK(face.player.status() == PlaybackStatus::Stopped);
    // A finished playback stays finished when the new clip does not loop.
    REQUIRE(actor.setFacing(Facing::South).has_value());
    REQUIRE(actor.playAnimation("bow", "face").has_value());
    actor.update(ticks(12));
    REQUIRE(face.player.status() == PlaybackStatus::Finished);
    REQUIRE(actor.setFacing(Facing::West).has_value()); // bow is "any": the same clip.
    CHECK(face.player.status() == PlaybackStatus::Finished);
}

// Sprite artwork is drawn by one channel at a time, so the channel whose sprite is shown also
// decides its mirroring (unlike a rig, where only base does: RiggedActorTests).
SCHUIMM_TEST(ActorChannels_TheShownChannelMirrorsSpriteArtwork)
{
    const auto owner = makeActor("hero", channelHero());
    ActorInstance& actor = *owner;
    REQUIRE(actor.setFacing(Facing::East).has_value());
    REQUIRE(actor.playAnimation("bow").has_value()); // Base: "any", not mirrored.
    CHECK(!actor.flipX());
    REQUIRE(actor.playAnimation("idle", "gesture").has_value()); // East: idle_west mirrored.
    CHECK(actor.flipX());
    REQUIRE(actor.channels().shown().has_value());
    CHECK(actor.channels().shown()->flipX);
    REQUIRE(actor.stopAnimation("gesture").has_value());
    CHECK(!actor.flipX());
}

SCHUIMM_TEST(ActorChannels_StateRoundTripsAndIsValidated)
{
    const auto hero = channelHero();
    const auto owner = makeActor("hero", hero);
    ActorInstance& actor = *owner;
    REQUIRE(actor.playAnimation("bow", "gesture").has_value());
    actor.update(ticks(5));
    REQUIRE(actor.playAnimation("wave", "face").has_value());
    REQUIRE(actor.pauseAnimation("face").has_value());
    const ActorInstance::State state = actor.captureState();
    REQUIRE(state.channels.channels.size() == 3);
    CHECK_EQ(state.channels.channels[1].name, std::string("gesture"));
    CHECK(state.channels.channels[2].end == AnimationEnd::Release);

    const auto copyOwner = makeActor("hero", hero);
    ActorInstance& copy = *copyOwner;
    REQUIRE(copy.restoreState(state).has_value());
    CHECK(copy.captureState().channels == state.channels);
    CHECK(shownSource(copy) == shownSource(actor));
    // Played on in step.
    actor.update(ticks(3));
    copy.update(ticks(3));
    CHECK(copy.captureState().channels == actor.captureState().channels);

    const auto rejects = [&](std::string_view message, const std::function<void(ActorInstance::State&)>& corrupt) {
        ActorInstance::State bad = state;
        corrupt(bad);
        const auto fresh = makeActor("hero", hero);
        const AnimationChannels::State before = fresh->captureState().channels;
        const Status status = fresh->restoreState(bad);
        CHECK(!status.has_value());
        if (!status) {
            CHECK(status.error().code == ErrorCode::InvalidData);
            CHECK(contains(status.error().message, message));
        }
        CHECK(fresh->captureState().channels == before);
    };
    rejects("animation channels saved", [](auto& s) { s.channels.channels.pop_back(); });
    rejects("saved as 'gestures'", [](auto& s) { s.channels.channels[1].name = "gestures"; });
    rejects("same precedence", [](auto& s) { s.channels.channels[2].precedence = s.channels.channels[1].precedence; });
    rejects("beyond the counter", [](auto& s) { s.channels.nextPrecedence = s.channels.channels[2].precedence; });
    rejects("completion behaviour does not match", [](auto& s) { s.channels.channels[1].end = AnimationEnd::Release; });
    rejects("no animation 'dance'", [](auto& s) { s.channels.channels[1].animation = "dance"; });
    rejects("does not fit its clip", [](auto& s) { s.channels.channels[1].playback.position = 13 * animation::timelineUnitsPerFrame; });
    rejects("never started", [](auto& s) { s.channels.channels[2].precedence = 0; });
    rejects("without an animation", [](auto& s) { s.channels.channels[2].animation.clear(); });
}

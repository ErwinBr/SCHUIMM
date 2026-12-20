// Compiled actors (Room/ActorRecords.h), items and game definitions (GameRecords.h): every
// authored one decodes from its record to what the JSON loader returns (an actor's references
// resolved again, its rig's clips bound again), writing is deterministic, and damaged, foreign or
// invalid records are rejected with the field.

#include "TestFramework.h"

#include "Adventure/GameRecords.h"
#include "Adventure/GameResource.h"
#include "Adventure/ItemResource.h"
#include "CompiledRecordChecks.h"
#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/AssetLocator.h"
#include "Room/ActorLibrary.h"
#include "Room/ActorRecords.h"
#include "Room/ActorResourceLoader.h"

#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace schuimm;
using namespace schuimm::adventure;

namespace {

AssetPath pathOf(std::string_view text) { return AssetPath::parse(text).value(); }

// The ActorDemo assets through the JSON loaders; the resolvers are the library's.
struct DemoAssets {
    AssetLocator locator = AssetLocator::create(SCHUIMM_ACTOR_DEMO_ASSET_DIR).value();
    room::ActorLibrary library{locator};
    room::AnimationResolver animations = [this](const AssetPath& p) { return library.loadAnimation(p); };
    room::RigResolvers rigs{[this](const AssetPath& p) { return library.loadRig(p); },
                            [this](const AssetPath& p) { return library.loadKeyframeClip(p); }};

    room::ActorResource actor(std::string_view path)
    {
        auto loaded = library.load(pathOf(path));
        if (!loaded) std::printf("    %s\n", loaded.error().message.c_str());
        REQUIRE(loaded.has_value());
        return **loaded;
    }
    std::vector<std::byte> bytes(std::string_view path)
    {
        auto read = locator.readBytes(pathOf(path));
        REQUIRE(read.has_value());
        return std::move(*read);
    }
    ItemDefinition item(std::string_view path)
    {
        auto decoded = decodeItemDefinition(bytes(path), path);
        REQUIRE(decoded.has_value());
        return std::move(*decoded);
    }
    GameResource game()
    {
        auto decoded = decodeGameResource(bytes("ActorDemo.game.json"), "ActorDemo.game.json");
        REQUIRE(decoded.has_value());
        return std::move(*decoded);
    }
    auto actorDecoder()
    {
        return [this](std::span<const std::byte> b, std::string_view n) { return room::decodeActorRecord(b, n, animations, rigs); };
    }
};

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

// Two loads of one actor resolve every (animation, facing) to the same clip: the same clip of the
// same animation resource, or the same keyframe clip bound to the rig the same way.
void checkSameResolution(const room::ActorResource& a, const room::ActorResource& b)
{
    CHECK(a.isRigged() == b.isRigged());
    for (const auto& [name, animation] : a.animations) {
        for (const room::Facing facing : room::allFacings) {
            auto left = a.resolve(name, facing);
            auto right = b.resolve(name, facing);
            REQUIRE(left.has_value() == right.has_value());
            if (!left) continue;
            CHECK(left->flipX == right->flipX);
            CHECK(left->end == right->end);
            CHECK(left->preservePhase == right->preservePhase);
            REQUIRE(left->clip.isKeyframes() == right->clip.isKeyframes());
            if (left->clip.isKeyframes()) {
                CHECK(left->clip.bound().clip == right->clip.bound().clip);
                CHECK(left->clip.bound().trackNodes == right->clip.bound().trackNodes);
            } else {
                CHECK(left->clip == right->clip);
            }
        }
    }
    if (a.rig) CHECK_EQ(a.rig->clips.size(), b.rig->clips.size());
}

const auto actorEncoder = [](const room::ActorResource& a) { return room::encodeActorRecord(a); };
const auto itemEncoder = [](const ItemDefinition& i) { return encodeItemRecord(i); };
const auto itemDecoder = [](std::span<const std::byte> b, std::string_view n) { return decodeItemRecord(b, n); };
const auto gameEncoder = [](const GameResource& g) { return encodeGameRecord(g); };
const auto gameDecoder = [](std::span<const std::byte> b, std::string_view n) { return decodeGameRecord(b, n); };

} // namespace

SCHUIMM_TEST(GameRecords_EveryAuthoredActorItemAndGameRoundTrips)
{
    DemoAssets demo;
    std::vector<std::string> actors;
    std::vector<std::string> items;
    findFiles(SCHUIMM_ACTOR_DEMO_ASSET_DIR, {}, ".actor.json", actors);
    findFiles(SCHUIMM_ACTOR_DEMO_ASSET_DIR, {}, ".item.json", items);
    for (const std::string& file : actors) {
        const room::ActorResource json = demo.actor(file);
        const std::vector<std::byte> bytes = room::encodeActorRecord(json);
        auto decoded = demo.actorDecoder()(bytes, file);
        if (!decoded) std::printf("    %s\n", decoded.error().message.c_str());
        REQUIRE(decoded.has_value());
        CHECK(room::encodeActorRecord(*decoded) == bytes);
        CHECK(decoded->id == json.id);
        CHECK(decoded->interaction == json.interaction);
        CHECK(decoded->speech == json.speech);
        CHECK(decoded->movement == json.movement);
        CHECK(decoded->hitArea == json.hitArea);
        checkSameResolution(json, *decoded);
    }
    for (const std::string& file : items) {
        const ItemDefinition json = demo.item(file);
        auto decoded = decodeItemRecord(encodeItemRecord(json), file);
        REQUIRE(decoded.has_value());
        CHECK(*decoded == json);
    }
    const GameResource game = demo.game();
    const std::vector<std::byte> gameBytes = encodeGameRecord(game);
    auto decodedGame = decodeGameRecord(gameBytes, "ActorDemo.game.json");
    REQUIRE(decodedGame.has_value());
    CHECK(encodeGameRecord(*decodedGame) == gameBytes);
    CHECK(decodedGame->rooms == game.rooms);
    CHECK(decodedGame->defaultCursor == game.defaultCursor);
    CHECK_EQ(decodedGame->cursors.size(), std::size_t{3});
    CHECK(decodedGame->cursors[2].isAnimated());
    CHECK(!decodedGame->cursors[2].resolved.isValid()); // Resolved by loadGameResource, as for the JSON.
    std::printf("    %zu actors, %zu items, 1 game\n", actors.size(), items.size());
    CHECK(actors.size() >= 7);
    CHECK(items.size() >= 5);
}

SCHUIMM_TEST(GameRecords_WritingIsDeterministicAndKindsDiffer)
{
    DemoAssets demo;
    const room::ActorResource walker = demo.actor("Actors/Walker/walker.actor.json");
    const ItemDefinition key = demo.item("Items/Key.item.json");
    const GameResource game = demo.game();
    CHECK(room::encodeActorRecord(walker) == room::encodeActorRecord(walker));
    CHECK(encodeItemRecord(key) == encodeItemRecord(key));
    CHECK(encodeGameRecord(game) == encodeGameRecord(game));

    auto wrong = decodeItemRecord(encodeGameRecord(game), "Items/Key.item.json");
    REQUIRE(!wrong.has_value());
    CHECK(wrong.error().message.find("not a compiled item (wrong magic)") != std::string::npos);
    auto other = demo.actorDecoder()(encodeItemRecord(key), "Actors/Walker/walker.actor.json");
    REQUIRE(!other.has_value());
    CHECK(other.error().message.find("not a compiled actor") != std::string::npos);

    CHECK(room::compiledActorPath(pathOf("A/b.actor.json"))->view() == "A/b.actorb");
    CHECK(!room::compiledActorPath(pathOf("A/b.json")).has_value());
    CHECK(compiledItemPath(pathOf("Items/Key.item.json"))->view() == "Items/Key.itemb");
    CHECK(!compiledItemPath(pathOf("Items/Key.json")).has_value());
    CHECK(compiledGamePath(pathOf("ActorDemo.game.json"))->view() == "ActorDemo.gameb");
    CHECK(!compiledGamePath(pathOf("Game.json")).has_value());
}

SCHUIMM_TEST(GameRecords_RejectDamagedAndForeignFiles)
{
    DemoAssets demo;
    test::checkRecordDamageRejected(room::encodeActorRecord(demo.actor("Actors/Puppet/puppet.actor.json")), "compiled actor",
                                    demo.actorDecoder());
    test::checkRecordDamageRejected(encodeItemRecord(demo.item("Items/Orb/Orb.item.json")), "compiled item", itemDecoder);
    test::checkRecordDamageRejected(encodeGameRecord(demo.game()), "compiled game", gameDecoder);
}

// Values the JSON loaders never return: each is rejected with the field it is in.
SCHUIMM_TEST(GameRecords_RejectInvalidActors)
{
    DemoAssets demo;
    const room::ActorResource walker = demo.actor("Actors/Walker/walker.actor.json");
    const room::ActorResource puppet = demo.actor("Actors/Puppet/puppet.actor.json");
    REQUIRE(walker.animations.contains("idle") && walker.animations.contains("wave"));
    using room::ActorResource;
    using room::Facing;
    const auto rejected = [&](const ActorResource& base, const std::function<void(ActorResource&)>& change, std::string_view expected) {
        test::checkRecordRejected(base, change, expected, actorEncoder, demo.actorDecoder());
    };
    const auto south = room::facingIndex(Facing::South);
    rejected(walker, [](ActorResource& a) { a.animationResources.clear(); },
             "animation_resources: an actor needs at least one animation resource");
    rejected(walker, [](ActorResource& a) { a.animations.clear(); }, "animations: an actor needs at least one animation");
    rejected(walker, [&](ActorResource& a) { a.animations["idle"].directions[south]->resource = "other"; },
             "animations.idle.south.resource: no animation resource 'other'");
    rejected(walker, [](ActorResource& a) { a.animations["idle"].fallback = Facing::SouthEast; },
             "animations.idle.fallback: facing 'south_east' has no clip");
    rejected(walker, [](ActorResource& a) { a.animations["wave"].directions = {}; a.animations["wave"].fallback.reset(); },
             "animations.wave: an animation needs a clip for at least one facing");
    rejected(walker, [&](ActorResource& a) { a.animations["idle"].any = a.animations["idle"].directions[south]; },
             "animations.idle: an animation with \"any\" has no facing mappings");
    rejected(walker, [](ActorResource& a) { a.defaultAnimation = "run"; }, "default_animation: no animation 'run'");
    rejected(walker, [](ActorResource& a) { a.defaultScale = {0.0f, 1.0f}; }, "default_scale");
    rejected(walker, [](ActorResource& a) { a.defaultFacing = static_cast<Facing>(9); }, "default_facing: unknown value 9");
    rejected(walker, [](ActorResource& a) { a.movement = room::ActorMovementConfig{100.0f, "walk", "idle", true}; },
             "movement.walk_animation: no animation 'walk'");
    rejected(walker, [](ActorResource& a) { a.movement = room::ActorMovementConfig{0.0f, "idle", "idle", true}; },
             "movement.speed");
    rejected(walker, [](ActorResource& a) { a.speech.animation = "talk"; }, "speech.animation: no animation 'talk'");
    rejected(walker, [](ActorResource& a) { a.speech.channel = "face"; }, "speech.channel: no animation channel 'face'");
    rejected(walker, [](ActorResource& a) { a.channels = {"face", "face"}; }, "channels");
    rejected(walker, [](ActorResource& a) { a.script = pathOf("Actors/Walker/walker.txt"); }, "script: must name a script source");
    rejected(walker, [](ActorResource& a) { a.hitArea = std::vector<Vec2>{{0, 0}, {1, 1}}; }, "hit_area.points");
    rejected(walker, [](ActorResource& a) { a.rig = room::ActorRig{pathOf("Actors/Puppet/puppet.rig.json"), nullptr, {}}; },
             "rig: an actor has either animation_resources");
    rejected(walker, [](ActorResource& a) { a.interaction[0].direction = static_cast<Facing>(8); },
             "interaction.north.direction: unknown value 8");

    std::string rigged;
    for (const auto& [name, animation] : puppet.animations) {
        if (animation.any || animation.directions[south]) rigged = name;
    }
    REQUIRE(!rigged.empty());
    const auto puppetMapping = [&](ActorResource& a) -> room::ActorClipMapping& {
        auto& animation = a.animations[rigged];
        return animation.any ? *animation.any : *animation.directions[south];
    };
    rejected(puppet, [&](ActorResource& a) { puppetMapping(a).clipName = "Actors/Puppet/wave.anim.json"; },
             "clip: must name a keyframe clip (*.clip.json)");
    rejected(puppet, [&](ActorResource& a) { puppetMapping(a).resource = "main"; }, "resource: a rigged actor's mapping names no resource");
}

// A record whose references no longer fit fails when it loads, with the resolver's code and the
// field, like a JSON actor.
SCHUIMM_TEST(GameRecords_ActorReferencesResolveWhenDecoded)
{
    DemoAssets demo;
    room::ActorResource walker = demo.actor("Actors/Walker/walker.actor.json");
    walker.animations["idle"].directions[room::facingIndex(room::Facing::South)]->clipName = "missing";
    auto noClip = demo.actorDecoder()(room::encodeActorRecord(walker), "Actors/Walker/walker.actor.json");
    REQUIRE(!noClip.has_value());
    test::checkErrorMentions(noClip.error(), ErrorCode::InvalidData,
                             "Actors/Walker/walker.actor.json: animations.idle.south.clip: animation resource "
                             "'Actors/Walker/walker.anim.json' has no clip 'missing'");

    const room::AnimationResolver absent = [](const AssetPath& p) -> Result<std::shared_ptr<const animation::AnimationResource>> {
        return makeError(ErrorCode::NotFound, concat("'", p.view(), "' is missing"));
    };
    auto noResource = room::decodeActorRecord(room::encodeActorRecord(demo.actor("Actors/Walker/walker.actor.json")),
                                              "Actors/Walker/walker.actor.json", absent, demo.rigs);
    REQUIRE(!noResource.has_value());
    test::checkErrorMentions(noResource.error(), ErrorCode::NotFound,
                             "Actors/Walker/walker.actor.json: animation_resources.main: 'Actors/Walker/walker.anim.json' is missing");

    // A rig without the nodes the clips animate: binding fails on the first clip.
    room::RigResolvers bare = demo.rigs;
    bare.rigs = [](const AssetPath&) -> Result<std::shared_ptr<const animation::Rig>> {
        animation::Rig rig;
        animation::RigNode root;
        root.name = "root";
        rig.nodes.push_back(root);
        rig.evaluationOrder = {0};
        return std::make_shared<const animation::Rig>(std::move(rig));
    };
    auto unbound = room::decodeActorRecord(room::encodeActorRecord(demo.actor("Actors/Puppet/puppet.actor.json")),
                                           "Actors/Puppet/puppet.actor.json", demo.animations, bare);
    REQUIRE(!unbound.has_value());
    test::checkErrorMentions(unbound.error(), ErrorCode::InvalidData, ".clip: ");
    CHECK(unbound.error().message.starts_with("Actors/Puppet/puppet.actor.json: animations."));
}

SCHUIMM_TEST(GameRecords_RejectInvalidItemsAndGames)
{
    DemoAssets demo;
    const ItemDefinition key = demo.item("Items/Key.item.json");
    const ItemDefinition orb = demo.item("Items/Orb/Orb.item.json");
    REQUIRE(key.sprite.has_value());
    REQUIRE(orb.animation.has_value());
    const auto itemRejected = [&](const ItemDefinition& base, const std::function<void(ItemDefinition&)>& change,
                                  std::string_view expected) {
        test::checkRecordRejected(base, change, expected, itemEncoder, itemDecoder);
    };
    itemRejected(key, [&](ItemDefinition& i) { i.animation = orb.animation; }, "sprite: an item has either a static sprite or animations");
    itemRejected(key, [](ItemDefinition& i) { i.sprite.reset(); }, "sprite: an item has either");
    itemRejected(orb, [](ItemDefinition& i) { i.hotspot = Vec2{1, 1}; }, "hotspot: an animated item");
    itemRejected(orb, [](ItemDefinition& i) { i.animation->defaultAnimation = "spin"; }, "default_animation: no animation 'spin'");
    itemRejected(orb, [](ItemDefinition& i) { i.animation->resources.clear(); }, "animation_resources: needs at least one");
    itemRejected(key, [](ItemDefinition& i) { i.script = pathOf("Items/Key.txt"); }, "script: must name a script source");
    itemRejected(key, [](ItemDefinition& i) { i.speech.animation = "talk"; }, "speech: only actors");
    itemRejected(key, [](ItemDefinition& i) { i.scale = {1.0f, 0.0f}; }, "scale");
    itemRejected(key, [](ItemDefinition& i) { i.id = "brass key"; }, "id: 'brass key' is not an identifier");

    const GameResource game = demo.game();
    REQUIRE(game.fonts.size() >= 2);
    REQUIRE(!game.audio.empty());
    const auto gameRejected = [&](const std::function<void(GameResource&)>& change, std::string_view expected) {
        test::checkRecordRejected(game, change, expected, gameEncoder, gameDecoder);
    };
    gameRejected([](GameResource& g) { g.program = pathOf("Scripts/Game.sch"); }, "program: must name a compiled program");
    gameRejected([](GameResource& g) { g.rooms.clear(); }, "rooms: a game has at least one room");
    gameRejected([](GameResource& g) { g.rooms.push_back(g.rooms[0]); }, "is listed twice");
    gameRejected([](GameResource& g) { g.rooms[0] = pathOf("Rooms/Hall.json"); }, "rooms[0]: must name a room resource");
    gameRejected([](GameResource& g) { g.items[0] = pathOf("Items/Key.json"); }, "items[0]: must name an item resource");
    gameRejected([](GameResource& g) { g.interfaces[0] = pathOf("Interface/a.json"); }, "interfaces[0]: must name an interface");
    gameRejected([](GameResource& g) { g.globalScripts[0] = pathOf("Scripts/a.schb"); }, "global_scripts[0]");
    gameRejected([](GameResource& g) { g.cursors[1].id = g.cursors[0].id; }, "cursors[1].id: duplicate id");
    gameRejected([](GameResource& g) { g.cursors[2].image = pathOf("a.png"); }, "cursors[2].image: a cursor has either");
    gameRejected([](GameResource& g) { g.cursors[0].hotspot.x = 1.5f; }, "cursors[0].hotspot");
    gameRejected([](GameResource& g) { g.cursors[0].clip = "spin"; }, "cursors[0].clip: a clip needs an \"animation\"");
    gameRejected([](GameResource& g) { g.cursors[2].clip = "not a name"; }, "cursors[2].clip");
    gameRejected([](GameResource& g) { g.defaultCursor = 99; }, "default_cursor: no cursor 99");
    gameRejected([](GameResource& g) { g.fonts[1].id = g.fonts[0].id; }, "fonts[1].id: duplicate id");
    gameRejected([](GameResource& g) { g.fonts[0].size = 0; }, "fonts[0].size");
    gameRejected([](GameResource& g) { g.speech.font = "nope"; }, "speech.font: unknown font 'nope'");
    gameRejected([](GameResource& g) { g.speech.speed = 0.0f; }, "speech.speed");
    gameRejected([](GameResource& g) { g.transition.color = 0x00000080u; }, "transition.color: a transition colour must be opaque");
    gameRejected([](GameResource& g) { g.transition.effect = static_cast<TransitionEffect>(5); }, "transition.effect: unknown value 5");
    gameRejected([](GameResource& g) { g.audio[0].file = pathOf("Audio/a.mp3"); }, "audio[0].file: expected a WAV");
    gameRejected([](GameResource& g) { g.thumbnail.width = 0; }, "thumbnail.width");
    gameRejected([](GameResource& g) { g.resolution.width = 8; }, "resolution.width");
    REQUIRE(game.exportSettings.has_value());
    gameRejected([](GameResource& g) { g.exportSettings->name.clear(); }, "export.name: an application name is not empty");
    gameRejected([](GameResource& g) { g.exportSettings->identifier = "game"; }, "export.identifier: expected a reverse-DNS");
    gameRejected([](GameResource& g) { g.exportSettings->icon = pathOf("Icon.bmp"); }, "export.icon: an icon is a PNG image");
    gameRejected([](GameResource& g) { g.exportSettings->file = "My Game"; }, "export.file: expected a file name");
    // A game without export settings round-trips as one.
    GameResource plain = game;
    plain.exportSettings.reset();
    auto decoded = decodeGameRecord(encodeGameRecord(plain), "ActorDemo.game.json");
    REQUIRE(decoded.has_value());
    CHECK(!decoded->exportSettings.has_value());
    CHECK(encodeGameRecord(*decoded) == encodeGameRecord(plain));
}

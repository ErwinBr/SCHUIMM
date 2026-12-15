// Session snapshots (Snapshots.md): the content manifest and snapshot compatibility, and
// capturing and restoring the world of a game session.

#include "TestAssets.h"
#include "TestFramework.h"
#include "TestImage.h"
#include "WorldGame.h"

#include "Adventure/GameBuild.h"
#include "Adventure/GameManifest.h"
#include "Adventure/GameSession.h"
#include "Adventure/SessionSnapshot.h"
#include "Adventure/SessionSnapshotCodec.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Logging/Logger.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Script/Bytecode/BytecodeWriter.h"
#include "Script/Runtime/NativeRegistry.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <string>

using namespace schuimm;
using namespace schuimm::adventure;
using namespace schuimm::adventure::test_world;

namespace {

void copyTree(const std::string& from, const std::string& to)
{
    REQUIRE(fs::createDirectories(to).has_value());
    auto entries = fs::listDirectory(from);
    REQUIRE(entries.has_value());
    for (const fs::DirectoryEntry& entry : *entries) {
        const std::string source = path::join(from, entry.name);
        const std::string target = path::join(to, entry.name);
        if (entry.type == fs::FileType::Directory) {
            copyTree(source, target);
        } else if (entry.type == fs::FileType::Regular) {
            auto bytes = fs::readFile(source);
            REQUIRE(bytes.has_value());
            REQUIRE(fs::writeFile(target, *bytes).has_value());
        }
    }
}

const AssetPath demoGame = test::assetPath("ActorDemo.game.json");

// A copy of the ActorDemo game with its program built, as schuimmc --game does.
struct DemoCopy {
    std::string root;
    std::unique_ptr<AssetLocator> locator;

    explicit DemoCopy(std::string_view name)
        : root(test::makeScratchDirectory(name))
    {
        copyTree(SCHUIMM_ACTOR_DEMO_ASSET_DIR, root);
        locator = std::make_unique<AssetLocator>(AssetLocator::create(root).value());
        build();
    }

    void build() const
    {
        auto built = compileGame(*locator, demoGame);
        REQUIRE(built.has_value());
        REQUIRE((*built)->result.success);
        auto bytes = script::writeBytecode((*built)->result.module);
        REQUIRE(bytes.has_value());
        write("Scripts/ActorDemo.schb", *bytes);
    }

    [[nodiscard]] std::vector<std::byte> read(std::string_view path) const
    {
        auto bytes = fs::readFile(path::join(root, path));
        REQUIRE(bytes.has_value());
        return std::move(*bytes);
    }
    void write(std::string_view path, std::span<const std::byte> bytes) const
    {
        REQUIRE(fs::writeFile(path::join(root, path), bytes).has_value());
    }
    void append(std::string_view path, std::string_view text) const
    {
        std::vector<std::byte> bytes = read(path);
        for (const char c : text) bytes.push_back(static_cast<std::byte>(c));
        write(path, bytes);
    }

    [[nodiscard]] GameManifest manifest() const
    {
        auto manifest = buildGameManifest(*locator, demoGame);
        if (!manifest) std::fprintf(stderr, "%s\n", describe(manifest.error()).c_str());
        REQUIRE(manifest.has_value());
        return std::move(*manifest);
    }
};

const ManifestEntry* find(const GameManifest& manifest, std::string_view path)
{
    const auto it = std::find_if(manifest.entries.begin(), manifest.entries.end(),
                                 [&](const ManifestEntry& entry) { return entry.path.view() == path; });
    return it == manifest.entries.end() ? nullptr : &*it;
}

bool sameEntries(const GameManifest& a, const GameManifest& b)
{
    if (a.entries.size() != b.entries.size()) return false;
    for (std::size_t i = 0; i < a.entries.size(); ++i) {
        if (a.entries[i].path != b.entries[i].path || a.entries[i].role() != b.entries[i].role() ||
            a.entries[i].digest != b.entries[i].digest) {
            return false;
        }
    }
    return true;
}

} // namespace

SCHUIMM_TEST(Manifest_ListsEveryReferencedFileOnceInPathOrder)
{
    const DemoCopy demo("manifest-list");
    const GameManifest manifest = demo.manifest();
    CHECK_EQ(manifest.fingerprints.gameId, std::string("actor_demo"));
    for (std::size_t i = 1; i < manifest.entries.size(); ++i) {
        CHECK(manifest.entries[i - 1].path < manifest.entries[i].path); // Sorted, no duplicates.
    }
    const auto role = [&](std::string_view path) -> std::optional<ManifestRole> {
        const ManifestEntry* entry = find(manifest, path);
        return entry != nullptr ? std::optional(entry->role()) : std::nullopt;
    };
    CHECK(role("ActorDemo.game.json") == ManifestRole::Resource);
    CHECK(role("Scripts/ActorDemo.schb") == ManifestRole::Program);
    CHECK(role("Interface/cursor-default.png") == ManifestRole::Media);
    // Scenery layers: room and interface layer artwork, and a layer's animation and its frames.
    CHECK(role("Rooms/Street/sky.png") == ManifestRole::Media);
    CHECK(role("Rooms/Street/flag.anim.json") == ManifestRole::Resource);
    CHECK(role("Rooms/Street/flag.png") == ManifestRole::Media);
    // The cook's spritesheet and both its pages (Milestone 4.10 Part I).
    CHECK(role("Actors/Cook/cook.sprites.json") == ManifestRole::Resource);
    CHECK(role("Actors/Cook/cook_1.png") == ManifestRole::Media);
    CHECK(role("Actors/Cook/cook_2.png") == ManifestRole::Media);
    CHECK(role("Actors/Walker/walker.sprites.json") == ManifestRole::Resource);
    CHECK(!role("Actors/Cook/cook.png").has_value());
    // The street's light maps (also the inactive ones) and its texture scale map.
    for (const char* map : {"Rooms/Street/day-light.png", "Rooms/Street/dusk-light.png", "Rooms/Street/night-light.png",
                            "Rooms/Street/slope-scale.png"}) {
        CHECK(role(map) == ManifestRole::Media);
    }
    CHECK(role("Interface/menu-panel.png") == ManifestRole::Media);
    std::size_t rooms = 0, animations = 0, audio = 0, fonts = 0, images = 0;
    for (const ManifestEntry& entry : manifest.entries) {
        const std::string_view path = entry.path.view();
        CHECK(entry.path.extension() != ".sch"); // Sources are not content.
        if (path.ends_with(".room.json")) ++rooms;
        if (path.ends_with(".anim.json")) ++animations;
        if (path.ends_with(".ogg") || path.ends_with(".wav")) ++audio;
        if (path.ends_with(".ttf") || path.ends_with(".otf")) ++fonts;
        if (path.ends_with(".png")) ++images;
        const bool json = path.ends_with(".json");
        CHECK(entry.role() == (json ? ManifestRole::Resource
                                  : path.ends_with(".schb") ? ManifestRole::Program : ManifestRole::Media));
    }
    CHECK(rooms >= 2);
    CHECK(animations >= 1);
    CHECK(audio >= 1);
    CHECK(fonts >= 1);
    CHECK(images >= 1);
}

SCHUIMM_TEST(Manifest_DependsOnTheContentNotTheLocation)
{
    const DemoCopy first("manifest-first");
    const DemoCopy second("manifest-second");
    const GameManifest a = first.manifest();
    const GameManifest b = second.manifest();
    CHECK(sameEntries(a, b));
    CHECK(a.fingerprints.program == b.fingerprints.program);
    CHECK(a.fingerprints.resources == b.fingerprints.resources);
    CHECK(a.fingerprints.media == b.fingerprints.media);
    CHECK(a.fingerprints.resources != a.fingerprints.media);
}

SCHUIMM_TEST(Manifest_EachComponentChangesOnlyWithItsOwnContent)
{
    const DemoCopy demo("manifest-components");
    const ContentFingerprints before = demo.manifest().fingerprints;
    const auto now = [&] { return demo.manifest().fingerprints; };

    // The compiler version in the header is informational: the program fingerprint ignores it
    // (the CRC is not part of it either).
    std::vector<std::byte> program = demo.read("Scripts/ActorDemo.schb");
    program[12] = static_cast<std::byte>(static_cast<unsigned>(program[12]) ^ 0xFFu);
    program[28] = static_cast<std::byte>(static_cast<unsigned>(program[28]) ^ 0xFFu);
    demo.write("Scripts/ActorDemo.schb", program);
    CHECK(now().program == before.program);

    // A script source that changes nothing until it is compiled changes nothing.
    demo.append("Scripts/Game.sch", "\nfunc snapshot_test_marker():\n\tprint(\"marker\")\n");
    CHECK(now().program == before.program);
    demo.build();
    const ContentFingerprints rebuilt = now();
    CHECK(rebuilt.program != before.program);
    CHECK(rebuilt.resources == before.resources);
    CHECK(rebuilt.media == before.media);

    // Raw bytes count: even whitespace in a resource is a change, of the resources only.
    demo.append("ActorDemo.game.json", "\n");
    const ContentFingerprints edited = now();
    CHECK(edited.resources != rebuilt.resources);
    CHECK(edited.program == rebuilt.program);
    CHECK(edited.media == rebuilt.media);

    // A media file (bytes after a PNG's end still decode).
    demo.append("Interface/cursor-default.png", "x");
    const ContentFingerprints media = now();
    CHECK(media.media != edited.media);
    CHECK(media.resources == edited.resources);
    CHECK(media.program == edited.program);
}

// Milestone 4.9 Part II: every light map of a room is media, the inactive ones too.
SCHUIMM_TEST(Manifest_EveryEnvironmentMapIsMedia)
{
    WorldGame w;
    const AssetPath game = AssetPath::parse("Game.game.json").value();
    const auto media = [&] {
        auto manifest = buildGameManifest(*w.locator, game);
        REQUIRE(manifest.has_value());
        CHECK(find(*manifest, "Art/day.png") != nullptr);
        CHECK(find(*manifest, "Art/dusk.png") != nullptr);
        CHECK(find(*manifest, "Art/depth.png") != nullptr);
        return manifest->fingerprints.media;
    };
    const Sha256Digest before = media();
    w.write("Art/dusk.png", test::solidPng(1, 1, 0x6070C1FFu)); // Not selected when the room starts.
    const Sha256Digest inactive = media();
    CHECK(inactive != before);
    w.write("Art/day.png", test::solidPng(2, 1, 0xFFF0C1FFu)); // Selected.
    const Sha256Digest lit = media();
    CHECK(lit != inactive);
    w.write("Art/depth.png", test::solidPng(1, 2, 0x818181FFu)); // The texture scale map.
    CHECK(media() != lit);
}

SCHUIMM_TEST(Manifest_FilesTheGameDoesNotReferenceAreIgnored)
{
    const DemoCopy demo("manifest-unreferenced");
    const GameManifest before = demo.manifest();
    REQUIRE(fs::writeFile(path::join(demo.root, "Notes.txt"), std::as_bytes(std::span("notes", 5))).has_value());
    REQUIRE(fs::writeFile(path::join(demo.root, "Rooms/unused.png"), std::as_bytes(std::span("png", 3))).has_value());
    CHECK(sameEntries(before, demo.manifest()));
}

SCHUIMM_TEST(Manifest_AMissingReferencedFileFails)
{
    const DemoCopy demo("manifest-missing");
    REQUIRE(fs::remove(path::join(demo.root, "Interface/cursor-default.png")).has_value());
    CHECK(!buildGameManifest(*demo.locator, demoGame).has_value());
}

SCHUIMM_TEST(Compatibility_EveryComponentMustMatch)
{
    const auto implementation = [](script::NativeContext&, std::span<const script::Value>) {
        return script::NativeResult::returnValue();
    };
    script::NativeRegistry natives;
    REQUIRE(natives.add({"probe", {script::ScriptType::Int}, script::ScriptType::None, implementation}).has_value());
    ContentFingerprints content;
    content.gameId = "actor_demo";
    content.program = Sha256::of("program");
    content.resources = Sha256::of("resources");
    content.media = Sha256::of("media");
    const SnapshotCompatibility current = currentCompatibility(content, natives);
    CHECK(checkCompatibility(current, current).has_value());
    CHECK(current.schemaVersion == snapshotSchemaVersion);
    CHECK(current.engineVersion == engineCompatibilityVersion);

    const auto rejects = [&](SnapshotCompatibility snapshot, std::string_view component) {
        const Status status = checkCompatibility(current, snapshot);
        if (status) return false;
        if (status.error().code != ErrorCode::Incompatible) return false;
        if (status.error().message.find(component) == std::string::npos) {
            std::fprintf(stderr, "%s\n", status.error().message.c_str());
            return false;
        }
        return true;
    };
    SnapshotCompatibility other = current;
    other.gameId = "another_game";
    CHECK(rejects(other, "game (snapshot of 'another_game', running 'actor_demo')"));
    other = current;
    other.schemaVersion += 1;
    CHECK(rejects(other, "snapshot schema"));
    // The schemas before Milestone 4.9 Part I (scenery layers, depth, appearance) and Part II
    // (light maps, perspective participation, forced walks), Part III (the camera's requested
    // position, smoothing, dead zone, movement and zoom) and Milestone 4.10 Part I (animation
    // positions in flicks, no animation clocks), Part II (animation playback channels) and
    // Part III (playback speed, then animation events, talking channels, animated items and
    // cursors), and Milestone 4.10 Part IV (the manual X/Y scale, moving, then every animated
    // property with interface fades among them).
    static_assert(snapshotSchemaVersion == 14u);
    for (const std::uint32_t old : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u}) {
        other = current;
        other.schemaVersion = old;
        CHECK(rejects(other, concat("snapshot schema (", old, ", engine reads 14)")));
    }
    other = current;
    other.engineVersion += 1;
    CHECK(rejects(other, "engine compatibility version"));
    other = current;
    other.program = Sha256::of("other program");
    CHECK(rejects(other, "compiled program"));
    other = current;
    other.resources = Sha256::of("other resources");
    CHECK(rejects(other, "authored resources"));
    other = current;
    other.media = Sha256::of("other media");
    other.program = Sha256::of("other program");
    CHECK(rejects(other, "differs: compiled program, media assets"));

    // Another native API (an added or changed function) is another engine.
    script::NativeRegistry extended;
    REQUIRE(extended.add({"probe", {script::ScriptType::Int}, script::ScriptType::None, implementation}).has_value());
    REQUIRE(extended.add({"extra", {}, script::ScriptType::None, implementation}).has_value());
    CHECK(rejects(currentCompatibility(content, extended), "native API"));
}

// --- the world (Snapshots.md, "World state") -----------------------------------------------------


SCHUIMM_TEST(World_ARestoredSessionContinuesWhereItWasCaptured)
{
    WorldGame w;
    CHECK_EQ(w.joined(), std::string("hud init\npanel init\nstart_game\ngarden init\ngarden ready\ngarden exit\nkitchen init\n"
                                     "kitchen ready\n"));
    w.prepare();
    CHECK_EQ(w.joined(), std::string("note init\npanel exit\nkitchen settled\ngreeting 1\n"));
    CHECK(!w.session->snapshotIneligibility().has_value());
    const std::string before = describe(w);
    // The appearance changes of mutate() are part of what is restored.
    CHECK(before.contains("object mug") && before.contains("rotation 330 flips 10"));
    CHECK(before.contains("look 0.25,0.5 zoom 0.5"));
    CHECK(before.contains("opacity 0.75 tint 4286611711")); // cook_2: #FF8080.
    CHECK(before.contains("item key 'Brass key' 0,0 visible 1 pauseable 1 look 1,1 zoom 1 opacity 0.5"));
    CHECK(before.contains("tint 16711935 scale 3,1 rotation 15")); // hud_frame: #00FF00.
    // Part IV: manual X/Y scales.
    CHECK(before.contains("tint 4286611711 scale 1.25,0.75 rotation 340")); // cook_2, turned.
    CHECK(before.contains("item key 'Brass key' 0,0 visible 1 pauseable 1 look 1,1 zoom 1 opacity 0.5 tint 4294967295 scale 0.5,2"));
    CHECK(before.contains("zoom 0.5 opacity 1 tint 4294967295 scale 2,2")); // The backdrop.
    CHECK(fenceDepth(w) == 3.0f * room::maxEntityDepth); // A depth line moved past 2^20 after set_depth.
    // Part II: the alternate light map and changed participation (the authored ones: day, cook
    // lit, pennant unlit).
    CHECK(before.contains("light 'dusk'"));
    CHECK(before.contains("actor cook 'Chef'") && before.contains("unlit animation"));
    CHECK(before.contains("layer pennant") && before.contains("flips 01 lit perspective"));
    CHECK(before.contains("object mug") && before.contains("lit flat")); // Authored with perspective.
    auto snapshot = w.session->captureSnapshot();
    if (!snapshot) std::fprintf(stderr, "%s\n", snapshot.error().message.c_str());
    REQUIRE(snapshot.has_value());
    // Capturing changes nothing; the game goes on for a while.
    CHECK_EQ(describe(w), before);
    w.frames(8, 0.1);
    const std::string straight = describe(w) + w.joined();
    CHECK(straight.contains("greeted 1") && straight.contains("looked 1") && straight.contains("pressed 1"));

    // Restored: the same world, no lifecycle handler ran, nothing ran yet.
    const Status restored = w.session->restoreSnapshot(*snapshot);
    if (!restored) std::fprintf(stderr, "%s\n", restored.error().message.c_str());
    REQUIRE(restored.has_value());
    CHECK_EQ(describe(w), before);
    CHECK_EQ(w.joined(), std::string());
    CHECK(!w.session->failure().has_value());
    // The same frames give the same game: every coroutine resumes where it was suspended.
    w.frames(8, 0.1);
    CHECK_EQ(describe(w) + w.joined(), straight);

    // Restoring again (the snapshot is unchanged by use), and capturing the restored game gives
    // the same world.
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    CHECK_EQ(describe(w), before);
    auto again = w.session->captureSnapshot();
    REQUIRE(again.has_value());
    REQUIRE(w.session->restoreSnapshot(*again).has_value());
    CHECK_EQ(describe(w), before);
    w.frames(8, 0.1);
    CHECK_EQ(describe(w) + w.joined(), straight);
}

SCHUIMM_TEST(World_ReferencesKeepTheirIdentity)
{
    WorldGame w;
    w.prepare();
    w.call("hold_still");
    w.frames(1, 0.0);
    (void)w.joined();
    CHECK(w.runtime().context().isGamePaused());
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    // The pause is transient: a restored game runs. Pauseability is the entities' own state.
    CHECK(!w.runtime().context().isGamePaused());
    w.call("report");
    w.frames(1, 0.0);
    CHECK_EQ(w.joined(), std::string("old cook valid False same True\n"
                                     "cook True Chef\n"
                                     "note True panel False\n"
                                     "rooms True True\n"
                                     "inventory 2 Brass key\n"
                                     "cursor True False\n"
                                     "picture 3 words 3\n"
                                     "layers True 3 True True\n"
                                     "paused False cook pauseable False\n"));
    // Authored identifiers resolve to the restored entities.
    InterfaceScene* note = w.runtime().interfaceScene("note");
    REQUIRE(note != nullptr);
    CHECK(note->lifecycle() == InterfaceScene::Lifecycle::Ready);
    CHECK(w.runtime().interfaceScene("panel") == nullptr);
}

SCHUIMM_TEST(World_RejectedSnapshotsChangeNothing)
{
    WorldGame w;
    w.prepare();
    (void)w.joined();
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    const script::ObjectRef kitchen = w.runtime().context().currentRoom();
    const auto rejects = [&](const char* what, ErrorCode code, const std::function<void(SessionSnapshot&)>& corrupt) {
        SessionSnapshot copy = *snapshot;
        corrupt(copy);
        const std::string before = describe(w);
        CHECK(!w.session->validateSnapshot(copy).has_value());
        const Status status = w.session->restoreSnapshot(copy);
        if (status || status.error().code != code) std::fprintf(stderr, "%s: not rejected as expected\n", what);
        CHECK(!status.has_value());
        if (!status) CHECK(status.error().code == code);
        // Nothing changed: the same room instance, the same world, and the game goes on.
        CHECK(w.runtime().context().currentRoom() == kitchen);
        CHECK_EQ(describe(w), before);
        const std::int64_t ticks = w.global("ticks");
        w.frames(1, 0.1);
        CHECK_EQ(w.global("ticks"), ticks + 1);
    };
    rejects("compatibility", ErrorCode::Incompatible, [](SessionSnapshot& s) { s.compatibility.program[0] ^= 1; });
    rejects("room", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->id = "garden"; });
    rejects("actors", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->actors.pop_back(); });
    rejects("facing", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->actors[0].state.facing = static_cast<room::Facing>(99); });
    rejects("animation", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->objects[1].state.artwork.channels.channels[0].animation = "missing"; });
    rejects("font", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->objects[2].state.text->font = "missing"; });
    rejects("items", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.items.pop_back(); });
    rejects("inventory", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.inventory.push_back(s.world.inventory[0]); });
    rejects("interface", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.interfaces.push_back(s.world.interfaces[0]); });
    rejects("behaviour", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.interfaces[0].behaviour = SnapshotReference::null(script::snapshot::Domain::Behaviour); });
    rejects("camera", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.camera->zoom = std::numeric_limits<float>::quiet_NaN(); });
    rejects("cursor", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.cursor = 7; });
    rejects("owner", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.owners.push_back({OwnerRecord::Kind::Actor, 9}); });
    rejects("globals", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.script.globals.pop_back(); });
    rejects("image", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->objects[0].imageSize.x = -1.0f; });
    rejects("layers", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->layers.pop_back(); });
    // Layers by authored id: the records follow the resource's order.
    const auto layer = [](SessionSnapshot& s, std::string_view id) -> LayerRecord& {
        return *std::ranges::find(s.world.room->layers, id, &LayerRecord::id);
    };
    rejects("layer id", ErrorCode::InvalidData, [&](SessionSnapshot& s) { std::swap(layer(s, "backdrop").id, layer(s, "pennant").id); });
    rejects("layer position", ErrorCode::InvalidData, [&](SessionSnapshot& s) {
        layer(s, "backdrop").state.position.x = std::numeric_limits<float>::infinity();
    });
    rejects("layer animation", ErrorCode::InvalidData, [&](SessionSnapshot& s) { layer(s, "pennant").state.artwork.channels.channels[0].animation = "missing"; });
    rejects("static layer animation", ErrorCode::InvalidData, [&](SessionSnapshot& s) { layer(s, "backdrop").state.artwork.channels.channels[0].animation = "flutter"; });
    rejects("layer opacity", ErrorCode::InvalidData, [&](SessionSnapshot& s) { layer(s, "backdrop").state.appearance.opacity = 2.0f; });
    rejects("light map", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->lightMap = "night"; });
    rejects("interface light", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.interfaces[0].objects[0].state.lightMapEnabled = true; });
    rejects("interface perspective", ErrorCode::InvalidData, [](SessionSnapshot& s) {
        s.world.interfaces[0].layers[0].state.perspectiveScaling = true;
    });
    rejects("unnormalized rotation", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->objects[0].state.appearance.rotation = 360.0f; });
    rejects("translucent tint", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->objects[0].state.appearance.tint = 0xFFFFFF00u; });
    rejects("unnormalized actor rotation", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->actors[1].state.appearance.rotation = -10.0f; });
    rejects("actor flip", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->actors[1].state.appearance.flipX = true; });
    rejects("interface parallax", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.interfaces[0].layers[0].state.appearance.zoomFactor = 0.5f; });
    rejects("item rotation", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.items[0].appearance.rotation = 90.0f; });
    rejects("actor scale", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->actors[1].state.appearance.scale.y = 0.0f; });
    rejects("item scale", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.items[0].appearance.scale.x = -1.0f; });
    rejects("layer scale", ErrorCode::InvalidData, [&](SessionSnapshot& s) {
        layer(s, "backdrop").state.appearance.scale.x = std::numeric_limits<float>::quiet_NaN();
    });
    rejects("interface scale", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.interfaces[0].layers[0].state.appearance.scale.y = 1001.0f; });
    rejects("layer depth", ErrorCode::InvalidData, [&](SessionSnapshot& s) {
        layer(s, "fence").state.depth = std::numeric_limits<float>::quiet_NaN();
    });
    rejects("actor depth", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.room->actors[1].state.depth = 5e7f; });
    rejects("interface depth", ErrorCode::InvalidData, [](SessionSnapshot& s) { s.world.interfaces[0].objects[0].state.depth = 1.0f; });
    rejects("movement mode", ErrorCode::InvalidData, [](SessionSnapshot& s) {
        s.world.room->actors[0].state.movement.mode = static_cast<room::MovementMode>(7);
    });
    rejects("forced before walking", ErrorCode::InvalidData, [](SessionSnapshot& s) {
        room::MovementState& movement = s.world.room->actors[2].state.movement; // The walker never walked.
        REQUIRE(movement.status == room::MovementStatus::Idle);
        movement.mode = room::MovementMode::Forced;
    });
    rejects("interface layers", ErrorCode::InvalidData, [](SessionSnapshot& s) {
        for (InterfaceRecord& record : s.world.interfaces) record.layers.clear();
    });
    // A valid snapshot still restores afterwards.
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
}

SCHUIMM_TEST(World_OnlyStableBoundariesCanBeCaptured)
{
    WorldGame w;
    // A thumbnail is captured when the next frame is drawn: until then the game is not at rest.
    w.call("thumbnail");
    w.frames(1, 0.1);
    const auto reason = w.session->snapshotIneligibility();
    REQUIRE(reason.has_value());
    CHECK(reason->contains("thumbnail"));
    const auto snapshot = w.session->captureSnapshot();
    REQUIRE(!snapshot.has_value());
    CHECK(snapshot.error().code == ErrorCode::InvalidState);
    CHECK(snapshot.error().message.contains("ineligible"));
}

// --- operations in progress (Snapshots.md, "Operations") -----------------------------------------


SCHUIMM_TEST(Operations_ARestoredGameContinuesEveryOperationExactly)
{
    std::vector<std::string> straight;
    {
        WorldGame w;
        (void)w.joined();
        w.call("act");
        straight = trace(w, actFrames);
        std::string all;
        for (const std::string& frame : straight) all += frame;
        CHECK(!all.contains("narrated")); // Its line was replaced.
        for (const char* line : {"chatted", "interrupted", "waved", "hud hidden", "room dark", "room light", "walked\nvec2(300.0, 140.0)",
                                 "inspected 2", "interacted True", "approached\nvec2(200.0, 140.0)"}) {
            if (!all.contains(line)) std::fprintf(stderr, "missing: %s\n", line);
            CHECK(all.contains(line));
        }
    }
    // Captured after every few frames and restored at once, the game goes on as if nothing happened.
    struct {
        bool twoWalks = false, playback = false, speech = false, recorded = false, approaching = false, handler = false;
    } seen;
    for (int k = 1; k < actFrames; ++k) {
        WorldGame w;
        (void)w.joined();
        w.call("act");
        (void)trace(w, k);
        auto snapshot = w.session->captureSnapshot();
        if (!snapshot) std::fprintf(stderr, "frame %d: %s\n", k, snapshot.error().message.c_str());
        REQUIRE(snapshot.has_value());
        const OperationsSnapshot& o = snapshot->operations;
        seen.twoWalks |= o.walks.size() == 2;
        seen.playback |= !o.playbacks.empty();
        seen.speech |= o.speech.size() == 2;
        seen.recorded |= !o.recorded.empty();
        seen.approaching |= !o.interactions.empty() && o.interactions[0].handler.isNull() && !o.interactions[0].approach.isNull();
        seen.handler |= !o.interactions.empty() && !o.interactions[0].handler.isNull();
        const Status restored = w.session->restoreSnapshot(*snapshot);
        if (!restored) std::fprintf(stderr, "frame %d: %s\n", k, restored.error().message.c_str());
        REQUIRE(restored.has_value());
        const std::vector<std::string> after = trace(w, actFrames - k);
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (after[i] != straight[static_cast<std::size_t>(k) + i]) {
                std::fprintf(stderr, "captured after frame %d, frame %zu differs:\n--- straight\n%s--- restored\n%s", k,
                             static_cast<std::size_t>(k) + i, straight[static_cast<std::size_t>(k) + i].c_str(), after[i].c_str());
                CHECK(false);
                break;
            }
        }
    }
    // Every kind of operation was in progress at some capture.
    CHECK(seen.twoWalks);
    CHECK(seen.playback);
    CHECK(seen.speech);
    CHECK(seen.recorded);
    CHECK(seen.approaching);
    CHECK(seen.handler);
}

// Forced and chained walks over the texture scale map: captured after any frame, restored, and
// continued exactly as the uninterrupted game (the mode, the walk clip and the waiting script).
SCHUIMM_TEST(Operations_ForcedAndChainedWalksRoundTrip)
{
    constexpr int marchFrames = 24;
    std::vector<std::string> straight;
    {
        WorldGame w;
        (void)w.joined();
        w.call("march");
        straight = trace(w, marchFrames);
        std::string all;
        for (const std::string& frame : straight) all += frame;
        CHECK(all.contains("marched\nvec2(700.0, 300.0)"));
        CHECK(all.contains("left\nvec2(860.0, 300.0)"));
    }
    bool forced = false;
    bool navigated = false;
    for (int k = 1; k < marchFrames; ++k) {
        WorldGame w;
        (void)w.joined();
        w.call("march");
        (void)trace(w, k);
        auto snapshot = w.session->captureSnapshot();
        if (!snapshot) std::fprintf(stderr, "frame %d: %s\n", k, snapshot.error().message.c_str());
        REQUIRE(snapshot.has_value());
        const room::MovementState& movement = snapshot->world.room->actors[2].state.movement;
        if (movement.status == room::MovementStatus::Moving) {
            forced |= movement.mode == room::MovementMode::Forced;
            navigated |= movement.mode == room::MovementMode::Navigated;
        }
        // A snapshot that goes through the codec as a save does.
        const std::vector<std::byte> encoded = encodeSessionSnapshot(*snapshot);
        auto decoded = decodeSessionSnapshot(encoded);
        REQUIRE(decoded.has_value());
        CHECK(encodeSessionSnapshot(*decoded) == encoded);
        const Status restored = w.session->restoreSnapshot(*decoded);
        if (!restored) std::fprintf(stderr, "frame %d: %s\n", k, restored.error().message.c_str());
        REQUIRE(restored.has_value());
        const std::vector<std::string> after = trace(w, marchFrames - k);
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (after[i] != straight[static_cast<std::size_t>(k) + i]) {
                std::fprintf(stderr, "captured after frame %d, frame %zu differs:\n--- straight\n%s--- restored\n%s", k,
                             static_cast<std::size_t>(k) + i, straight[static_cast<std::size_t>(k) + i].c_str(), after[i].c_str());
                CHECK(false);
                break;
            }
        }
    }
    CHECK(forced);
    CHECK(navigated);
}

namespace {

// A function's trace, then for every frame of it: capture (through the codec, as a save does),
// restore and continue; the restored game must go on exactly as the straight one.
void expectRoundTripsAtEveryFrame(std::string_view function, int frameCount, const std::function<void(const SessionSnapshot&)>& seen = {})
{
    std::vector<std::string> straight;
    {
        WorldGame w;
        (void)w.joined();
        w.call(function);
        straight = trace(w, frameCount);
    }
    for (int k = 1; k < frameCount; ++k) {
        WorldGame w;
        (void)w.joined();
        w.call(function);
        (void)trace(w, k);
        auto snapshot = w.session->captureSnapshot();
        if (!snapshot) std::fprintf(stderr, "frame %d: %s\n", k, snapshot.error().message.c_str());
        REQUIRE(snapshot.has_value());
        if (seen) seen(*snapshot);
        const std::vector<std::byte> encoded = encodeSessionSnapshot(*snapshot);
        auto decoded = decodeSessionSnapshot(encoded);
        REQUIRE(decoded.has_value());
        CHECK(encodeSessionSnapshot(*decoded) == encoded);
        const Status restored = w.session->restoreSnapshot(*decoded);
        if (!restored) std::fprintf(stderr, "frame %d: %s\n", k, restored.error().message.c_str());
        REQUIRE(restored.has_value());
        const std::vector<std::string> after = trace(w, frameCount - k);
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (after[i] != straight[static_cast<std::size_t>(k) + i]) {
                std::fprintf(stderr, "%.*s captured after frame %d, frame %zu differs:\n--- straight\n%s--- restored\n%s",
                             static_cast<int>(function.size()), function.data(), k, static_cast<std::size_t>(k) + i,
                             straight[static_cast<std::size_t>(k) + i].c_str(), after[i].c_str());
                CHECK(false);
                break;
            }
        }
    }
}

} // namespace

// Following with smoothing and a dead zone, a zoom while following, a scripted movement with a
// concurrent zoom, and following again: every frame round-trips, and the waiters resume when
// (and only when) their operations complete.
SCHUIMM_TEST(Camera_DirectedCameraRoundTripsAtEveryFrame)
{
    constexpr int filmFrames = 24;
    {
        WorldGame w;
        (void)w.joined();
        w.call("film");
        std::string all;
        for (const std::string& frame : trace(w, filmFrames)) all += frame;
        CHECK(all.contains("zoomed\n2.0\n"));
        CHECK(all.contains("filmed\nvec2(500.0, 400.0)\nfollowing\n"));
        CHECK(all.contains("unzoomed\n"));
        CHECK(all.contains("ambled\n"));
    }
    bool following = false;
    bool both = false;
    bool zoomWhileFollowing = false;
    expectRoundTripsAtEveryFrame("film", filmFrames, [&](const SessionSnapshot& s) {
        const CameraDirectionRecord& d = s.world.cameraDirection;
        CHECK_EQ(d.smoothing, 2.5f);
        following |= !s.world.cameraTarget.isNull();
        both |= d.move.has_value() && d.zoom.has_value();
        zoomWhileFollowing |= d.zoom.has_value() && !s.world.cameraTarget.isNull();
    });
    CHECK(following);
    CHECK(both);
    CHECK(zoomWhileFollowing);
}

// The bounds keep the camera from its destination; the requested position is kept, so a later
// zoom-in reveals it, also after a restore.
SCHUIMM_TEST(Camera_RequestedAndEffectivePositionsRoundTrip)
{
    {
        WorldGame w;
        (void)w.joined();
        w.call("overshoot");
        w.frames(7, 0.1);
        const std::string text = w.joined();
        CHECK(text.contains("overshot\n"));
        CHECK(!text.contains("overshot\nvec2(790.0, 590.0)"));
        const Camera2D* camera = w.runtime().context().camera();
        REQUIRE(camera != nullptr);
        w.frames(4, 0.1);
        CHECK(w.joined().contains("vec2(790.0, 590.0)\n"));
    }
    expectRoundTripsAtEveryFrame("overshoot", 11, [](const SessionSnapshot& s) {
        REQUIRE(s.world.camera.has_value());
        if (!s.world.cameraDirection.move && s.world.camera->zoom == 1.0f) {
            CHECK(s.world.camera->requested == (Vec2{790, 590}));
            CHECK(!(s.world.camera->position == s.world.camera->requested));
        }
    });
}

// A camera operation saved while the game is paused kept its time: nothing passed while paused.
// The restored game is not paused (the game pause is transient, Snapshots.md); paused again, the
// operation waits, and it goes on from there.
SCHUIMM_TEST(Camera_OperationsSavedWhilePausedKeepTheirTime)
{
    WorldGame w;
    (void)w.joined();
    w.call("film");
    w.frames(10, 0.1);
    REQUIRE(w.runtime().context().cameraDirection().move.has_value());
    const double elapsed = w.runtime().context().cameraDirection().move->elapsed;
    w.runtime().context().setGamePaused(true);
    w.frames(3, 0.1);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(snapshot->world.cameraDirection.move.has_value());
    REQUIRE(snapshot->world.cameraDirection.zoom.has_value());
    CHECK_EQ(snapshot->world.cameraDirection.move->elapsed, elapsed);
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    w.runtime().context().setGamePaused(true);
    const Camera2D* camera = w.runtime().context().camera();
    REQUIRE(camera != nullptr);
    const Vec2 position = camera->position();
    const float zoom = camera->zoom();
    w.frames(5, 0.1);
    CHECK(camera->position() == position);
    CHECK_EQ(camera->zoom(), zoom);
    REQUIRE(w.runtime().context().cameraDirection().move.has_value());
    CHECK_EQ(w.runtime().context().cameraDirection().move->elapsed, elapsed);
    w.runtime().context().setGamePaused(false);
    w.frames(1, 0.1);
    REQUIRE(w.runtime().context().cameraDirection().move.has_value());
    CHECK(std::fabs(w.runtime().context().cameraDirection().move->elapsed - (elapsed + 0.1)) < 1e-9);
}

SCHUIMM_TEST(Camera_InconsistentCameraStateIsRejected)
{
    WorldGame w;
    (void)w.joined();
    w.call("film");
    w.frames(10, 0.1); // Moving and zooming.
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(snapshot->world.cameraDirection.move.has_value());
    REQUIRE(snapshot->world.cameraDirection.zoom.has_value());
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    expectRejected(w, *snapshot, "requested", "camera", [&](SessionSnapshot& s) { s.world.camera->requested.x = nan; });
    expectRejected(w, *snapshot, "effective", "requested position puts", [](SessionSnapshot& s) { s.world.camera->position.x += 40.0f; });
    expectRejected(w, *snapshot, "smoothing", "smoothing", [](SessionSnapshot& s) { s.world.cameraDirection.smoothing = -1.0f; });
    expectRejected(w, *snapshot, "smoothing nan", "smoothing", [&](SessionSnapshot& s) { s.world.cameraDirection.smoothing = nan; });
    expectRejected(w, *snapshot, "dead zone", "deadZone", [](SessionSnapshot& s) { s.world.cameraDirection.deadZone.y = -0.5f; });
    expectRejected(w, *snapshot, "easing", "easing", [](SessionSnapshot& s) { s.world.cameraDirection.move->easing = 4; });
    expectRejected(w, *snapshot, "zoom easing", "easing", [](SessionSnapshot& s) { s.world.cameraDirection.zoom->easing = 200; });
    expectRejected(w, *snapshot, "elapsed", "elapsed", [](SessionSnapshot& s) {
        s.world.cameraDirection.move->elapsed = s.world.cameraDirection.move->duration;
    });
    expectRejected(w, *snapshot, "negative elapsed", "elapsed", [](SessionSnapshot& s) { s.world.cameraDirection.zoom->elapsed = -0.1; });
    expectRejected(w, *snapshot, "duration", "duration", [](SessionSnapshot& s) { s.world.cameraDirection.move->duration = 0.0; });
    expectRejected(w, *snapshot, "infinite duration", "duration", [](SessionSnapshot& s) {
        s.world.cameraDirection.zoom->duration = std::numeric_limits<double>::infinity();
    });
    expectRejected(w, *snapshot, "start", "camera movement", [&](SessionSnapshot& s) { s.world.cameraDirection.move->start.y = nan; });
    expectRejected(w, *snapshot, "zoom destination", "camera zoom", [](SessionSnapshot& s) { s.world.cameraDirection.zoom->destination = 100.0f; });
    expectRejected(w, *snapshot, "following while moved", "does not follow", [](SessionSnapshot& s) {
        s.world.cameraTarget = SnapshotReference::live(script::snapshot::Domain::Actor, 2);
    });
    expectRejected(w, *snapshot, "no token", "token", [](SessionSnapshot& s) {
        s.world.cameraDirection.move->token = SnapshotReference::null(script::snapshot::Domain::Token);
    });
    expectRejected(w, *snapshot, "shared token", "token", [](SessionSnapshot& s) {
        s.world.cameraDirection.zoom->token = s.world.cameraDirection.move->token;
    });
    expectRejected(w, *snapshot, "another operation's token", "token", [](SessionSnapshot& s) {
        REQUIRE(!s.operations.walks.empty());
        s.world.cameraDirection.move->token = s.operations.walks[0].token;
    });
    // The game still restores the valid snapshot and finishes the film.
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    w.frames(14, 0.1);
    CHECK(w.joined().contains("filmed\nvec2(500.0, 400.0)\nfollowing\n"));
}

namespace {

// Where the camera of `w` is with this requested position and zoom (its room's bounds).
Vec2 effectivePosition(WorldGame& w, Vec2 requested, float zoom)
{
    const Camera2D* live = w.runtime().context().camera();
    REQUIRE(live != nullptr);
    Camera2D camera = *live;
    camera.restore(requested, zoom);
    return camera.position();
}

} // namespace

// The camera must be where its operations put it: a zoom, a requested position or an effective
// position the operations' progress (or the bounds) do not give is refused, also when it is off
// by a fraction of a pixel, and so is an operation whose time or easing changed alone.
SCHUIMM_TEST(Camera_StateAgainstItsOperationsIsChecked)
{
    WorldGame w;
    (void)w.joined();
    w.call("film");
    w.frames(10, 0.1); // Moving (EASE_IN_OUT) and zooming (EASE_OUT).
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(snapshot->world.camera.has_value());
    REQUIRE(snapshot->world.cameraDirection.move.has_value());
    REQUIRE(snapshot->world.cameraDirection.zoom.has_value());
    const CameraMoveRecord& move = *snapshot->world.cameraDirection.move;
    const CameraZoomRecord& zoom = *snapshot->world.cameraDirection.zoom;
    REQUIRE(move.elapsed > 0.0);
    REQUIRE(move.elapsed + 0.05 < move.duration);
    REQUIRE(zoom.elapsed + 0.05 < zoom.duration);
    REQUIRE(move.easing == static_cast<std::uint8_t>(Easing::EaseInOut));
    REQUIRE(zoom.easing == static_cast<std::uint8_t>(Easing::EaseOut));
    REQUIRE(w.session->validateSnapshot(*snapshot).has_value());
    // The camera's own values, kept consistent with each other (the effective position follows
    // the requested position and the zoom), so only the operation is contradicted.
    expectRejected(w, *snapshot, "zoom", "zoom operation puts", [&](SessionSnapshot& s) {
        CameraRecord& camera = *s.world.camera;
        camera.zoom += 0.05f;
        camera.position = effectivePosition(w, camera.requested, camera.zoom);
    });
    expectRejected(w, *snapshot, "requested", "movement puts", [&](SessionSnapshot& s) {
        CameraRecord& camera = *s.world.camera;
        camera.requested.x += 1.0f;
        camera.position = effectivePosition(w, camera.requested, camera.zoom);
    });
    // A hundredth of a pixel: the earlier relative tolerance (1e-3) took several pixels.
    expectRejected(w, *snapshot, "effective", "requested position puts", [](SessionSnapshot& s) { s.world.camera->position.x += 0.01f; });
    expectRejected(w, *snapshot, "effective y", "requested position puts", [](SessionSnapshot& s) { s.world.camera->position.y -= 0.01f; });
    // The operation changed, the camera not.
    expectRejected(w, *snapshot, "movement elapsed", "movement puts", [](SessionSnapshot& s) { s.world.cameraDirection.move->elapsed += 0.05; });
    expectRejected(w, *snapshot, "zoom elapsed", "zoom operation puts", [](SessionSnapshot& s) { s.world.cameraDirection.zoom->elapsed += 0.05; });
    expectRejected(w, *snapshot, "movement easing", "movement puts", [](SessionSnapshot& s) {
        s.world.cameraDirection.move->easing = static_cast<std::uint8_t>(Easing::Linear);
    });
    expectRejected(w, *snapshot, "zoom easing", "zoom operation puts", [](SessionSnapshot& s) {
        s.world.cameraDirection.zoom->easing = static_cast<std::uint8_t>(Easing::Linear);
    });
    expectRejected(w, *snapshot, "movement destination", "movement puts", [](SessionSnapshot& s) { s.world.cameraDirection.move->destination.y += 3.0f; });
    expectRejected(w, *snapshot, "zoom start", "zoom operation puts", [](SessionSnapshot& s) { s.world.cameraDirection.zoom->start += 0.25f; });
    // A session with a camera needs the snapshot's camera.
    expectRejected(w, *snapshot, "no camera", "the snapshot has no camera", [](SessionSnapshot& s) {
        s.world.camera.reset();
        s.world.cameraDirection.move.reset();
        s.world.cameraDirection.zoom.reset();
    });
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    w.frames(14, 0.1);
    CHECK(w.joined().contains("filmed\nvec2(500.0, 400.0)\nfollowing\n"));
}

namespace {

// reframe, captured right after its movement starts (before the movement's first update), in a
// running game or in a paused one (from a coroutine the pause does not hold).
void startReframe(WorldGame& w, bool paused)
{
    (void)w.joined();
    if (paused) {
        w.runtime().context().setGamePaused(true);
        REQUIRE(w.host.start(w.runtime().globals(), "reframe", {}, w.runtime().sessionOwner(), script::Suspension::Allowed, {},
                             script::pauseKeyGlobalUnpauseable)
                    .has_value());
        w.frames(3, 0.1);
    } else {
        w.call("reframe");
        w.frames(1, 0.1);
    }
}

} // namespace

// A movement that has not had its first update yet starts from the camera's effective position,
// while the camera still has its earlier requested position beyond the bounds: a valid state,
// restored and continued as the uninterrupted game, also when the movement began while paused.
SCHUIMM_TEST(Camera_ANewMovementRoundTripsBeforeItsFirstUpdate)
{
    constexpr int frames = 14;
    for (const bool paused : {false, true}) {
        std::vector<std::string> straight;
        {
            WorldGame w;
            startReframe(w, paused);
            w.runtime().context().setGamePaused(false);
            straight = trace(w, frames);
        }
        WorldGame w;
        startReframe(w, paused);
        auto snapshot = w.session->captureSnapshot();
        REQUIRE(snapshot.has_value());
        REQUIRE(snapshot->world.camera.has_value());
        REQUIRE(snapshot->world.cameraDirection.move.has_value());
        const CameraMoveRecord& move = *snapshot->world.cameraDirection.move;
        CHECK_EQ(move.elapsed, 0.0);
        CHECK(snapshot->world.camera->requested == (Vec2{-500, -500}));
        CHECK(move.start == snapshot->world.camera->position);
        CHECK(!(move.start == snapshot->world.camera->requested));
        const std::vector<std::byte> encoded = encodeSessionSnapshot(*snapshot);
        auto decoded = decodeSessionSnapshot(encoded);
        REQUIRE(decoded.has_value());
        const Status restored = w.session->restoreSnapshot(*decoded);
        if (!restored) std::fprintf(stderr, "paused %d: %s\n", paused ? 1 : 0, restored.error().message.c_str());
        REQUIRE(restored.has_value());
        const std::vector<std::string> after = trace(w, frames);
        CHECK_EQ(after.size(), straight.size());
        for (std::size_t i = 0; i < after.size() && i < straight.size(); ++i) {
            if (after[i] != straight[i]) {
                std::fprintf(stderr, "paused %d, frame %zu differs:\n--- straight\n%s--- restored\n%s", paused ? 1 : 0, i,
                             straight[i].c_str(), after[i].c_str());
                CHECK(false);
                break;
            }
        }
        std::string all;
        for (const std::string& frame : after) all += frame;
        CHECK(all.contains("reframed\nvec2(400.0, 300.0)\n"));
    }
}

SCHUIMM_TEST(Operations_RestoredOperationsEndWithTheirCallers)
{
    WorldGame w;
    (void)w.joined();
    w.call("act");
    w.frames(3, 0.1);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    CHECK(!snapshot->operations.walks.empty());
    CHECK(!snapshot->operations.speech.empty());
    CHECK(!snapshot->operations.playbacks.empty());
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    room::ActorInstance* cook = w.runtime().activeRoom()->actor("cook");
    REQUIRE(cook != nullptr);
    CHECK(cook->isWalking());
    CHECK_EQ(w.runtime().context().speechLineCount(), 2u);
    // The session's coroutines end: their walks stop and their lines go (abandon handlers).
    w.host.cancelOwner(w.runtime().sessionOwner());
    CHECK(!cook->isWalking());
    CHECK_EQ(w.runtime().context().speechLineCount(), 0u);
    w.frames(3, 0.1);
    const std::string text = w.joined();
    CHECK(!text.contains("walked"));
    CHECK(!text.contains("chatted"));
    CHECK(!text.contains("narrated"));
}

SCHUIMM_TEST(Operations_InconsistentOperationsAreRejected)
{
    WorldGame w;
    (void)w.joined();
    w.call("act");
    w.frames(22, 0.1); // The cook approaches the fan.
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(!snapshot->operations.interactions.empty());
    REQUIRE(snapshot->operations.interactions[0].handler.isNull());
    const std::string before = describe(w);
    const auto rejects = [&](const char* what, const std::function<void(SessionSnapshot&)>& corrupt) {
        SessionSnapshot copy = *snapshot;
        corrupt(copy);
        const Status status = w.session->restoreSnapshot(copy);
        if (status) std::fprintf(stderr, "%s: not rejected\n", what);
        CHECK(!status.has_value());
        if (!status) CHECK(status.error().code == ErrorCode::InvalidData);
        CHECK_EQ(describe(w), before);
    };
    rejects("walk actor", [](SessionSnapshot& s) { s.operations.walks.push_back({}); });
    rejects("arguments", [](SessionSnapshot& s) { s.operations.interactions[0].arguments.clear(); });
    rejects("argument type", [](SessionSnapshot& s) {
        s.operations.interactions[0].arguments[0] = script::snapshot::boolRecord(true);
    });
    rejects("movement", [](SessionSnapshot& s) {
        s.world.room->actors[0].state.movement.path = {Vec2{std::numeric_limits<float>::infinity(), 0.0f}};
    });
    rejects("request", [](SessionSnapshot& s) {
        s.world.room->actors[0].movementRequest = SnapshotReference::null(script::snapshot::Domain::MovementRequest);
    });
    // The approaching actor (the interaction's walk): its movement must stay one the engine makes.
    const auto approacher = [](SessionSnapshot& s) -> room::ActorInstance::State& {
        REQUIRE(!s.operations.walks.empty());
        REQUIRE(s.operations.walks[0].playerInteraction);
        room::ActorInstance::State& state = s.world.room->actors[s.operations.walks[0].actor.id].state;
        REQUIRE(state.movement.status == room::MovementStatus::Moving);
        REQUIRE(state.movement.mode == room::MovementMode::Navigated);
        return state;
    };
    rejects("waypoint past the path", [&](SessionSnapshot& s) {
        room::MovementState& movement = approacher(s).movement;
        movement.nextWaypoint = movement.path.size();
        movement.travelled = 0.0;
    });
    rejects("off its path", [&](SessionSnapshot& s) { approacher(s).position.y += 10.0f; });
    // Forced: a straight line from where the actor is (otherwise consistent), with a detour, and
    // as the walk of an approach.
    const auto straighten = [](room::ActorInstance::State& state) {
        room::MovementState& movement = state.movement;
        movement.mode = room::MovementMode::Forced;
        movement.requested = movement.resolved;
        movement.path = {state.position, movement.resolved};
        movement.nextWaypoint = 1;
        movement.travelled = 0.0;
    };
    rejects("forced detour", [&](SessionSnapshot& s) {
        room::ActorInstance::State& state = approacher(s);
        straighten(state);
        state.movement.path.insert(state.movement.path.begin() + 1, state.position + Vec2{40, 30});
    });
    {
        SessionSnapshot copy = *snapshot;
        straighten(approacher(copy));
        const Status status = w.session->restoreSnapshot(copy);
        REQUIRE(!status.has_value());
        CHECK(status.error().code == ErrorCode::InvalidData);
        CHECK(status.error().message.contains("an approach is never forced"));
        CHECK_EQ(describe(w), before);
    }
    rejects("recorded", [](SessionSnapshot& s) { s.operations.recorded.push_back(s.operations.interactions[0].completion); });
    rejects("speech line", [](SessionSnapshot& s) {
        SpeechLineRecord line;
        line.id = 999;
        line.font = "ui";
        s.operations.speech.push_back(line);
    });
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
}

SCHUIMM_TEST(Operations_LifecycleHandlersAreStillWatchedAfterARestore)
{
    WorldGame w; // The kitchen's ready() waits; start_game() has ended.
    (void)w.joined();
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    CHECK(snapshot->lifecycle.started);
    CHECK(!snapshot->lifecycle.ready.isNull());
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    w.frames(3, 0.1);
    // ready() goes on where it was (once), and its end is noticed like any other.
    CHECK_EQ(w.joined(), std::string("kitchen settled\n"));
    CHECK(!w.session->failure().has_value());
    // The restored game can still change rooms (the lifecycle runs normally after a restore).
    w.call("leave");
    w.frames(4, 0.0);
    CHECK_EQ(w.joined(), std::string("kitchen exit\ngarden init\ngarden ready\n"));
    // And restart and quit as before.
    w.call("again");
    w.frames(2, 0.0);
    CHECK_EQ(w.session->restarts(), 1u);
}


SCHUIMM_TEST(Operations_EveryPendingOperationHasOneProducer)
{
    using script::snapshot::Domain;
    WorldGame w;
    (void)w.joined();
    w.call("act");
    // The cook walks; two lines are said.
    auto snapshot = captureWhen(w, actFrames, [](const SessionSnapshot& s) {
        return s.operations.walks.size() == 1 && s.operations.speech.size() == 2;
    });
    REQUIRE(snapshot.has_value());
    const SessionSnapshot& s0 = *snapshot;
    expectRejected(w, s0, "walk removed", "nothing resolves", [](SessionSnapshot& s) { s.operations.walks.clear(); });
    expectRejected(w, s0, "line removed", "nothing resolves", [](SessionSnapshot& s) { s.operations.speech.pop_back(); });
    expectRejected(w, s0, "two producers", "two operations", [](SessionSnapshot& s) {
        s.operations.speech[0].token = s.operations.walks[0].token;
    });
    expectRejected(w, s0, "lifecycle", "lifecycle handler", [](SessionSnapshot& s) { s.lifecycle.ready = s.operations.walks[0].token; });
    expectRejected(w, s0, "not awaitable", nullptr, [](SessionSnapshot& s) {
        s.script.tokens[s.operations.walks[0].token.id].awaitable = false;
    });
    expectRejected(w, s0, "orphan", "nothing resolves", [](SessionSnapshot& s) { s.script.tokens.push_back({}); });
    REQUIRE(w.session->restoreSnapshot(s0).has_value());
}

SCHUIMM_TEST(Operations_WalksAndInteractionsBelongToTheirActors)
{
    using script::snapshot::Domain;
    WorldGame w;
    (void)w.joined();
    w.call("act");
    // Both cooks walk: the cook to the fan, cook_2 approaching it.
    auto both = captureWhen(w, actFrames, [](const SessionSnapshot& s) {
        return s.operations.walks.size() == 2 && s.operations.walks[0].request.state == SnapshotReference::State::Live &&
               s.operations.walks[1].request.state == SnapshotReference::State::Live;
    });
    REQUIRE(both.has_value());
    expectRejected(w, *both, "swapped requests", "its actor's walk", [](SessionSnapshot& s) {
        std::swap(s.operations.walks[0].request, s.operations.walks[1].request);
    });
    // The cook approaches the fan to interact.
    auto approaching = captureWhen(w, actFrames, [](const SessionSnapshot& s) {
        return !s.operations.interactions.empty() && !s.operations.interactions[0].approach.isNull();
    });
    REQUIRE(approaching.has_value());
    expectRejected(w, *approaching, "approach without interaction", "approach walk", [](SessionSnapshot& s) {
        s.operations.walks[walkOf(s, s.operations.interactions[0].approach)].playerInteraction = false;
    });
    expectRejected(w, *approaching, "approach of another actor", "its actor's walk", [](SessionSnapshot& s) {
        const SnapshotReference cook = s.operations.interactions[0].actor;
        s.operations.interactions[0].actor = SnapshotReference::live(Domain::Actor, cook.id == 0 ? 1 : 0);
    });
    // The fan's inspect() runs as the interaction's handler.
    auto handling = captureWhen(w, actFrames, [](const SessionSnapshot& s) {
        return !s.operations.interactions.empty() && s.operations.interactions[0].handler.state == SnapshotReference::State::Live;
    });
    REQUIRE(handling.has_value());
    const SnapshotReference handler = handling->operations.interactions[0].handler;
    std::optional<script::snapshot::SnapshotId> other; // Another coroutine (the kitchen clock or the ticker).
    for (std::size_t i = 0; i < handling->script.coroutines.size(); ++i) {
        if (i != handler.id && handling->script.coroutines[i].completion.isNull()) other = static_cast<script::snapshot::SnapshotId>(i);
    }
    REQUIRE(other.has_value());
    expectRejected(w, *handling, "another coroutine", "target's handler", [&](SessionSnapshot& s) {
        s.operations.interactions[0].handler = SnapshotReference::live(Domain::Coroutine, *other);
    });
    // (The script layer already refuses a behaviour function running for another behaviour.)
    expectRejected(w, *handling, "another behaviour", nullptr, [&](SessionSnapshot& s) {
        s.script.coroutines[handler.id].behaviour = s.world.interfaces[0].behaviour;
    });
    expectRejected(w, *handling, "another completion", nullptr, [&](SessionSnapshot& s) {
        std::swap(s.script.coroutines[handler.id].completion, s.script.coroutines[*other].completion);
    });
    expectRejected(w, *handling, "ended handler", "ended handler", [](SessionSnapshot& s) {
        s.script.staleCoroutines = std::max(s.script.staleCoroutines, 1u);
        s.operations.interactions[0].handler = SnapshotReference::stale(Domain::Coroutine, 0);
    });
    REQUIRE(w.session->restoreSnapshot(*handling).has_value());
}

// The interface fade of a snapshot: its opacity operation, or null.
PropertyOperationRecord* interfaceFade(SessionSnapshot& s)
{
    for (PropertyOperationRecord& operation : s.operations.propertyOperations) {
        if (operation.target.domain == script::snapshot::Domain::Interface &&
            operation.property == static_cast<std::uint8_t>(AnimatedProperty::Opacity)) {
            return &operation;
        }
    }
    return nullptr;
}

// The same, for a snapshot that has one (checked first); GCC sees no null to dereference.
PropertyOperationRecord& fadeOf(SessionSnapshot& s)
{
    static PropertyOperationRecord none;
    PropertyOperationRecord* fade = interfaceFade(s);
    return fade != nullptr ? *fade : none;
}

SCHUIMM_TEST(Operations_FadesMustArrive)
{
    WorldGame w;
    (void)w.joined();
    w.call("act");
    // The hud fades out (an interface opacity operation that hides it); the room is not faded.
    auto hud = captureWhen(w, actFrames, [](const SessionSnapshot& s) {
        return interfaceFade(const_cast<SessionSnapshot&>(s)) != nullptr && s.world.roomFade.token.isNull();
    });
    REQUIRE(hud.has_value());
    REQUIRE(interfaceFade(*hud) != nullptr);
    REQUIRE(fadeOf(*hud).hideOnCompletion);
    expectRejected(w, *hud, "interface fade without token", "null reference", [](SessionSnapshot& s) {
        fadeOf(s).token = SnapshotReference::null(script::snapshot::Domain::Token);
    });
    expectRejected(w, *hud, "interface fade half way that hides", "hideOnCompletion", [](SessionSnapshot& s) {
        std::get<LevelChange>(fadeOf(s).change).destination = 0.5f;
    });
    expectRejected(w, *hud, "hidden interface fading out", "hideOnCompletion", [](SessionSnapshot& s) { s.world.interfaces[0].visible = false; });
    expectRejected(w, *hud, "interface opacity elsewhere", "not where", [](SessionSnapshot& s) {
        s.world.interfaces[0].opacity = 1.0f - s.world.interfaces[0].opacity * 0.5f;
    });
    expectRejected(w, *hud, "interface opacity out of range", "invalid opacity", [](SessionSnapshot& s) {
        s.world.interfaces[0].opacity = 1.5f;
    });
    expectRejected(w, *hud, "settled room fade with token", "unfinished fade", [](SessionSnapshot& s) {
        s.world.roomFade.token = fadeOf(s).token;
    });
    // The room fades out.
    auto room = captureWhen(w, actFrames, [](const SessionSnapshot& s) { return !s.world.roomFade.token.isNull(); });
    REQUIRE(room.has_value());
    REQUIRE(room->world.roomFade.amount != room->world.roomFade.target);
    expectRejected(w, *room, "room stopped", "cannot arrive", [](SessionSnapshot& s) { s.world.roomFade.rate = 0.0; });
    expectRejected(w, *room, "room crawling", "cannot arrive", [](SessionSnapshot& s) { s.world.roomFade.rate = 1e-300; });
    expectRejected(w, *room, "room half way", "cannot arrive", [](SessionSnapshot& s) { s.world.roomFade.target = 0.5f; });
    expectRejected(w, *room, "room token dropped", "nothing resolves", [](SessionSnapshot& s) {
        s.world.roomFade.token = SnapshotReference::null(script::snapshot::Domain::Token);
    });
    REQUIRE(w.session->restoreSnapshot(*room).has_value());
}

// Changed minds: a walk replaced by another, an interface fading in told to fade out at opacity 0
// (a pending fade at its target), a room fade replaced (its token recorded, not yet delivered)
// and an interaction whose handler walks its actor on (its arrival request replaced). All of it
// is legitimate.
SCHUIMM_TEST(Operations_ReplacedOperationsRoundTrip)
{
    constexpr int frames = 30;
    std::vector<std::string> straight;
    {
        WorldGame w;
        (void)w.joined();
        w.call("change_minds");
        straight = trace(w, frames);
        std::string all;
        for (const std::string& frame : straight) all += frame;
        for (const char* line : {"strolled\nvec2(150.0, 300.0)", "hud gone", "darkened", "shooed", "peeked True"}) {
            if (!all.contains(line)) std::fprintf(stderr, "missing: %s\n", line);
            CHECK(all.contains(line));
        }
    }
    struct {
        bool staleRequest = false, fadeAtTarget = false, recordedFade = false;
    } seen;
    for (int k = 0; k < frames; ++k) {
        WorldGame w;
        (void)w.joined();
        w.call("change_minds");
        (void)trace(w, k);
        auto snapshot = w.session->captureSnapshot();
        if (!snapshot) std::fprintf(stderr, "frame %d: %s\n", k, snapshot.error().message.c_str());
        REQUIRE(snapshot.has_value());
        for (const InteractionRecord& interaction : snapshot->operations.interactions) {
            seen.staleRequest |= interaction.arrivalRequest.state == SnapshotReference::State::Stale &&
                                 interaction.handler.state == SnapshotReference::State::Live;
        }
        if (const PropertyOperationRecord* fade = interfaceFade(*snapshot)) {
            const auto& change = std::get<LevelChange>(fade->change);
            seen.fadeAtTarget |= change.start == change.destination && snapshot->world.interfaces[0].opacity == change.destination;
        }
        seen.recordedFade |= !snapshot->operations.recorded.empty() && !snapshot->world.roomFade.token.isNull();
        const Status restored = w.session->restoreSnapshot(*snapshot);
        if (!restored) std::fprintf(stderr, "frame %d: %s\n", k, restored.error().message.c_str());
        REQUIRE(restored.has_value());
        const std::vector<std::string> after = trace(w, frames - k);
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (after[i] != straight[static_cast<std::size_t>(k) + i]) {
                std::fprintf(stderr, "captured after frame %d, frame %zu differs:\n--- straight\n%s--- restored\n%s", k,
                             static_cast<std::size_t>(k) + i, straight[static_cast<std::size_t>(k) + i].c_str(), after[i].c_str());
                CHECK(false);
                break;
            }
        }
    }
    CHECK(seen.staleRequest);
    CHECK(seen.fadeAtTarget);
    CHECK(seen.recordedFade);
}

// --- audio (Snapshots.md, "Audio") -----------------------------------------------------------------


SCHUIMM_TEST(Audio_ARestoredGameContinuesItsSoundsExactly)
{
    std::vector<std::string> straight;
    {
        WorldGame w; // No device: every playback is simulated on the game clock.
        (void)w.joined();
        w.call("noise");
        straight = trace(w, noiseFrames);
        std::string all;
        for (const std::string& frame : straight) all += frame;
        for (const char* line : {"knocked True", "hum over", "hushed", "quiet"}) {
            if (!all.contains(line)) std::fprintf(stderr, "missing: %s\n", line);
            CHECK(all.contains(line));
        }
        CHECK(straight.back().contains("music '' paused 0\n"));
    }
    struct {
        bool crossfade = false, paused = false, ended = false, voice = false, music = false;
    } seen;
    for (int k = 1; k < noiseFrames; ++k) {
        WorldGame w;
        (void)w.joined();
        w.call("noise");
        (void)trace(w, k);
        auto snapshot = w.session->captureSnapshot();
        if (!snapshot) std::fprintf(stderr, "frame %d: %s\n", k, snapshot.error().message.c_str());
        REQUIRE(snapshot.has_value());
        const AudioSnapshot& a = snapshot->audio;
        seen.crossfade |= a.music.voices[0].active && a.music.voices[1].active;
        seen.music |= !a.music.track.empty();
        for (const SoundRecord& sound : a.sounds) {
            seen.paused |= sound.paused;
            seen.ended |= sound.ended && !sound.token.isNull();
        }
        for (const SpeechLineRecord& line : snapshot->operations.speech) seen.voice |= !line.voice.isNull();
        const Status restored = w.session->restoreSnapshot(*snapshot);
        if (!restored) std::fprintf(stderr, "frame %d: %s\n", k, restored.error().message.c_str());
        REQUIRE(restored.has_value());
        const std::vector<std::string> after = trace(w, noiseFrames - k);
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (after[i] != straight[static_cast<std::size_t>(k) + i]) {
                std::fprintf(stderr, "captured after frame %d, frame %zu differs:\n--- straight\n%s--- restored\n%s", k,
                             static_cast<std::size_t>(k) + i, straight[static_cast<std::size_t>(k) + i].c_str(), after[i].c_str());
                CHECK(false);
                break;
            }
        }
    }
    CHECK(seen.crossfade);
    CHECK(seen.music);
    CHECK(seen.paused);
    CHECK(seen.ended);
    CHECK(seen.voice);
}

SCHUIMM_TEST(Audio_AudibleSoundsStartAgainWhereTheyWereHeard)
{
    Logger logger{LogLevel::Off};
    auto backend = std::make_unique<ManualAudioBackend>();
    ManualAudioBackend& manual = *backend;
    auto device = AudioDevice::create(std::move(backend), logger);
    REQUIRE(device.has_value());
    AudioDevice& audio = **device;
    WorldGame w(&audio);
    (void)w.joined();
    w.call("noise");
    w.frames(1, 0.1);
    manual.render(800); // 0.1 s heard of every playback.
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(snapshot->audio.sounds.size() == std::size_t{4});
    for (const SoundRecord& sound : snapshot->audio.sounds) CHECK_NEAR(sound.position, 0.1, 1e-6);
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    // New voices, at the positions heard, at their volumes.
    GameAudio& restored = w.runtime().audio();
    const auto sounds = restored.capture();
    REQUIRE(sounds.size() == std::size_t{4});
    for (const GameAudio::Saved& sound : sounds) {
        CHECK(restored.isAudible(sound.handle));
        const auto position = audio.playbackPosition(restored.instance(sound.handle));
        REQUIRE(position.has_value());
        CHECK_NEAR(*position, 0.1, 1e-6);
    }
    CHECK_NEAR(audio.volume(restored.instance(sounds[0].handle)), 0.5, 1e-6);
    CHECK_EQ(w.runtime().music().track(), std::string("tune"));
    // The knock ends when the rest of it has been heard: 0.4 s more, not 0.5 s.
    manual.render(3000);
    w.frames(1, 0.0);
    CHECK_EQ(w.joined(), std::string());
    manual.render(250);
    w.frames(2, 0.0);
    CHECK_EQ(w.joined(), std::string("knocked True\nhum over\n"));
    // A paused playback is restored paused.
    auto paused = w.session->captureSnapshot();
    REQUIRE(paused.has_value());
    CHECK(paused->audio.sounds[0].paused);
    REQUIRE(w.session->restoreSnapshot(*paused).has_value());
    const auto again = w.runtime().audio().capture();
    CHECK(again[0].paused);
    CHECK(audio.state(w.runtime().audio().instance(again[0].handle)) == PlaybackState::Paused);
}

SCHUIMM_TEST(Audio_ASimulatedGameIsHeardWhenRestoredWithADevice)
{
    WorldGame silent;
    (void)silent.joined();
    silent.call("noise");
    silent.frames(3, 0.1);
    auto snapshot = silent.session->captureSnapshot();
    REQUIRE(snapshot.has_value());

    Logger logger{LogLevel::Off};
    auto device = AudioDevice::create(std::make_unique<ManualAudioBackend>(), logger);
    REQUIRE(device.has_value());
    WorldGame heard(device->get());
    (void)heard.joined();
    const Status restored = heard.session->restoreSnapshot(*snapshot);
    if (!restored) std::fprintf(stderr, "%s\n", restored.error().message.c_str());
    REQUIRE(restored.has_value());
    GameAudio& audio = heard.runtime().audio();
    const auto sounds = audio.capture();
    REQUIRE(sounds.size() == snapshot->audio.sounds.size());
    for (std::size_t i = 0; i < sounds.size(); ++i) {
        CHECK(audio.isAudible(sounds[i].handle));
        const auto position = (*device)->playbackPosition(audio.instance(sounds[i].handle));
        REQUIRE(position.has_value());
        CHECK_NEAR(*position, snapshot->audio.sounds[i].position, 1e-3);
    }
}

SCHUIMM_TEST(Audio_InconsistentAudioIsRejected)
{
    WorldGame w;
    (void)w.joined();
    w.call("noise");
    w.frames(8, 0.1); // Crossfading; the effect paused.
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(snapshot->audio.music.voices[0].active && snapshot->audio.music.voices[1].active);
    const std::string before = describe(w);
    const auto rejects = [&](const char* what, const std::function<void(SessionSnapshot&)>& corrupt) {
        SessionSnapshot copy = *snapshot;
        corrupt(copy);
        const Status status = w.session->restoreSnapshot(copy);
        if (status) std::fprintf(stderr, "%s: not rejected\n", what);
        CHECK(!status.has_value());
        if (!status) CHECK(status.error().code == ErrorCode::InvalidData);
        CHECK_EQ(describe(w), before);
    };
    rejects("position", [](SessionSnapshot& s) { s.audio.sounds[0].position = 0.75; });
    rejects("negative position", [](SessionSnapshot& s) { s.audio.sounds[0].position = -0.1; });
    rejects("recording", [](SessionSnapshot& s) { s.audio.sounds[0].recording = "missing"; });
    rejects("bus", [](SessionSnapshot& s) { s.audio.sounds[0].bus = static_cast<AudioBus>(7); });
    rejects("volume", [](SessionSnapshot& s) { s.audio.sounds[0].volume = std::numeric_limits<float>::quiet_NaN(); });
    rejects("music sound", [](SessionSnapshot& s) {
        s.audio.music.voices[0].sound = SnapshotReference::live(script::snapshot::Domain::Sound, 0);
    });
    rejects("music track", [](SessionSnapshot& s) { s.audio.music.track = "door"; });
    rejects("music gain", [](SessionSnapshot& s) { s.audio.music.voices[1].gain = 2.0f; });
    rejects("sound reference", [](SessionSnapshot& s) {
        s.audio.music.voices[1].sound = SnapshotReference::live(script::snapshot::Domain::Sound, 99);
    });
    // Fades that cannot arrive, and targets that do not fit the voices' roles.
    const MusicRecord& music = snapshot->audio.music;
    const std::size_t in = music.voices[0].track == music.track ? 0 : 1;
    const std::size_t out = 1 - in;
    REQUIRE(music.voices[out].gain > 0.0f);
    REQUIRE(music.voices[out].gain != music.voices[out].target);
    expectRejected(w, *snapshot, "music stopped", "cannot arrive", [&](SessionSnapshot& s) { s.audio.music.voices[out].rate = 0.0; });
    expectRejected(w, *snapshot, "music crawling", "cannot arrive", [&](SessionSnapshot& s) { s.audio.music.voices[out].rate = 1e-12; });
    expectRejected(w, *snapshot, "music half way", "cannot arrive", [&](SessionSnapshot& s) { s.audio.music.voices[out].target = 0.5f; });
    expectRejected(w, *snapshot, "logical fading out", "cannot arrive", [&](SessionSnapshot& s) { s.audio.music.voices[in].target = 0.0f; });
    expectRejected(w, *snapshot, "silent voice kept", "cannot arrive", [&](SessionSnapshot& s) { s.audio.music.voices[out].gain = 0.0f; });
    // A looping sound ends only when stopped: nothing waits for it.
    std::optional<std::size_t> loop;
    for (std::size_t i = 0; i < snapshot->audio.sounds.size(); ++i) {
        if (snapshot->audio.sounds[i].loop && snapshot->audio.sounds[i].owner.state == SnapshotReference::State::Live) loop = i;
    }
    REQUIRE(loop.has_value());
    expectRejected(w, *snapshot, "looping sound waited", "looping sound", [&](SessionSnapshot& s) {
        s.script.tokens.push_back({});
        s.audio.sounds[*loop].token = SnapshotReference::live(script::snapshot::Domain::Token, static_cast<script::snapshot::SnapshotId>(s.script.tokens.size() - 1));
    });
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    w.frames(30, 0.1);
    CHECK(w.joined().contains("quiet"));
}

// --- the session (Snapshots.md, "The session API", "Playtime") -------------------------------------

namespace {

// Adds `text` to the world game's global script.
void appendGlobal(const WorldGame& g, std::string_view text)
{
    auto global = fs::readFile(path::join(g.root, "Scripts/Global.sch"));
    REQUIRE(global.has_value());
    std::string all(reinterpret_cast<const char*>(global->data()), global->size());
    all += text;
    g.write("Scripts/Global.sch", all);
}

void addHalt(const WorldGame& g)
{
    appendGlobal(g, "\nfunc halt():\n\tstop_animation(get_actor(\"cook_2\"))\n");
}

} // namespace

// Milestone 4.10 Part I: playback positions are exact integers checked against their clips.
SCHUIMM_TEST(Animation_PlaybackStateIsCheckedAgainstItsClip)
{
    constexpr std::uint64_t U = animation::timelineUnitsPerFrame;
    WorldGame w(nullptr, std::nullopt, addHalt);
    (void)w.joined();
    w.call("wave"); // cook_2 waves: 18 timeline frames at 60 FPS, not looping, awaited.
    w.frames(3, 0.0173);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(snapshot->operations.playbacks.size() == 1);
    const PlaybackRecord record = snapshot->operations.playbacks[0];
    const std::size_t waver = record.entity.id;
    const animation::AnimationPlayer::State waving = snapshot->world.room->actors[waver].state.channels.channels[0].playback;
    REQUIRE(waving.status == animation::PlaybackStatus::Playing);
    REQUIRE(waving.generation == record.generation);
    // Part way into a timeline frame: the fraction is saved, not rounded away.
    CHECK(waving.position % U != 0);
    const std::string before = describe(w);
    const auto rejects = [&](const char* what, std::string_view message, const std::function<void(SessionSnapshot&)>& corrupt) {
        SessionSnapshot copy = *snapshot;
        corrupt(copy);
        const Status status = w.session->restoreSnapshot(copy);
        if (status) std::fprintf(stderr, "%s: not rejected\n", what);
        CHECK(!status.has_value());
        if (!status) {
            CHECK(status.error().code == ErrorCode::InvalidData);
            if (!status.error().message.contains(message)) std::fprintf(stderr, "%s: %s\n", what, status.error().message.c_str());
            CHECK(status.error().message.contains(message));
        }
        CHECK_EQ(describe(w), before);
    };
    const auto actor = [&](SessionSnapshot& s) -> animation::AnimationPlayer::State& {
        return s.world.room->actors[waver].state.channels.channels[0].playback;
    };
    rejects("at the end", "does not fit its clip", [&](SessionSnapshot& s) { actor(s).position = 18 * U; });
    rejects("past the end", "does not fit its clip", [&](SessionSnapshot& s) { actor(s).position = 18 * U + 1; });
    rejects("huge", "does not fit its clip", [&](SessionSnapshot& s) { actor(s).position = ~std::uint64_t{0}; });
    // (A finished playback has reported its end: the reports are made to match, so the clip is checked.)
    rejects("finished early", "does not fit its clip", [&](SessionSnapshot& s) {
        actor(s).status = animation::PlaybackStatus::Finished;
        s.world.room->actors[waver].state.channels.channels[0].reportedGeneration = actor(s).generation;
    });
    rejects("stopped with progress", "does not fit its clip", [&](SessionSnapshot& s) { actor(s).status = animation::PlaybackStatus::Stopped; });
    rejects("looping finished", "does not fit its clip", [&](SessionSnapshot& s) {
        animation::AnimationPlayer::State& idle = s.world.room->actors[0].state.channels.channels[0].playback; // The cook idles (30 frames).
        idle.status = animation::PlaybackStatus::Finished;
        idle.position = 30 * U;
        s.world.room->actors[0].state.channels.channels[0].reportedGeneration = idle.generation;
    });
    rejects("object past its loop", "does not fit its clip", [](SessionSnapshot& s) {
        room::RoomObject::State& fan = std::ranges::find(s.world.room->objects, std::string("fan"), &ObjectRecord::id)->state;
        fan.artwork.channels.channels[0].playback.position = 12 * U; // spin: two exposures of 6.
    });
    rejects("layer past its loop", "does not fit its clip", [](SessionSnapshot& s) {
        LayerRecord& pennant = *std::ranges::find(s.world.room->layers, std::string("pennant"), &LayerRecord::id);
        pennant.state.artwork.channels.channels[0].playback.position = 12 * U + 5;
    });
    // The operation's playback must be the actor's current or an earlier one, never a stopped one.
    rejects("newer operation", "is newer than the entity's playback", [](SessionSnapshot& s) {
        s.operations.playbacks[0].generation += 1;
    });
    rejects("stopped playback", "names a stopped playback", [&](SessionSnapshot& s) {
        actor(s).status = animation::PlaybackStatus::Stopped;
        actor(s).position = 0;
    });
    // Review corrections: an operation still waiting names the current, unreported playback, its
    // awaitability matches the clip's looping, and no playback has two operations.
    const auto channel = [&](SessionSnapshot& s) -> room::AnimationChannels::ChannelState& {
        return s.world.room->actors[waver].state.channels.channels[0];
    };
    rejects("waiting for a finished playback", "names a playback that has ended", [&](SessionSnapshot& s) {
        actor(s).status = animation::PlaybackStatus::Finished;
        actor(s).position = 18 * U;
        channel(s).reportedGeneration = actor(s).generation;
    });
    rejects("waiting for an older playback", "names a playback that has ended", [&](SessionSnapshot& s) {
        actor(s).generation += 1;
        channel(s).reportedGeneration += 1;
    });
    // (Awaited by the coroutine, so the script snapshot's own check refuses it first; the other
    // way round, see Animation_RestoredRetargetedRigMatchesUninterruptedPlayback.)
    rejects("an unawaitable wave", "cannot be awaited", [&](SessionSnapshot& s) {
        s.script.tokens[s.operations.playbacks[0].token.id].awaitable = false;
    });
    rejects("two operations", "playback 1", [&](SessionSnapshot& s) { s.operations.playbacks.push_back(s.operations.playbacks[0]); });
    rejects("a playing playback reported", "an active playback already reported", [&](SessionSnapshot& s) {
        channel(s).reportedGeneration = actor(s).generation;
    });
    // Just inside the clip is fine, fraction and all; then the game goes on from the real state.
    {
        SessionSnapshot copy = *snapshot;
        actor(copy).position = 18 * U - 1;
        REQUIRE(w.session->restoreSnapshot(copy).has_value());
        CHECK_EQ(w.runtime().activeRoom()->actor("cook_2")->player().position(), 18 * U - 1);
    }
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    w.frames(30, 0.0173);
    CHECK(w.joined().contains("waved"));
    // A restored playback that is stopped reports its end: its waiter is cancelled (the operation
    // record goes), it never completes.
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    (void)w.joined();
    CHECK_EQ(w.runtime().context().pendingPlaybacks(), std::size_t{1});
    w.call("halt");
    w.frames(30, 0.0173);
    CHECK(!w.joined().contains("waved"));
    CHECK_EQ(w.runtime().context().pendingPlaybacks(), std::size_t{0});
    CHECK(w.errors.empty());
}

// Restored playback continues exactly like playback that was never interrupted, through the end
// of a non-looping clip and the completion of the operation waiting for it.
SCHUIMM_TEST(Animation_RestoredPlaybackMatchesUninterruptedPlayback)
{
    const double steps[] = {0.0173, 0.0041, 0.0291, 0.0069, 0.0333, 0.0101};
    std::vector<std::string> straight;
    {
        WorldGame w;
        (void)w.joined();
        w.call("wave");
        w.frames(2, 0.0173);
        std::string all;
        for (int i = 0; i < 24; ++i) {
            w.frames(1, steps[i % 6]);
            straight.push_back(describe(w) + w.joined());
            all += straight.back();
        }
        CHECK(all.contains("waved"));
        CHECK(straight.back().contains("playbacks 0"));
    }
    WorldGame w;
    (void)w.joined();
    w.call("wave");
    w.frames(2, 0.0173);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    w.frames(5, 0.05); // Diverge, then go back.
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    (void)w.joined();
    for (int i = 0; i < 24; ++i) {
        w.frames(1, steps[i % 6]);
        CHECK_EQ(describe(w) + w.joined(), straight[static_cast<std::size_t>(i)]);
    }
}

// A gesture on its own channel while the actor walks on base, saved part way: the restored game
// goes on exactly like the uninterrupted one (positions, generations, precedences, the operation).
SCHUIMM_TEST(Animation_RestoredChannelsMatchUninterruptedPlayback)
{
    const double steps[] = {0.0173, 0.0041, 0.0291, 0.0069, 0.0333, 0.0101};
    std::vector<std::string> straight;
    {
        WorldGame w;
        (void)w.joined();
        w.call("gesture");
        w.frames(2, 0.0173);
        std::string all;
        for (int i = 0; i < 60; ++i) {
            w.frames(1, steps[i % 6]);
            straight.push_back(describe(w) + w.joined());
            all += straight.back();
        }
        CHECK(all.contains("walked wave"));
        CHECK(all.contains("gestured"));
        CHECK(all.contains("[gesture wave 3 ")); // Finished, held.
        CHECK(straight.back().contains("playbacks 0"));
    }
    WorldGame w;
    (void)w.joined();
    w.call("gesture");
    w.frames(2, 0.0173);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(snapshot->operations.playbacks.size() == 1);
    CHECK_EQ(snapshot->operations.playbacks[0].channel, std::string("gesture"));
    w.frames(5, 0.05); // Diverge, then go back.
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    (void)w.joined();
    for (int i = 0; i < 60; ++i) {
        w.frames(1, steps[i % 6]);
        CHECK_EQ(describe(w) + w.joined(), straight[static_cast<std::size_t>(i)]);
    }
    // An operation on a channel the entity does not have is rejected.
    SessionSnapshot bad = *snapshot;
    bad.operations.playbacks[0].channel = "face";
    const Status status = w.session->restoreSnapshot(bad);
    REQUIRE(!status.has_value());
    CHECK(status.error().message.contains("the entity has no channel 'face'"));
}

// A walk whose drawings alternate between two pages of a spritesheet, saved while the second
// page is shown: the restored game shows the same sprite and continues like the uninterrupted one.
SCHUIMM_TEST(Animation_RestoresAWalkOnItsSecondTexturePage)
{
    const auto twoPages = [](const WorldGame& g) {
        g.write("Art/page2.png", test::opaquePng(32, 32));
        g.write("Art/cook.sprites.json", R"({ "version": 1,
  "pages": { "first": "Art/sheet.png", "second": "Art/page2.png" },
  "grids": [ { "page": "first", "origin": [0, 0], "cell_size": [16, 32], "columns": 2, "rows": 1, "pivot": [8, 32],
               "names": ["stand", "step_1"] },
             { "page": "second", "origin": [0, 0], "cell_size": [16, 32], "columns": 2, "rows": 1, "pivot": [8, 32],
               "names": ["step_2", "step_3"] } ] })");
        g.write("Art/cook.anim.json", R"({ "version": 1, "spritesheets": { "cook": "Art/cook.sprites.json" }, "clips": {
  "idle": { "fps": 2, "loop": true, "frames": [ { "sheet": "cook", "sprite": "stand" } ] },
  "walk": { "fps": 24, "loop": true, "frames": [ { "sheet": "cook", "sprite": "step_1", "hold": 2 },
                                                 { "sheet": "cook", "sprite": "step_2", "hold": 3 },
                                                 { "sheet": "cook", "sprite": "step_1", "hold": 2 },
                                                 { "sheet": "cook", "sprite": "step_3" } ] },
  "wave": { "fps": 12, "loop": false, "frames": [ { "sheet": "cook", "sprite": "stand", "hold": 3 } ] } } })");
    };
    const std::vector<script::Value> to = {script::Value::fromVec2(420.0, 330.0)};
    const auto walker = [](WorldGame& g) -> const room::ActorInstance& { return *g.runtime().activeRoom()->actor("cook_2"); };
    const auto onSecondPage = [&](WorldGame& g) { return walker(g).player().currentSprite().image.view() == "Art/page2.png"; };
    // Walk until the second page has shown for a little while, at an uneven frame rate.
    const auto walkToSecondPage = [&](WorldGame& g) {
        (void)g.joined();
        g.call("stroll", to);
        int guard = 0;
        while (!(walker(g).isWalking() && onSecondPage(g) && walker(g).player().position() % animation::timelineUnitsPerFrame != 0) &&
               ++guard < 200) {
            g.frames(1, 0.0137);
        }
        REQUIRE(walker(g).isWalking());
        REQUIRE(onSecondPage(g));
    };
    std::vector<std::string> straight;
    {
        WorldGame w(nullptr, std::nullopt, twoPages);
        walkToSecondPage(w);
        std::string all;
        for (int i = 0; i < 100; ++i) { // Past the arrival (about 1.8 s of walking in all).
            w.frames(1, 0.0213);
            straight.push_back(describe(w) + w.joined());
            all += straight.back();
        }
        CHECK(all.contains("strolled"));
    }
    WorldGame w(nullptr, std::nullopt, twoPages);
    walkToSecondPage(w);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    const animation::AnimationPlayer::State saved = walker(w).player().state();
    w.frames(12, 0.05); // Diverge, then go back.
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    (void)w.joined();
    CHECK(walker(w).player().state() == saved);
    CHECK(onSecondPage(w));
    for (int i = 0; i < 100; ++i) {
        w.frames(1, 0.0213);
        CHECK_EQ(describe(w) + w.joined(), straight[static_cast<std::size_t>(i)]);
    }
}

// Spritesheets are resources and their pages media of the compatibility fingerprint, every page
// whether a clip uses it or not.
SCHUIMM_TEST(Manifest_SpritesheetsAndTheirPagesAreFingerprinted)
{
    WorldGame w;
    const AssetPath game = AssetPath::parse("Game.game.json").value();
    w.write("Art/page2.png", test::opaquePng(8, 8));
    w.write("Art/spare.png", test::opaquePng(4, 4));
    w.write("Art/cook.sprites.json", R"({ "version": 1,
  "pages": { "main": "Art/sheet.png", "second": "Art/page2.png", "spare": "Art/spare.png" },
  "grids": [ { "page": "main", "origin": [0, 0], "cell_size": [16, 32], "columns": 2, "rows": 1, "pivot": [8, 32],
               "names": ["stand", "step"] } ],
  "sprites": { "lean": { "page": "second", "source": [0, 0, 8, 8], "pivot": [4, 8] } } })");
    w.write("Art/cook.anim.json", R"({ "version": 1, "spritesheets": { "cook": "Art/cook.sprites.json" }, "clips": {
  "idle": { "fps": 2, "loop": true, "frames": [ { "sheet": "cook", "sprite": "stand" } ] },
  "walk": { "fps": 10, "loop": true, "frames": [ { "sheet": "cook", "sprite": "step" }, { "sheet": "cook", "sprite": "lean" } ] },
  "wave": { "fps": 20, "loop": false, "frames": [ { "sheet": "cook", "sprite": "stand", "hold": 3 },
                                                  { "sheet": "cook", "sprite": "lean", "hold": 3 } ] } } })");
    const auto manifest = [&] {
        auto built = buildGameManifest(*w.locator, game);
        if (!built) std::fprintf(stderr, "%s\n", built.error().message.c_str());
        REQUIRE(built.has_value());
        return std::move(*built);
    };
    const GameManifest first = manifest();
    const ManifestEntry* sheet = find(first, "Art/cook.sprites.json");
    REQUIRE(sheet != nullptr);
    CHECK(sheet->role() == ManifestRole::Resource);
    for (const char* page : {"Art/sheet.png", "Art/page2.png", "Art/spare.png"}) {
        const ManifestEntry* entry = find(first, page);
        REQUIRE(entry != nullptr);
        CHECK(entry->role() == ManifestRole::Media);
    }
    // A page no clip shows still counts.
    w.write("Art/spare.png", test::opaquePng(4, 5));
    const GameManifest spare = manifest();
    CHECK(spare.fingerprints.media != first.fingerprints.media);
    CHECK(spare.fingerprints.resources == first.fingerprints.resources);
    // Moving a sprite to another page changes the sheet, not the animation.
    w.write("Art/cook.sprites.json", R"({ "version": 1,
  "pages": { "main": "Art/sheet.png", "second": "Art/page2.png", "spare": "Art/spare.png" },
  "grids": [ { "page": "main", "origin": [0, 0], "cell_size": [16, 32], "columns": 2, "rows": 1, "pivot": [8, 32],
               "names": ["stand", "step"] } ],
  "sprites": { "lean": { "page": "spare", "source": [0, 0, 4, 4], "pivot": [2, 4] } } })");
    const GameManifest moved = manifest();
    CHECK(moved.fingerprints.resources != spare.fingerprints.resources);
    CHECK(moved.fingerprints.media == spare.fingerprints.media);
    CHECK(find(moved, "Art/cook.anim.json")->digest == find(spare, "Art/cook.anim.json")->digest);
}

SCHUIMM_TEST(Session_UnevenFrameTimesRoundTrip)
{
    // Real frame times leave fractions on every animation clock, static objects' included.
    std::vector<std::string> straight;
    {
        WorldGame w;
        (void)w.joined();
        w.frames(7, 0.0173);
        for (int i = 0; i < 6; ++i) {
            w.frames(1, 0.0291);
            straight.push_back(describe(w) + w.joined());
        }
    }
    WorldGame w;
    (void)w.joined();
    w.frames(7, 0.0173);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    const Status restored = w.session->restoreSnapshot(*snapshot);
    if (!restored) std::fprintf(stderr, "%s\n", restored.error().message.c_str());
    REQUIRE(restored.has_value());
    for (int i = 0; i < 6; ++i) {
        w.frames(1, 0.0291);
        CHECK_EQ(describe(w) + w.joined(), straight[static_cast<std::size_t>(i)]);
    }
}

SCHUIMM_TEST(Session_PlaytimeCountsTheUnpausedGameAndIsRestored)
{
    WorldGame w;
    (void)w.joined();
    CHECK_EQ(w.session->playtimeNanoseconds(), std::int64_t{0}); // Frames of 0 s so far.
    w.frames(5, 0.1);
    CHECK_EQ(w.session->playtimeNanoseconds(), std::int64_t{500'000'000});
    w.call("hold_still"); // pause_game()
    w.frames(3, 0.1);
    const std::int64_t paused = w.session->playtimeNanoseconds();
    CHECK(paused <= std::int64_t{600'000'000}); // At most the frame in which it paused.
    w.frames(3, 0.1);
    CHECK_EQ(w.session->playtimeNanoseconds(), paused);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    CHECK_EQ(snapshot->playtimeNanoseconds, paused);
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    CHECK_EQ(w.session->playtimeNanoseconds(), paused);
    // Restored unpaused: it counts again.
    w.frames(2, 0.1);
    CHECK_EQ(w.session->playtimeNanoseconds(), paused + 200'000'000);
    SessionSnapshot negative = *snapshot;
    negative.playtimeNanoseconds = -1;
    CHECK(!w.session->restoreSnapshot(negative).has_value());
    // A restart starts a new game at 0.
    w.call("again");
    w.frames(2, 0.0);
    CHECK_EQ(w.session->restarts(), 1u);
    CHECK_EQ(w.session->playtimeNanoseconds(), std::int64_t{0});
}

SCHUIMM_TEST(Session_PreferencesStayAndTheGameCanQuitAfterARestore)
{
    WorldGame w;
    (void)w.joined();
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    // The player's settings are not part of the game: a restore keeps what they are now.
    w.runtime().audio().setBusVolume(ScriptAudioBus::Music, 0.25f);
    w.runtime().audio().setBusVolume(ScriptAudioBus::Master, 0.5f);
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    CHECK_EQ(w.runtime().audio().busVolume(ScriptAudioBus::Music), 0.25f);
    CHECK_EQ(w.runtime().audio().busVolume(ScriptAudioBus::Master), 0.5f);
    // The same snapshot restores again and again; the restored game can quit.
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    w.call("leave_game");
    w.frames(2, 0.0);
    CHECK(w.session->quitRequested());
    CHECK(w.session->snapshotIneligibility().has_value());
    CHECK(!w.session->captureSnapshot().has_value());
}

// Milestone 4.10 Part II: a rigged actor's rig and keyframe clips are resources, as are the
// spritesheets they use; every page of those sheets and every image they name is media, whether a
// sprite uses it now or not.
SCHUIMM_TEST(Manifest_RigsClipsTheirSheetsAndImagesAreListed)
{
    WorldGame w(nullptr, std::nullopt, [](const WorldGame& g) {
        g.write("Art/page_a.png", test::opaquePng(16, 16));
        g.write("Art/page_b.png", test::opaquePng(8, 8)); // No sprite on it.
        g.write("Art/hand.png", test::opaquePng(4, 4));   // Only a clip shows it.
        g.write("Art/puppet.sprites.json", R"({ "version": 1, "pages": { "a": "Art/page_a.png", "b": "Art/page_b.png" },
  "sprites": { "body": { "page": "a", "source": [0, 0, 8, 16], "pivot": [4, 16] } } })");
        g.write("Art/puppet.rig.json", R"({ "version": 1, "spritesheets": { "p": "Art/puppet.sprites.json" }, "nodes": [
  { "name": "body", "sprite": { "sheet": "p", "sprite": "body" } }, { "name": "hand", "parent": "body" } ] })");
        g.write("Art/idle.clip.json", R"({ "version": 1, "fps": 10, "length": 10, "loop": true, "tracks": [
  { "node": "body", "property": "rotation", "keyframes": [ { "frame": 0, "value": 0 } ] } ] })");
        g.write("Art/walk.clip.json", R"({ "version": 1, "fps": 10, "length": 10, "loop": true, "tracks": [
  { "node": "hand", "property": "sprite", "keyframes": [ { "frame": 0, "value": { "image": "Art/hand.png" } } ] } ] })");
        g.write("Actors/Walker.actor.json", R"({ "version": 1, "id": "walker", "rig": "Art/puppet.rig.json",
  "animations": { "idle": { "any": { "clip": "Art/idle.clip.json" } }, "walk": { "any": { "clip": "Art/walk.clip.json" } } },
  "default_animation": "idle", "default_facing": "south",
  "movement": { "speed": 200, "walk_animation": "walk", "idle_animation": "idle" } })");
    });
    const AssetPath game = AssetPath::parse("Game.game.json").value();
    const auto manifest = [&] {
        auto built = buildGameManifest(*w.locator, game);
        if (!built) std::fprintf(stderr, "%s\n", describe(built.error()).c_str());
        REQUIRE(built.has_value());
        return std::move(*built);
    };
    const GameManifest before = manifest();
    const auto role = [&](std::string_view path) -> std::optional<ManifestRole> {
        const ManifestEntry* entry = find(before, path);
        return entry != nullptr ? std::optional(entry->role()) : std::nullopt;
    };
    CHECK(role("Actors/Walker.actor.json") == ManifestRole::Resource);
    CHECK(role("Art/puppet.rig.json") == ManifestRole::Resource);
    CHECK(role("Art/idle.clip.json") == ManifestRole::Resource);
    CHECK(role("Art/walk.clip.json") == ManifestRole::Resource);
    CHECK(role("Art/puppet.sprites.json") == ManifestRole::Resource);
    CHECK(role("Art/page_a.png") == ManifestRole::Media);
    CHECK(role("Art/page_b.png") == ManifestRole::Media);
    CHECK(role("Art/hand.png") == ManifestRole::Media);

    // A changed clip changes the resources only; a changed unused page the media only.
    w.write("Art/walk.clip.json", R"({ "version": 1, "fps": 12, "length": 10, "loop": true, "tracks": [
  { "node": "hand", "property": "sprite", "keyframes": [ { "frame": 0, "value": { "image": "Art/hand.png" } } ] } ] })");
    const GameManifest clip = manifest();
    CHECK(clip.fingerprints.resources != before.fingerprints.resources);
    CHECK(clip.fingerprints.media == before.fingerprints.media);
    w.write("Art/page_b.png", test::opaquePng(8, 9));
    const GameManifest page = manifest();
    CHECK(page.fingerprints.media != clip.fingerprints.media);
    CHECK(page.fingerprints.resources == clip.fingerprints.resources);
}

// Milestone 4.10 Part II: a rigged actor with four channels saved while three of them play (one
// of them paused) and scripts wait for two of their playbacks; the restored game continues
// exactly like the uninterrupted one: the evaluated poses, statuses, precedences, completions
// (a held wave, a released nod) and the coroutines' output, at an uneven frame rate.
namespace {

void rigTheCook(const WorldGame& g)
{
    g.write("Art/puppet.rig.json", R"({ "version": 1, "nodes": [
  { "name": "body", "sprite": { "image": "Art/sheet.png", "source": [0, 0, 16, 24], "pivot": [8, 24] } },
  { "name": "head", "parent": "body", "position": [0, -24], "sprite": { "image": "Art/sheet.png", "source": [16, 0, 12, 12], "pivot": [6, 12] } },
  { "name": "eyes", "parent": "head", "position": [0, -6], "sprite": { "image": "Art/sheet.png", "source": [28, 0, 8, 2], "pivot": [4, 1] } },
  { "name": "arm", "parent": "body", "position": [6, -20], "draw_order": 1, "sprite": { "image": "Art/sheet.png", "source": [36, 0, 4, 12], "pivot": [2, 1] } },
  { "name": "legs", "parent": "body", "draw_order": -1, "sprite": { "image": "Art/sheet.png", "source": [40, 0, 12, 8], "pivot": [6, 0] } } ] })");
    g.write("Art/idle.clip.json", R"({ "version": 1, "fps": 12, "length": 24, "loop": true, "tracks": [
  { "node": "head", "property": "rotation", "keyframes": [ { "frame": 0, "value": -3, "interpolation": "ease_in_out" },
    { "frame": 12, "value": 3, "interpolation": "ease_in_out" }, { "frame": 24, "value": -3 } ] } ] })");
    g.write("Art/walk.clip.json", R"({ "version": 1, "fps": 12, "length": 8, "loop": true, "tracks": [
  { "node": "legs", "property": "scale", "keyframes": [ { "frame": 0, "value": [1, 1] }, { "frame": 4, "value": [0.6, 1.1] }, { "frame": 8, "value": [1, 1] } ] },
  { "node": "arm", "property": "rotation", "keyframes": [ { "frame": 0, "value": -20 }, { "frame": 4, "value": 20 }, { "frame": 8, "value": -20 } ] } ] })");
    g.write("Art/wave.clip.json", R"({ "version": 1, "fps": 10, "length": 8, "loop": false, "tracks": [
  { "node": "arm", "property": "rotation", "keyframes": [ { "frame": 0, "value": 0, "interpolation": "ease_out" }, { "frame": 4, "value": -150 },
    { "frame": 8, "value": -120 } ] },
  { "node": "head", "property": "rotation", "keyframes": [ { "frame": 0, "value": 0 }, { "frame": 8, "value": -10 } ] },
  { "node": "arm", "property": "draw_order", "keyframes": [ { "frame": 0, "value": 1 }, { "frame": 5, "value": -2 } ] } ] })");
    g.write("Art/nod.clip.json", R"({ "version": 1, "fps": 20, "length": 10, "loop": false, "tracks": [
  { "node": "head", "property": "rotation", "keyframes": [ { "frame": 0, "value": 0, "interpolation": "ease_in" }, { "frame": 5, "value": 20 },
    { "frame": 10, "value": 5 } ] } ] })");
    g.write("Art/blink.clip.json", R"({ "version": 1, "fps": 10, "length": 6, "loop": true, "tracks": [
  { "node": "eyes", "property": "visible", "keyframes": [ { "frame": 0, "value": true }, { "frame": 4, "value": false } ] } ] })");
    // The body swells to 300 times its size half way through (fine), while the head is held at
    // 300 times its own: 90000 together, beyond the limits of evaluated geometry (Pose.h).
    g.write("Art/grow.clip.json", R"({ "version": 1, "fps": 10, "length": 10, "loop": false, "tracks": [
  { "node": "body", "property": "scale", "keyframes": [ { "frame": 0, "value": [1, 1] }, { "frame": 5, "value": [300, 300] },
    { "frame": 10, "value": [1, 1] } ] },
  { "node": "head", "property": "scale", "keyframes": [ { "frame": 0, "value": [300, 300] } ] } ] })");
    g.write("Actors/Cook.actor.json", R"({ "version": 1, "id": "cook", "script": "Actors/Cook.sch", "rig": "Art/puppet.rig.json",
  "channels": ["gesture", "face", "blink"],
  "animations": { "idle": { "any": { "clip": "Art/idle.clip.json" } },
                  "swing": { "south": { "clip": "Art/wave.clip.json" }, "west": { "clip": "Art/blink.clip.json" }, "fallback": "south" },
                  "grow": { "any": { "clip": "Art/grow.clip.json" } },
                  "walk": { "east": { "clip": "Art/walk.clip.json" }, "west": { "clip": "Art/walk.clip.json", "flip_x": true }, "fallback": "east" },
                  "wave": { "any": { "clip": "Art/wave.clip.json" } },
                  "nod": { "any": { "clip": "Art/nod.clip.json" }, "on_finish": "release" },
                  "blink": { "any": { "clip": "Art/blink.clip.json" } } },
  "default_animation": "idle", "default_facing": "south", "perspective_scale": false,
  "movement": { "speed": 100, "walk_animation": "walk", "idle_animation": "idle", "perspective_speed": false } })");
    auto global = fs::readFile(path::join(g.root, "Scripts/Global.sch"));
    REQUIRE(global.has_value());
    std::string text(reinterpret_cast<const char*>(global->data()), global->size());
    text += R"(
func puppet_show():
	var cook: actor = get_actor("cook_2")
	play_animation(cook, "blink", "blink")
	var waving: operation = play_animation(cook, "wave", "gesture")
	var nodding: operation = play_animation(cook, "nod", "face")
	pause_animation(cook, "blink")
	walk_to(cook, vec2(360, 200))
	print("walked " + get_animation(cook, "gesture") + " " + get_animation(cook, "face"))
	wait(nodding)
	print("nodded")
	wait(waving)
	print("waved")
	resume_animation(cook, "blink")
	wait(play_animation(cook, "nod", "face"))
	print("nodded again")

func puppet_speeds():
	var cook: actor = get_actor("cook_2")
	set_animation_speed(cook, 0.37)
	set_animation_speed(cook, 1.73, "gesture")
	set_animation_speed(cook, 0.61, "face")
	puppet_show()

func swing_turns():
	var cook: actor = get_actor("cook_2")
	spawn swing_wait(play_animation(cook, "swing", "gesture"), "first")
	play_animation(cook, "grow", "face")
	wait(0.2)
	set_direction(cook, Direction.WEST)
	var second: operation = play_animation(cook, "swing", "gesture")
	print("looping " + get_animation(cook, "gesture"))
	wait(0.3)
	set_direction(cook, Direction.SOUTH)
	var third: operation = play_animation(cook, "swing", "gesture")
	wait(third)
	print("swung")

func swing_wait(op: operation, name: string):
	wait(op)
	print(name + " waited")
)";
    g.write("Scripts/Global.sch", text);
}

} // namespace

SCHUIMM_TEST(Animation_RestoredRigChannelsMatchUninterruptedPlayback)
{
    const double steps[] = {0.0173, 0.0041, 0.0291, 0.0069, 0.0333, 0.0101};
    const auto start = [](WorldGame& w) {
        (void)w.joined();
        w.call("puppet_show");
        w.frames(3, 0.0611); // The walk, the wave, the nod and the paused blink are under way.
        (void)w.joined();
    };
    std::vector<std::string> straight;
    {
        WorldGame w(nullptr, std::nullopt, rigTheCook);
        start(w);
        const room::ActorInstance& cook = *w.runtime().activeRoom()->actor("cook_2");
        REQUIRE(cook.isRigged());
        CHECK_EQ(cook.channels().channel(3).player.status(), animation::PlaybackStatus::Paused);
        std::string all;
        for (int i = 0; i < 90; ++i) {
            w.frames(1, steps[i % 6]);
            straight.push_back(describe(w) + w.joined());
            all += straight.back();
        }
        CHECK(w.errors.empty());
        CHECK(all.contains("walked wave nod"));
        CHECK(all.contains("nodded\n"));
        CHECK(all.contains("waved"));
        CHECK(all.contains("nodded again"));
        CHECK(all.contains("[gesture wave 3 ")); // Finished, held.
        CHECK(all.contains("[face nod 3 "));     // Finished, released.
    }
    WorldGame w(nullptr, std::nullopt, rigTheCook);
    start(w);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    CHECK_EQ(snapshot->operations.playbacks.size(), std::size_t{3}); // The blink, the wave and the nod.
    w.frames(7, 0.05); // Diverge, then go back.
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    (void)w.joined();
    for (int i = 0; i < 90; ++i) {
        w.frames(1, steps[i % 6]);
        CHECK_EQ(describe(w) + w.joined(), straight[static_cast<std::size_t>(i)]);
    }

    // Inconsistent channel states are refused and the running game is left as it is.
    const std::string before = describe(w);
    const auto rejects = [&](const char* what, const std::function<void(SessionSnapshot&)>& change) {
        SessionSnapshot bad = *snapshot;
        change(bad);
        const Status status = w.session->restoreSnapshot(bad);
        if (status.has_value()) std::fprintf(stderr, "    accepted: %s\n", what);
        CHECK(!status.has_value());
        CHECK_EQ(describe(w), before);
    };
    const auto cookChannels = [](SessionSnapshot& s) -> room::AnimationChannels::State& {
        for (auto& actor : s.world.room->actors) {
            if (actor.id == "cook_2") return actor.state.channels;
        }
        REQUIRE(false);
        return s.world.room->actors[0].state.channels;
    };
    rejects("past the wave's end", [&](SessionSnapshot& s) {
        cookChannels(s).channels[1].playback.position = std::uint64_t{9} * animation::timelineUnitsPerFrame;
    });
    rejects("a looping blink finished", [&](SessionSnapshot& s) {
        cookChannels(s).channels[3].playback.status = animation::PlaybackStatus::Finished;
    });
    rejects("equal precedences", [&](SessionSnapshot& s) {
        cookChannels(s).channels[2].precedence = cookChannels(s).channels[1].precedence;
    });
    rejects("the nod held", [&](SessionSnapshot& s) { cookChannels(s).channels[2].end = room::AnimationEnd::Hold; });
}

// Review corrections: a rigged actor saved after turning to a looping variant of a non-looping
// gesture and back (each a new playback), while another channel briefly takes its head beyond the
// limits of evaluated geometry, restores and continues exactly like the uninterrupted game: the
// replaced first wait is never resumed, the third completes, the invalid nodes are not drawn.
SCHUIMM_TEST(Animation_RestoredRetargetedRigMatchesUninterruptedPlayback)
{
    const double steps[] = {0.0173, 0.0041, 0.0291, 0.0069, 0.0333, 0.0101};
    const auto start = [](WorldGame& w) {
        (void)w.joined();
        w.call("swing_turns");
        w.frames(1, 0.0);
        w.frames(8, 0.0611); // Facing west (looping); the head is out of range now.
        (void)w.joined();
    };
    std::vector<std::string> straight;
    {
        WorldGame w(nullptr, std::nullopt, rigTheCook);
        start(w);
        const room::ActorInstance& cook = *w.runtime().activeRoom()->actor("cook_2");
        const auto head = *cook.resource().rig->rig->findNode("head");
        CHECK(!cook.pose().nodes()[head].valid);
        std::string all;
        for (int i = 0; i < 90; ++i) {
            w.frames(1, steps[i % 6]);
            straight.push_back(describe(w) + w.joined());
            all += straight.back();
        }
        CHECK(w.errors.empty());
        CHECK(all.contains("swung"));
        CHECK(!all.contains("first waited"));
        CHECK(all.contains(" ok0 "));
        CHECK(all.contains(" ok1 "));
        CHECK(cook.pose().nodes()[head].valid); // Back in range once the body shrinks again.
    }
    WorldGame w(nullptr, std::nullopt, rigTheCook);
    start(w);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    // The looping playback's operation (held in `second`) cannot be awaited; one claiming it can
    // is refused.
    {
        const std::string before = describe(w);
        SessionSnapshot bad = *snapshot;
        bool found = false;
        for (const PlaybackRecord& record : bad.operations.playbacks) {
            if (record.channel != "gesture" || record.token.state != script::snapshot::Reference::State::Live) continue;
            REQUIRE(!bad.script.tokens[record.token.id].awaitable);
            bad.script.tokens[record.token.id].awaitable = true;
            found = true;
        }
        REQUIRE(found);
        const Status status = w.session->restoreSnapshot(bad);
        REQUIRE(!status.has_value());
        CHECK(status.error().message.contains("awaitability does not match"));
        CHECK_EQ(describe(w), before);
    }
    w.frames(7, 0.05);
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    (void)w.joined();
    for (int i = 0; i < 90; ++i) {
        w.frames(1, steps[i % 6]);
        CHECK_EQ(describe(w) + w.joined(), straight[static_cast<std::size_t>(i)]);
    }
}

// Milestone 4.10 Part III: channels at different fractional speeds, saved with a carried remainder
// of clip time, continue bit for bit like the uninterrupted game (positions, remainders, poses,
// completions); speeds and remainders that cannot be are refused and change nothing.
SCHUIMM_TEST(Animation_RestoredFractionalSpeedsMatchUninterruptedPlayback)
{
    const double steps[] = {0.0173, 0.0041, 0.0291, 0.0069, 0.0333, 0.0101};
    const auto start = [](WorldGame& w) {
        (void)w.joined();
        w.call("puppet_speeds");
        w.frames(3, 0.0611);
        (void)w.joined();
    };
    const auto channels = [](WorldGame& w) { return w.runtime().activeRoom()->actor("cook_2")->channels().captureState(); };
    std::vector<std::string> straight;
    std::vector<room::AnimationChannels::State> states;
    {
        WorldGame w(nullptr, std::nullopt, rigTheCook);
        start(w);
        std::string all;
        for (int i = 0; i < 120; ++i) {
            w.frames(1, steps[i % 6]);
            straight.push_back(describe(w) + w.joined());
            states.push_back(channels(w));
            all += straight.back();
        }
        CHECK(w.errors.empty());
        CHECK(all.contains("nodded again"));
    }
    WorldGame w(nullptr, std::nullopt, rigTheCook);
    start(w);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    const auto& saved = snapshot->world.room->actors;
    const auto cook = std::ranges::find_if(saved, [](const ActorRecord& a) { return a.id == "cook_2"; });
    REQUIRE(cook != saved.end());
    CHECK_EQ(cook->state.channels.channels[1].playback.speed, animation::playbackSpeedUnits(1.73).value_or(0));
    CHECK(cook->state.channels.channels[0].playback.remainder != 0); // A fraction of a flick carried.
    w.frames(7, 0.05);
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    (void)w.joined();
    for (int i = 0; i < 120; ++i) {
        w.frames(1, steps[i % 6]);
        CHECK_EQ(describe(w) + w.joined(), straight[static_cast<std::size_t>(i)]);
        CHECK(channels(w) == states[static_cast<std::size_t>(i)]);
    }

    const std::string before = describe(w);
    const auto beforeChannels = channels(w);
    const auto index = static_cast<std::size_t>(cook - saved.begin());
    const auto rejects = [&](const char* what, const std::function<void(animation::AnimationPlayer::State&)>& change) {
        SessionSnapshot bad = *snapshot;
        change(bad.world.room->actors[index].state.channels.channels[0].playback);
        const Status status = w.session->restoreSnapshot(bad);
        if (status) std::fprintf(stderr, "    accepted: %s\n", what);
        CHECK(!status.has_value());
        if (!status) CHECK(status.error().message.contains("does not fit its clip"));
        CHECK_EQ(describe(w), before);
        CHECK(channels(w) == beforeChannels);
    };
    rejects("zero speed", [](auto& p) { p.speed = 0; });
    rejects("too slow", [](auto& p) { p.speed = animation::minPlaybackSpeedUnits - 1; });
    rejects("too fast", [](auto& p) { p.speed = animation::maxPlaybackSpeedUnits + 1; });
    rejects("a whole flick of remainder", [](auto& p) { p.remainder = animation::playbackSpeedOne; });
    rejects("a remainder while stopped", [](auto& p) {
        p.status = animation::PlaybackStatus::Stopped;
        p.position = 0;
        p.remainder = 5;
    });
    rejects("a pending start after moving", [](auto& p) { p.startPending = true; }); // At a fractional position.
    rejects("a pending start while stopped", [](auto& p) {
        p.status = animation::PlaybackStatus::Stopped;
        p.position = 0;
        p.remainder = 0;
        p.startPending = true;
    });
}

// Milestone 4.10 Part III: a game saved with animation events about to be reached, a start still
// pending and an event handler suspended in wait() reaches the same events, in the same order,
// as the uninterrupted one.
SCHUIMM_TEST(Animation_RestoredGamesReachTheSameEvents)
{
    const auto withEvents = [](const WorldGame& g) {
        g.write("Art/cook.anim.json", R"({ "version": 1, "clips": {
  "idle": { "fps": 60, "loop": true, "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "hold": 30 } ] },
  "walk": { "fps": 60, "loop": true, "events": [ { "frame": 0, "event": "step" }, { "frame": 3, "event": "step" } ],
            "frames": [ { "image": "Art/sheet.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "hold": 6 } ] },
  "wave": { "fps": 60, "loop": false, "events": [ { "frame": 0, "event": "wave_start" }, { "frame": 9, "event": "wave_mid" },
                                                    { "frame": 18, "event": "wave_end" } ],
            "frames": [ { "image": "Art/sheet.png", "source": [0, 0, 16, 32], "pivot": [8, 32], "hold": 9 },
                        { "image": "Art/sheet.png", "source": [16, 0, 16, 32], "pivot": [8, 32], "hold": 9 } ] } } })");
        auto cook = fs::readFile(path::join(g.root, "Actors/Cook.sch"));
        REQUIRE(cook.has_value());
        std::string text(reinterpret_cast<const char*>(cook->data()), cook->size());
        text += R"(
	var steps: int = 0

	func step():
		steps += 1
		print(get_name(self) + " step " + str(steps))

	func wave_start():
		print(get_name(self) + " wave start")

	func wave_mid():
		print(get_name(self) + " wave mid")
		wait(0.2)
		print(get_name(self) + " wave mid waited")

	func wave_end():
		print(get_name(self) + " wave end")
)";
        g.write("Actors/Cook.sch", text);
        auto global = fs::readFile(path::join(g.root, "Scripts/Global.sch"));
        REQUIRE(global.has_value());
        std::string script(reinterpret_cast<const char*>(global->data()), global->size());
        script += R"(
func event_show():
	play_animation(get_actor("cook_2"), "wave", "gesture")
	walk_to(get_actor("cook"), vec2(400, 100))
	set_animation_speed(get_actor("cook"), 1.3)
)";
        g.write("Scripts/Global.sch", script);
    };
    const double steps[] = {0.0173, 0.0041, 0.0291, 0.0069, 0.0333, 0.0101};
    // Saved when the scripts have just started the playbacks: both starts are still pending.
    const auto start = [](WorldGame& w) {
        (void)w.joined();
        w.call("event_show");
        w.frames(1, 0.0);
        (void)w.joined();
    };
    std::vector<std::string> straight;
    std::string all;
    {
        WorldGame w(nullptr, std::nullopt, withEvents);
        start(w);
        for (int i = 0; i < 60; ++i) {
            w.frames(1, steps[i % 6]);
            straight.push_back(describe(w) + w.joined());
            all += straight.back();
        }
        CHECK(w.errors.empty());
    }
    CHECK(all.contains("wave start\n"));
    CHECK(all.contains("wave mid waited\n"));
    CHECK(all.contains("wave end\n"));
    CHECK(all.contains("step 12\n"));
    for (const int at : {0, 7, 19}) { // Pending starts; a handler waiting; mid-walk.
        WorldGame w(nullptr, std::nullopt, withEvents);
        start(w);
        for (int i = 0; i < at; ++i) {
            w.frames(1, steps[i % 6]);
            (void)w.joined();
        }
        if (at == 0) {
            const auto& cook2 = *w.runtime().activeRoom()->actor("cook_2");
            CHECK(cook2.channels().channel(1).player.startPending());
        }
        auto snapshot = w.session->captureSnapshot();
        REQUIRE(snapshot.has_value());
        w.frames(5, 0.05); // Diverge (reaching events), then go back.
        REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
        (void)w.joined();
        for (int i = at; i < 60; ++i) {
            w.frames(1, steps[i % 6]);
            CHECK_EQ(describe(w) + w.joined(), straight[static_cast<std::size_t>(i)]);
        }
    }
}

SCHUIMM_TEST(Speech_RestoredLinesOwnTheirTalkingChannel)
{
    // The cooks talk on their "gesture" channel with a looping "talk" clip.
    const auto withTalking = [](const WorldGame& g) {
        auto art = fs::readFile(path::join(g.root, "Art/cook.anim.json"));
        REQUIRE(art.has_value());
        std::string clips(reinterpret_cast<const char*>(art->data()), art->size());
        clips.replace(clips.find(R"("wave":)"), 0, R"("talk": { "fps": 60, "loop": true, "frames": [
    { "image": "Art/sheet.png", "source": [32, 0, 16, 32], "pivot": [8, 32], "hold": 5 },
    { "image": "Art/sheet.png", "source": [48, 0, 16, 32], "pivot": [8, 32], "hold": 7 } ] },
  )");
        g.write("Art/cook.anim.json", clips);
        auto actor = fs::readFile(path::join(g.root, "Actors/Cook.actor.json"));
        REQUIRE(actor.has_value());
        std::string text(reinterpret_cast<const char*>(actor->data()), actor->size());
        text.replace(text.find(R"("wave": { "any")"), 0, R"("talk": { "any": { "resource": "main", "clip": "talk" } }, )");
        text.replace(text.rfind('}'), 0, R"(, "speech": { "animation": "talk", "channel": "gesture" } )");
        g.write("Actors/Cook.actor.json", text);
        auto global = fs::readFile(path::join(g.root, "Scripts/Global.sch"));
        REQUIRE(global.has_value());
        std::string script(reinterpret_cast<const char*>(global->data()), global->size());
        script += R"(
func chat():
	spawn walk_to(get_actor("cook"), vec2(300, 120))
	say(get_actor("cook"), "First line, while walking.", 0.4)
	say(get_actor("cook"), "Second line.", 0.3)
	print("chat done")

func wave_at_it():
	play_animation(get_actor("cook_2"), "wave", "gesture")

func cook_2_chats():
	say(get_actor("cook_2"), "My line.", 0.5)
	print("cook_2 done")
)";
        g.write("Scripts/Global.sch", script);
    };
    const double steps[] = {0.0173, 0.0041, 0.0291, 0.0069, 0.0333, 0.0101};
    const auto start = [](WorldGame& w) {
        (void)w.joined();
        w.call("chat");
        w.call("cook_2_chats");
        w.frames(1, 0.0);
        (void)w.joined();
    };
    // cook_2's line loses its playback to a script at step 10; the cook's lines follow each other.
    std::vector<std::string> straight;
    std::string all;
    {
        WorldGame w(nullptr, std::nullopt, withTalking);
        start(w);
        for (int i = 0; i < 90; ++i) {
            if (i == 10) w.call("wave_at_it");
            w.frames(1, steps[i % 6]);
            straight.push_back(describe(w) + w.joined());
            all += straight.back();
        }
        CHECK(w.errors.empty());
        const room::RoomInstance& room = *w.runtime().activeRoom();
        CHECK(room.actor("cook")->channels().channel(1).player.status() == animation::PlaybackStatus::Stopped);
        CHECK_EQ(room.actor("cook_2")->channels().channel(1).animation, std::string("wave"));
        // Leaving the room while a cook talks: the line goes with its speaker and nothing is
        // left to release.
        w.call("cook_2_chats");
        w.frames(1, 0.0);
        w.call("leave");
        w.frames(4, 0.0);
        CHECK(w.errors.empty());
        CHECK(w.session->captureSnapshot().has_value());
    }
    CHECK(all.contains("chat done\n"));
    CHECK(all.contains("cook_2 done\n"));
    for (const int at : {3, 12, 34}) { // Both lines talking; cook_2's lost; the cook's second line.
        WorldGame w(nullptr, std::nullopt, withTalking);
        start(w);
        for (int i = 0; i < at; ++i) {
            if (i == 10) w.call("wave_at_it");
            w.frames(1, steps[i % 6]);
            (void)w.joined();
        }
        auto snapshot = w.session->captureSnapshot();
        REQUIRE(snapshot.has_value());
        const auto& lines = snapshot->operations.speech;
        CHECK(!lines.empty());
        CHECK(std::ranges::all_of(lines, [](const SpeechLineRecord& line) { return line.talkingChannel == 1; }));
        if (at == 3) {
            const SessionSnapshot& s0 = *snapshot;
            expectRejected(w, s0, "no such channel", "the speaker has no such channel",
                           [](SessionSnapshot& s) { s.operations.speech[0].talkingChannel = 7; });
            expectRejected(w, s0, "a later playback", "is not a playback of the channel",
                           [](SessionSnapshot& s) { *s.operations.speech[0].talking += 1; });
        }
        w.frames(5, 0.05); // Diverge, then go back.
        REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
        (void)w.joined();
        for (int i = at; i < 90; ++i) {
            if (i == 10) w.call("wave_at_it");
            w.frames(1, steps[i % 6]);
            CHECK_EQ(describe(w) + w.joined(), straight[static_cast<std::size_t>(i)]);
        }
    }
}

SCHUIMM_TEST(Speech_RestoredLinesKeepFinishedAndReplacedTalking)
{
    // The cooks talk on their "gesture" channel; "talk" does not loop (0.2 s, finished long
    // before a line ends) and "smile" is another logical animation of the same clip.
    const auto withTalking = [](const WorldGame& g) {
        auto art = fs::readFile(path::join(g.root, "Art/cook.anim.json"));
        REQUIRE(art.has_value());
        std::string clips(reinterpret_cast<const char*>(art->data()), art->size());
        clips.replace(clips.find(R"("wave":)"), 0, R"("face": { "fps": 60, "loop": false, "frames": [
    { "image": "Art/sheet.png", "source": [32, 0, 16, 32], "pivot": [8, 32], "hold": 5 },
    { "image": "Art/sheet.png", "source": [48, 0, 16, 32], "pivot": [8, 32], "hold": 7 } ] },
  )");
        g.write("Art/cook.anim.json", clips);
        auto actor = fs::readFile(path::join(g.root, "Actors/Cook.actor.json"));
        REQUIRE(actor.has_value());
        std::string text(reinterpret_cast<const char*>(actor->data()), actor->size());
        text.replace(text.find(R"("wave": { "any")"), 0, R"("talk": { "any": { "resource": "main", "clip": "face" }, "on_finish": "release" },
            "smile": { "any": { "resource": "main", "clip": "face" } }, )");
        text.replace(text.rfind('}'), 0, R"(, "speech": { "animation": "talk", "channel": "gesture" } )");
        g.write("Actors/Cook.actor.json", text);
        auto global = fs::readFile(path::join(g.root, "Scripts/Global.sch"));
        REQUIRE(global.has_value());
        std::string script(reinterpret_cast<const char*>(global->data()), global->size());
        script += R"(
func chat():
	say(get_actor("cook"), "First line.", 0.4)
	say(get_actor("cook"), "Second line.", 0.3)
	print("chat done")

func smile_at_it():
	play_animation(get_actor("cook_2"), "smile", "gesture")

func cook_2_chats():
	say(get_actor("cook_2"), "My line.", 0.5)
	print("cook_2 done")
)";
        g.write("Scripts/Global.sch", script);
    };
    const double steps[] = {0.0173, 0.0041, 0.0291, 0.0069, 0.0333, 0.0101};
    const auto start = [](WorldGame& w) {
        (void)w.joined();
        w.call("chat");
        w.call("cook_2_chats");
        w.frames(1, 0.0);
        (void)w.joined();
    };
    // cook_2's line loses its playback at step 4 to a smile on the same clip; the cook's first
    // line owns a finished talk from about step 12, and its second line plays it again.
    std::vector<std::string> straight;
    std::string all;
    {
        WorldGame w(nullptr, std::nullopt, withTalking);
        start(w);
        const room::RoomInstance& room = *w.runtime().activeRoom();
        for (int i = 0; i < 70; ++i) {
            if (i == 4) w.call("smile_at_it");
            w.frames(1, steps[i % 6]);
            straight.push_back(describe(w) + w.joined());
            all += straight.back();
            if (i == 18) {
                CHECK(room.actor("cook")->channels().channel(1).player.status() == animation::PlaybackStatus::Finished);
            }
        }
        CHECK(w.errors.empty());
        CHECK(room.actor("cook")->channels().channel(1).player.status() == animation::PlaybackStatus::Stopped);
        CHECK_EQ(room.actor("cook_2")->channels().channel(1).animation, std::string("smile"));
        CHECK(room.actor("cook_2")->channels().channel(1).player.status() != animation::PlaybackStatus::Stopped);
    }
    CHECK(all.contains("chat done\n"));
    CHECK(all.contains("cook_2 done\n"));
    // Restored: while cook_2's smile replaced its talk; while the cook's first line owns a
    // finished talk; during the second line.
    for (const int at : {6, 18, 30}) {
        WorldGame w(nullptr, std::nullopt, withTalking);
        start(w);
        for (int i = 0; i < at; ++i) {
            if (i == 4) w.call("smile_at_it");
            w.frames(1, steps[i % 6]);
            (void)w.joined();
        }
        auto snapshot = w.session->captureSnapshot();
        REQUIRE(snapshot.has_value());
        w.frames(5, 0.05); // Diverge, then go back.
        REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
        (void)w.joined();
        for (int i = at; i < 70; ++i) {
            w.frames(1, steps[i % 6]);
            CHECK_EQ(describe(w) + w.joined(), straight[static_cast<std::size_t>(i)]);
        }
    }
}

SCHUIMM_TEST(Items_RestoredAnimatedItemsPlayOn)
{
    // The coin is animated: "spin" loops, "flip" plays once (a waiter, and an event at its end).
    const auto withAnimatedCoin = [](const WorldGame& g) {
        g.write("Art/coin.anim.json", R"({ "version": 1, "clips": {
  "spin": { "fps": 12, "loop": true, "frames": [
    { "image": "Art/sheet.png", "source": [0, 0, 16, 16], "pivot": [8, 8], "hold": 2 },
    { "image": "Art/sheet.png", "source": [16, 0, 32, 16], "pivot": [16, 8], "hold": 3 } ] },
  "flip": { "fps": 12, "loop": false, "events": [ { "frame": 7, "event": "flipped" } ], "frames": [
    { "image": "Art/sheet.png", "source": [0, 16, 16, 16], "pivot": [8, 8], "hold": 7 } ] } } })");
        g.write("Items/Coin.item.json", R"({"version":1,"id":"coin","script":"Items/Coin.sch",
  "animation_resources": {"main": "Art/coin.anim.json"},
  "animations": {"spin": {"resource": "main", "clip": "spin"}, "flip": {"resource": "main", "clip": "flip"}},
  "default_animation": "spin", "channels": ["shine"]})");
        g.write("Items/Coin.sch", R"(item:
	func flipped():
		print("coin flipped")
)");
        auto global = fs::readFile(path::join(g.root, "Scripts/Global.sch"));
        REQUIRE(global.has_value());
        std::string script(reinterpret_cast<const char*>(global->data()), global->size());
        script += R"(
func flip_coin():
	var coin = get_item("coin")
	set_animation_speed(coin, 0.7)
	play_animation(coin, "spin", "shine")
	wait(play_animation(coin, "flip"))
	print("flip done " + get_animation(coin))
)";
        g.write("Scripts/Global.sch", script);
    };
    const double steps[] = {0.0173, 0.0041, 0.0291, 0.0069, 0.0333, 0.0101};
    const auto start = [](WorldGame& w) {
        (void)w.joined();
        w.call("flip_coin");
        w.frames(1, 0.0);
        (void)w.joined();
    };
    std::vector<std::string> straight;
    std::string all;
    {
        WorldGame w(nullptr, std::nullopt, withAnimatedCoin);
        start(w);
        for (int i = 0; i < 80; ++i) {
            w.frames(1, steps[i % 6]);
            straight.push_back(describe(w) + w.joined());
            all += straight.back();
        }
        CHECK(w.errors.empty());
    }
    CHECK(all.contains("coin flipped\n"));
    CHECK(all.contains("flip done flip\n"));
    {
        // The manifest lists the item's animation resource and the images of its frames.
        WorldGame w(nullptr, std::nullopt, withAnimatedCoin);
        auto manifest = buildGameManifest(*w.locator, asset("Game.game.json"));
        REQUIRE(manifest.has_value());
        const ManifestEntry* animation = find(*manifest, "Art/coin.anim.json");
        REQUIRE(animation != nullptr);
        CHECK(animation->role() == ManifestRole::Resource);
        const ManifestEntry* image = find(*manifest, "Art/sheet.png");
        REQUIRE(image != nullptr);
        CHECK(image->role() == ManifestRole::Media);
    }
    for (const int at : {0, 9, 30}) { // A pending start; mid-flip with a waiter; after it.
        WorldGame w(nullptr, std::nullopt, withAnimatedCoin);
        start(w);
        for (int i = 0; i < at; ++i) {
            w.frames(1, steps[i % 6]);
            (void)w.joined();
        }
        auto snapshot = w.session->captureSnapshot();
        REQUIRE(snapshot.has_value());
        REQUIRE(snapshot->world.items.size() == 2);
        CHECK(!snapshot->world.items[0].animation.has_value()); // The key is static.
        REQUIRE(snapshot->world.items[1].animation.has_value());
        if (at == 9) {
            CHECK(std::ranges::any_of(snapshot->operations.playbacks, [](const PlaybackRecord& playback) {
                return playback.entity.domain == script::snapshot::Domain::Item && playback.persistent;
            }));
            const SessionSnapshot& s0 = *snapshot;
            expectRejected(w, s0, "static item animated", "the item is not animated",
                           [](SessionSnapshot& s) { s.world.items[0].animation = s.world.items[1].animation; });
            expectRejected(w, s0, "animation missing", "missing", [](SessionSnapshot& s) { s.world.items[1].animation.reset(); });
            expectRejected(w, s0, "a channel too many", "item 'coin'", [](SessionSnapshot& s) {
                s.world.items[1].animation->channels.channels.push_back(s.world.items[1].animation->channels.channels.back());
            });
        }
        w.frames(5, 0.05); // Diverge, then go back.
        REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
        (void)w.joined();
        for (int i = at; i < 80; ++i) {
            w.frames(1, steps[i % 6]);
            CHECK_EQ(describe(w) + w.joined(), straight[static_cast<std::size_t>(i)]);
        }
    }
}

SCHUIMM_TEST(Cursor_RestoredAnimatedCursorsGoOnWhereTheyWere)
{
    const auto withBusyCursor = [](const WorldGame& g) {
        g.write("Art/busy.anim.json", R"({ "version": 1, "clips": { "spin": { "fps": 12, "loop": true, "frames": [
  { "image": "Art/sheet.png", "source": [0, 0, 16, 16], "pivot": [8, 8], "hold": 2 },
  { "image": "Art/sheet.png", "source": [16, 0, 32, 16], "pivot": [16, 8], "hold": 3 } ] } } })");
        auto manifest = fs::readFile(path::join(g.root, "Game.game.json"));
        REQUIRE(manifest.has_value());
        std::string text(reinterpret_cast<const char*>(manifest->data()), manifest->size());
        const std::string_view from = R"("cursors": [{"id": "look", "image": "Art/sheet.png", "hotspot": [0, 0]}])";
        REQUIRE(text.find(from) != std::string::npos);
        text.replace(text.find(from), from.size(), R"("cursors": [{"id": "look", "image": "Art/sheet.png", "hotspot": [0, 0]},
                {"id": "busy", "animation": "Art/busy.anim.json", "clip": "spin"}])");
        g.write("Game.game.json", text);
        auto global = fs::readFile(path::join(g.root, "Scripts/Global.sch"));
        REQUIRE(global.has_value());
        std::string script(reinterpret_cast<const char*>(global->data()), global->size());
        script += R"(
func look_busy():
	set_cursor("busy")
)";
        g.write("Scripts/Global.sch", script);
    };
    const auto frame = [](WorldGame& w) {
        const animation::AnimationPlayer* playback = w.runtime().context().cursorPlayback();
        REQUIRE(playback != nullptr);
        return concat(playback->frameIndex(), " ", playback->position(), " ", playback->playbackGeneration());
    };
    const double steps[] = {0.0173, 0.0041, 0.0291, 0.0069, 0.0333, 0.0101};
    std::vector<std::string> straight;
    {
        WorldGame w(nullptr, std::nullopt, withBusyCursor);
        w.call("look_busy");
        w.frames(1, 0.0);
        for (int i = 0; i < 40; ++i) {
            w.frames(1, steps[i % 6]);
            straight.push_back(frame(w));
        }
    }
    for (const int at : {0, 13}) {
        WorldGame w(nullptr, std::nullopt, withBusyCursor);
        w.call("look_busy");
        w.frames(1, 0.0);
        for (int i = 0; i < at; ++i) w.frames(1, steps[i % 6]);
        auto snapshot = w.session->captureSnapshot();
        REQUIRE(snapshot.has_value());
        REQUIRE(snapshot->world.cursorPlayback.has_value());
        if (at == 13) {
            const SessionSnapshot& s0 = *snapshot;
            expectRejected(w, s0, "no playback", "missing", [](SessionSnapshot& s) { s.world.cursorPlayback.reset(); });
            expectRejected(w, s0, "a static cursor's playback", "the cursor is not animated",
                           [](SessionSnapshot& s) { s.world.cursor = 0; });
            expectRejected(w, s0, "past the clip", "does not fit the clip of cursor 'busy'", [](SessionSnapshot& s) {
                s.world.cursorPlayback->position = 1'000'000'000'000'000ull;
            });
        }
        // Diverge (another cursor and back restarts it), then go back: it goes on, not restarted.
        w.frames(5, 0.05);
        REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
        for (int i = at; i < 40; ++i) {
            w.frames(1, steps[i % 6]);
            CHECK_EQ(frame(w), straight[static_cast<std::size_t>(i)]);
        }
    }
    {
        // The manifest lists the cursor's animation resource.
        WorldGame w(nullptr, std::nullopt, withBusyCursor);
        auto manifest = buildGameManifest(*w.locator, asset("Game.game.json"));
        REQUIRE(manifest.has_value());
        const ManifestEntry* animation = find(*manifest, "Art/busy.anim.json");
        REQUIRE(animation != nullptr);
        CHECK(animation->role() == ManifestRole::Resource);
    }
}

SCHUIMM_TEST(Cursor_OnlyReachableCursorPlaybackIsRestored)
{
    // "busy" loops; "settle" plays once (a third of a second) and holds its last frame.
    const auto withCursors = [](const WorldGame& g) {
        g.write("Art/busy.anim.json", R"({ "version": 1, "clips": {
  "spin": { "fps": 12, "loop": true, "frames": [
    { "image": "Art/sheet.png", "source": [0, 0, 16, 16], "pivot": [8, 8], "hold": 2 },
    { "image": "Art/sheet.png", "source": [16, 0, 32, 16], "pivot": [16, 8], "hold": 3 } ] },
  "settle": { "fps": 12, "loop": false, "frames": [
    { "image": "Art/sheet.png", "source": [0, 0, 16, 16], "pivot": [8, 8], "hold": 4 } ] } } })");
        auto manifest = fs::readFile(path::join(g.root, "Game.game.json"));
        REQUIRE(manifest.has_value());
        std::string text(reinterpret_cast<const char*>(manifest->data()), manifest->size());
        const std::string_view from = R"("cursors": [{"id": "look", "image": "Art/sheet.png", "hotspot": [0, 0]}])";
        REQUIRE(text.find(from) != std::string::npos);
        text.replace(text.find(from), from.size(), R"("cursors": [{"id": "look", "image": "Art/sheet.png", "hotspot": [0, 0]},
                {"id": "busy", "animation": "Art/busy.anim.json", "clip": "spin"},
                {"id": "settle", "animation": "Art/busy.anim.json", "clip": "settle"}])");
        g.write("Game.game.json", text);
        auto global = fs::readFile(path::join(g.root, "Scripts/Global.sch"));
        REQUIRE(global.has_value());
        std::string script(reinterpret_cast<const char*>(global->data()), global->size());
        script += R"(
func look_busy():
	set_cursor("busy")

func look_settled():
	set_cursor("settle")

func hold_everything():
	pause_game()
)";
        g.write("Scripts/Global.sch", script);
    };
    const auto playback = [](WorldGame& w) {
        const animation::AnimationPlayer* cursor = w.runtime().context().cursorPlayback();
        REQUIRE(cursor != nullptr);
        return cursor->state();
    };
    const double steps[] = {0.0173, 0.0041, 0.0291, 0.0069, 0.0333, 0.0101};
    using animation::PlaybackStatus;

    // Invalid states the general player would accept are rejected, and the running game goes on
    // unchanged (expectRejected compares describe(), which includes the cursor's playback).
    {
        WorldGame w(nullptr, std::nullopt, withCursors);
        w.call("look_busy");
        w.frames(1, 0.0);
        w.frames(7, 0.02);
        auto snapshot = w.session->captureSnapshot();
        REQUIRE(snapshot.has_value());
        const SessionSnapshot& s0 = *snapshot;
        REQUIRE(s0.world.cursorPlayback.has_value());
        CHECK(s0.world.cursorPlayback->status == PlaybackStatus::Playing);
        expectRejected(w, s0, "paused", "is playing, or finished",
                       [](SessionSnapshot& s) { s.world.cursorPlayback->status = PlaybackStatus::Paused; });
        expectRejected(w, s0, "stopped", "is playing, or finished", [](SessionSnapshot& s) {
            s.world.cursorPlayback->status = PlaybackStatus::Stopped;
            s.world.cursorPlayback->position = 0;
            s.world.cursorPlayback->startPending = false;
        });
        expectRejected(w, s0, "a looping clip finished", nullptr,
                       [](SessionSnapshot& s) { s.world.cursorPlayback->status = PlaybackStatus::Finished; });
        expectRejected(w, s0, "twice the speed", "at speed 1",
                       [](SessionSnapshot& s) { s.world.cursorPlayback->speed = animation::playbackSpeedOne * 2; });
        expectRejected(w, s0, "a remainder", "no remainder", [](SessionSnapshot& s) { s.world.cursorPlayback->remainder = 5; });
        expectRejected(w, s0, "generation 0", "generation is out of range",
                       [](SessionSnapshot& s) { s.world.cursorPlayback->generation = 0; });
        expectRejected(w, s0, "a generation past the counter", "generation is out of range",
                       [](SessionSnapshot& s) { s.world.cursorPlayback->generation = room::maxPlaybackCounter + 1; });
        expectRejected(w, s0, "no clip", nullptr, [](SessionSnapshot& s) { s.world.cursorPlayback->hasClip = false; });
        expectRejected(w, s0, "a start with a position", nullptr, [](SessionSnapshot& s) { s.world.cursorPlayback->startPending = true; });
        // The cursor still turns, and the original snapshot still restores.
        const auto before = playback(w);
        w.frames(1, 0.05);
        CHECK(playback(w).position != before.position);
        CHECK(w.session->restoreSnapshot(s0).has_value());
        CHECK(playback(w) == *s0.world.cursorPlayback);
    }

    // Reachable states restore and go on exactly as an uninterrupted run: just selected (its
    // start still to come), turning, and a clip that does not loop, finished on its last frame.
    // After every capture the game is paused (a restored game is not, GameSession.h): the cursor
    // turns on regardless.
    const auto timeline = [&](std::string_view select, int at) {
        WorldGame w(nullptr, std::nullopt, withCursors);
        w.call(select);
        w.frames(1, 0.0);
        std::vector<std::string> out;
        std::optional<SessionSnapshot> saved;
        for (int i = 0; i < 40; ++i) {
            if (i == at) {
                auto snapshot = w.session->captureSnapshot();
                REQUIRE(snapshot.has_value());
                saved = *snapshot;
            }
            if (i == 34) w.call("hold_everything");
            w.frames(1, steps[i % 6]);
            out.push_back(describe(w));
        }
        return std::pair(out, saved);
    };
    for (const auto& [select, at, expected] : {std::tuple{std::string_view("look_busy"), 0, PlaybackStatus::Playing},
                                              std::tuple{std::string_view("look_busy"), 13, PlaybackStatus::Playing},
                                              std::tuple{std::string_view("look_settled"), 30, PlaybackStatus::Finished}}) {
        const auto [straight, saved] = timeline(select, at);
        REQUIRE(saved.has_value());
        REQUIRE(saved->world.cursorPlayback.has_value());
        CHECK(saved->world.cursorPlayback->status == expected);
        if (at == 0) CHECK(saved->world.cursorPlayback->startPending);
        WorldGame w(nullptr, std::nullopt, withCursors);
        w.call(select);
        w.frames(1, 0.0);
        w.frames(9, 0.05); // Elsewhere, then back.
        REQUIRE(w.session->restoreSnapshot(*saved).has_value());
        for (int i = at; i < 40; ++i) {
            if (i == 34) w.call("hold_everything");
            w.frames(1, steps[i % 6]);
            CHECK_EQ(describe(w), straight[static_cast<std::size_t>(i)]);
        }
        CHECK(w.runtime().context().isGamePaused());
        if (expected == PlaybackStatus::Playing) {
            // Paused game, turning cursor.
            const auto before = playback(w);
            w.frames(1, 0.05);
            CHECK(playback(w).position != before.position);
        }
        CHECK(w.errors.empty());
    }
}

// --- Animated properties (Adventure.md, "Animated properties") ---------------------------------

// A layer, a room object, an actor (whose second move a walk replaces), an interface, one of its
// objects and an item placed in it, each moved with its own easing: every frame round-trips, and
// the waiters resume when (and only when) their operations complete.
SCHUIMM_TEST(AnimatedProperties_EveryTargetRoundTripsAtEveryFrame)
{
    constexpr int glideFrames = 26;
    {
        WorldGame w;
        (void)w.joined();
        w.call("glide");
        std::string all;
        for (const std::string& frame : trace(w, glideFrames)) all += frame;
        CHECK(all.contains("pennant moved\n"));
        CHECK(all.contains("mug moved\nvec2(150.0, 90.0)\n"));
        CHECK(all.contains("key moved\n"));
        CHECK(all.contains("hud moved\n"));
        CHECK(all.contains("cook moved\n"));
        CHECK(all.contains("cook walked\n"));
        CHECK(!all.contains("never"));
        CHECK(w.runtime().context().propertyOperations().empty());
    }
    bool several = false;
    bool persistent = false;
    bool walking = false;
    expectRoundTripsAtEveryFrame("glide", glideFrames, [&](const SessionSnapshot& s) {
        several |= s.operations.propertyOperations.size() >= 5;
        for (const PropertyOperationRecord& operation : s.operations.propertyOperations) persistent |= operation.persistent;
        walking |= !s.operations.walks.empty();
    });
    CHECK(several);
    CHECK(persistent);
    CHECK(walking);
}

// Rotations (two revolutions while walking, a turn and a half back), scales, fades and tints of
// room entities and an item, the hud fading out and the panel fading to 0, all at once: every
// frame round-trips; a restored fade_out() still hides its interface, a restored fade_to(0)
// does not.
SCHUIMM_TEST(AnimatedProperties_EveryPropertyRoundTripsAtEveryFrame)
{
    constexpr int transformFrames = 20;
    {
        WorldGame w;
        (void)w.joined();
        w.call("transform");
        std::string all;
        for (const std::string& frame : trace(w, transformFrames)) all += frame;
        for (const char* line : {"cook turned\n0.0\n", "cook walked\n", "pennant turned\n190.0\n", "mug shaped\n", "mug tinted\n",
                                 "key dimmed\n", "hud gone\n", "panel dimmed True\n"}) {
            if (!all.contains(line)) std::fprintf(stderr, "missing: %s\n", line);
            CHECK(all.contains(line));
        }
        CHECK(w.runtime().context().propertyOperations().empty());
        CHECK(!w.runtime().interfaceScene("hud")->visible());
        CHECK(w.runtime().interfaceScene("panel")->visible());
        CHECK(w.runtime().interfaceScene("panel")->opacity() == 0.0f);
    }
    bool turning = false;
    bool hiding = false;
    bool walking = false;
    std::size_t most = 0;
    expectRoundTripsAtEveryFrame("transform", transformFrames, [&](const SessionSnapshot& s) {
        most = std::max(most, s.operations.propertyOperations.size());
        for (const PropertyOperationRecord& operation : s.operations.propertyOperations) {
            if (const auto* angle = std::get_if<AngleChange>(&operation.change)) turning |= std::fabs(angle->displacement) > 360.0;
            hiding |= operation.hideOnCompletion;
        }
        walking |= !s.operations.walks.empty();
    });
    CHECK(most >= 7);
    CHECK(turning);
    CHECK(hiding);
    CHECK(walking);
}

// Operations replaced by others and by setters, and a fade_out() replaced by a fade_in(): the
// replaced callers' outcomes are recorded in one frame and delivered in the next, and a save
// between the two keeps them; every frame round-trips.
SCHUIMM_TEST(AnimatedProperties_SecondThoughtsRoundTripAtEveryFrame)
{
    constexpr int rethinkFrames = 12;
    {
        WorldGame w;
        (void)w.joined();
        w.call("rethink");
        std::string all;
        for (const std::string& frame : trace(w, rethinkFrames)) all += frame;
        CHECK(all.contains("cook turned back\n"));
        CHECK(all.contains("hud shown\n"));
        CHECK(!all.contains("hud gone"));
        CHECK(!all.contains("never"));
        CHECK(w.runtime().interfaceScene("hud")->visible());
        CHECK(w.runtime().context().propertyOperations().empty());
    }
    bool recordedAcrossTheSave = false;
    expectRoundTripsAtEveryFrame("rethink", rethinkFrames, [&](const SessionSnapshot& s) {
        recordedAcrossTheSave |= !s.operations.recorded.empty() && !s.operations.propertyOperations.empty();
    });
    CHECK(recordedAcrossTheSave);
}

// A restored operation ends as the original would: replaced by a new one or by a setter, its
// caller cancelled (the restored abandon handler stops it where it is, and a fade_out() never
// hides), or completed once.
// A tint saved where its rounding is closest to a half (the review's case: #030303 to #000000,
// five sixths of the way) restores and validates: every build computes the same colour.
SCHUIMM_TEST(AnimatedProperties_ATintAtARoundingBoundaryRoundTrips)
{
    WorldGame w;
    (void)w.joined();
    w.call("darken_cook");
    room::ActorInstance& cook = *w.runtime().activeRoom()->actor("cook");
    w.frames(1, 0.0); // The spawned operation starts.
    w.frames(40, 0.125); // 5 of 6 seconds, exactly.
    CHECK_EQ(cook.appearance().tint, 0x010101FFu);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    auto decoded = decodeSessionSnapshot(encodeSessionSnapshot(*snapshot));
    REQUIRE(decoded.has_value());
    REQUIRE(w.session->restoreSnapshot(*decoded).has_value());
    room::ActorInstance& restored = *w.runtime().activeRoom()->actor("cook");
    CHECK_EQ(restored.appearance().tint, 0x010101FFu);
    w.frames(8, 0.125);
    CHECK_EQ(restored.appearance().tint, 0x000000FFu);
    w.frames(4, 0.125);
    CHECK(w.runtime().context().propertyOperations().empty());
    CHECK(w.joined().contains("cook dark\n"));
    // One step either way is not where the operation puts it.
    for (const std::uint32_t tint : {0x000000FFu, 0x020202FFu}) {
        expectRejected(w, *snapshot, "tint one step off", "elapsed", [tint](SessionSnapshot& s) {
            for (auto& actor : s.world.room->actors) {
                if (actor.id == "cook") actor.state.appearance.tint = tint;
            }
        });
    }
}

SCHUIMM_TEST(AnimatedProperties_RestoredOperationsEndLikeTheirOriginals)
{
    WorldGame w;
    (void)w.joined();
    w.call("transform");
    w.frames(4, 0.1);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    auto decoded = decodeSessionSnapshot(encodeSessionSnapshot(*snapshot));
    REQUIRE(decoded.has_value());
    const auto restore = [&] {
        REQUIRE(w.session->restoreSnapshot(*decoded).has_value());
        (void)w.joined();
    };
    // Completed once each.
    restore();
    w.frames(20, 0.1);
    std::string text = w.joined();
    for (const char* line : {"cook turned\n", "pennant turned\n", "mug shaped\n", "key dimmed\n", "hud gone\n"}) {
        const std::size_t first = text.find(line);
        CHECK(first != std::string::npos);
        CHECK(text.find(line, first + 1) == std::string::npos);
    }
    CHECK(w.runtime().context().propertyOperations().empty());
    // Replaced by a setter and by a new operation.
    restore();
    const std::size_t restored = w.runtime().context().propertyOperations().size();
    REQUIRE(restored >= 5);
    w.call("stop_turning");
    w.call("shrink_mug");
    w.frames(1, 0.0);
    CHECK(w.runtime().context().propertyOperations().size() == restored - 1);
    w.frames(20, 0.1);
    text = w.joined();
    CHECK(!text.contains("cook turned"));
    CHECK(!text.contains("mug shaped"));
    CHECK(text.contains("mug shrunk\n"));
    CHECK(w.runtime().activeRoom()->actor("cook")->appearance().rotation == 45.0f);
    CHECK(w.runtime().activeRoom()->object("mug")->appearance().scale == (Vec2{0.5f, 0.5f}));
    // Their callers cancelled: every operation stops where it is; the hud stays shown.
    restore();
    InterfaceScene& hud = *w.runtime().interfaceScene("hud");
    const float hudOpacity = hud.opacity();
    const float cookRotation = w.runtime().activeRoom()->actor("cook")->appearance().rotation;
    REQUIRE(hudOpacity > 0.0f);
    REQUIRE(hudOpacity < 1.0f);
    w.host.cancelOwner(w.runtime().sessionOwner());
    CHECK(w.runtime().context().propertyOperations().empty());
    w.frames(20, 0.1);
    CHECK(hud.visible());
    CHECK(hud.opacity() == hudOpacity);
    CHECK(w.runtime().activeRoom()->actor("cook")->appearance().rotation == cookRotation);
    text = w.joined();
    CHECK(!text.contains("turned"));
    CHECK(!text.contains("hud gone"));
}

// Restarting the game in the middle of operations of every kind (interfaces, items and room
// entities) ends them all, without their callers continuing; nothing is left waiting.
SCHUIMM_TEST(AnimatedProperties_ARestartEndsEveryOperation)
{
    WorldGame w;
    (void)w.joined();
    w.call("transform");
    w.call("glide");
    w.frames(3, 0.1);
    REQUIRE(w.runtime().context().propertyOperations().size() >= 8);
    (void)w.joined();
    w.call("again");
    w.frames(30, 0.1);
    CHECK(w.runtime().context().propertyOperations().empty());
    const std::string text = w.joined();
    for (const char* line : {"turned", "moved", "shaped", "dimmed", "tinted", "hud gone"}) {
        if (text.contains(line)) std::fprintf(stderr, "after the restart: %s\n", line);
        CHECK(!text.contains(line));
    }
}

SCHUIMM_TEST(AnimatedProperties_InconsistentAppearanceOperationsAreRejected)
{
    WorldGame w;
    (void)w.joined();
    w.call("transform");
    w.frames(4, 0.1);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    using script::snapshot::Domain;
    const auto& operations = snapshot->operations.propertyOperations;
    const auto find = [&](Domain domain, AnimatedProperty property) {
        const auto found = std::ranges::find_if(operations, [&](const PropertyOperationRecord& o) {
            return o.target.domain == domain && o.property == static_cast<std::uint8_t>(property);
        });
        REQUIRE(found != operations.end());
        return static_cast<std::size_t>(found - operations.begin());
    };
    const std::size_t cookTurn = find(Domain::Actor, AnimatedProperty::Rotation);
    const std::size_t mugScale = find(Domain::Object, AnimatedProperty::Scale);
    const std::size_t mugTint = find(Domain::Object, AnimatedProperty::Tint);
    const std::size_t keyTint = find(Domain::Item, AnimatedProperty::Tint);
    const auto fade = [&](bool hiding) {
        const auto found = std::ranges::find_if(operations, [&](const PropertyOperationRecord& o) {
            return o.target.domain == Domain::Interface && o.hideOnCompletion == hiding;
        });
        REQUIRE(found != operations.end());
        return static_cast<std::size_t>(found - operations.begin());
    };
    const std::size_t hudFade = fade(true);
    const std::size_t panelFade = fade(false);
    REQUIRE(w.session->validateSnapshot(*snapshot).has_value());
    const auto op = [](SessionSnapshot& s, std::size_t i) -> PropertyOperationRecord& { return s.operations.propertyOperations[i]; };
    expectRejected(w, *snapshot, "turned elsewhere", "where the operation puts it", [&](SessionSnapshot& s) {
        std::get<AngleChange>(op(s, cookTurn).change).start += 5.0;
    });
    expectRejected(w, *snapshot, "unnormalized start", "out of range", [&](SessionSnapshot& s) {
        std::get<AngleChange>(op(s, cookTurn).change).start += 360.0;
    });
    expectRejected(w, *snapshot, "too many turns", "out of range", [&](SessionSnapshot& s) {
        std::get<AngleChange>(op(s, cookTurn).change).displacement = 2e6;
    });
    expectRejected(w, *snapshot, "scaled elsewhere", "where the operation puts it", [&](SessionSnapshot& s) {
        std::get<VectorChange>(op(s, mugScale).change).destination.y = 4.0f;
    });
    expectRejected(w, *snapshot, "flat scale", "out of range", [&](SessionSnapshot& s) {
        std::get<VectorChange>(op(s, mugScale).change).destination.x = 0.0f;
    });
    expectRejected(w, *snapshot, "transparent tint", "out of range", [&](SessionSnapshot& s) {
        std::get<ColorChange>(op(s, mugTint).change).destination &= 0xFFFFFF00u;
    });
    expectRejected(w, *snapshot, "tinted elsewhere", "where the operation puts it", [&](SessionSnapshot& s) {
        std::get<ColorChange>(op(s, mugTint).change).start ^= 0x10000000u;
    });
    expectRejected(w, *snapshot, "faded elsewhere", "where the operation puts it", [&](SessionSnapshot& s) {
        std::get<LevelChange>(op(s, panelFade).change).start = 0.5f;
    });
    expectRejected(w, *snapshot, "hiding fade to half", "hideOnCompletion", [&](SessionSnapshot& s) {
        op(s, panelFade).hideOnCompletion = true;
        std::get<LevelChange>(op(s, panelFade).change).destination = 0.5f;
    });
    expectRejected(w, *snapshot, "item tint hides", "hideOnCompletion", [&](SessionSnapshot& s) { op(s, keyTint).hideOnCompletion = true; });
    expectRejected(w, *snapshot, "item turning", "rotated", [&](SessionSnapshot& s) {
        op(s, keyTint).property = static_cast<std::uint8_t>(AnimatedProperty::Rotation);
        op(s, keyTint).change = AngleChange{0.0, 90.0};
    });
    expectRejected(w, *snapshot, "interface tint", "interface has only", [&](SessionSnapshot& s) {
        op(s, hudFade).property = static_cast<std::uint8_t>(AnimatedProperty::Tint);
        op(s, hudFade).change = ColorChange{0xFFFFFFFFu, 0xFFFFFFFFu};
        op(s, hudFade).hideOnCompletion = false;
    });
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    w.frames(20, 0.1);
    const std::string text = w.joined();
    CHECK(text.contains("cook turned\n0.0\n"));
    CHECK(text.contains("hud gone\n"));
}

SCHUIMM_TEST(AnimatedProperties_InconsistentOperationsAreRejected)
{
    WorldGame w;
    (void)w.joined();
    w.call("glide");
    w.frames(3, 0.1);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    using script::snapshot::Domain;
    const auto& operations = snapshot->operations.propertyOperations;
    REQUIRE(operations.size() >= 5);
    const auto find = [&](Domain domain) {
        const auto found = std::ranges::find_if(operations, [domain](const PropertyOperationRecord& o) { return o.target.domain == domain; });
        REQUIRE(found != operations.end());
        return static_cast<std::size_t>(found - operations.begin());
    };
    const std::size_t mug = find(Domain::Object);
    const std::size_t hud = find(Domain::Interface);
    const std::size_t cook = find(Domain::Actor);
    REQUIRE(operations[mug].elapsed > 0.0);
    REQUIRE(w.session->validateSnapshot(*snapshot).has_value());
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    expectRejected(w, *snapshot, "duplicate", "second operation", [&](SessionSnapshot& s) {
        s.operations.propertyOperations.push_back(s.operations.propertyOperations[mug]);
    });
    expectRejected(w, *snapshot, "domain", "target", [&](SessionSnapshot& s) {
        s.operations.propertyOperations[mug].target = SnapshotReference::live(Domain::Sound, 0);
    });
    expectRejected(w, *snapshot, "persistent", "persistent", [&](SessionSnapshot& s) {
        s.operations.propertyOperations[hud].persistent = false;
    });
    expectRejected(w, *snapshot, "room entity persistent", "persistent", [&](SessionSnapshot& s) {
        s.operations.propertyOperations[mug].persistent = true;
    });
    expectRejected(w, *snapshot, "property", "property", [&](SessionSnapshot& s) { s.operations.propertyOperations[mug].property = 9; });
    expectRejected(w, *snapshot, "kind of change", "change", [&](SessionSnapshot& s) {
        s.operations.propertyOperations[mug].change = AngleChange{0.0, 90.0};
    });
    expectRejected(w, *snapshot, "zero duration", "duration", [&](SessionSnapshot& s) { s.operations.propertyOperations[mug].duration = 0.0; });
    expectRejected(w, *snapshot, "long duration", "duration", [&](SessionSnapshot& s) {
        s.operations.propertyOperations[mug].duration = 3600.5;
    });
    expectRejected(w, *snapshot, "elapsed", "elapsed", [&](SessionSnapshot& s) {
        s.operations.propertyOperations[hud].elapsed = s.operations.propertyOperations[hud].duration;
    });
    expectRejected(w, *snapshot, "nan elapsed", "elapsed", [&](SessionSnapshot& s) { s.operations.propertyOperations[hud].elapsed = nan; });
    expectRejected(w, *snapshot, "easing", "easing", [&](SessionSnapshot& s) { s.operations.propertyOperations[cook].easing = 4; });
    expectRejected(w, *snapshot, "hide", "hideOnCompletion", [&](SessionSnapshot& s) {
        s.operations.propertyOperations[hud].hideOnCompletion = true;
    });
    expectRejected(w, *snapshot, "destination", "change", [&](SessionSnapshot& s) {
        std::get<VectorChange>(s.operations.propertyOperations[cook].change).destination.x = 2e6f;
    });
    expectRejected(w, *snapshot, "off its curve", "where the operation puts it", [&](SessionSnapshot& s) {
        std::get<VectorChange>(s.operations.propertyOperations[mug].change).start.x += 1.0f;
    });
    expectRejected(w, *snapshot, "another easing", "where the operation puts it", [&](SessionSnapshot& s) {
        s.operations.propertyOperations[mug].easing = static_cast<std::uint8_t>(Easing::Linear);
    });
    expectRejected(w, *snapshot, "moved", "where the operation puts it", [&](SessionSnapshot& s) {
        s.world.interfaces[s.operations.propertyOperations[hud].target.id].position.y += 0.5f;
    });
    expectRejected(w, *snapshot, "no token", "token", [&](SessionSnapshot& s) {
        s.operations.propertyOperations[cook].token = SnapshotReference::null(Domain::Token);
    });
    expectRejected(w, *snapshot, "shared token", "token", [&](SessionSnapshot& s) {
        s.operations.propertyOperations[cook].token = s.operations.propertyOperations[mug].token;
    });
    // The game still restores the valid snapshot and finishes.
    REQUIRE(w.session->restoreSnapshot(*snapshot).has_value());
    w.frames(26, 0.1);
    const std::string text = w.joined();
    CHECK(text.contains("mug moved\nvec2(150.0, 90.0)\n"));
    CHECK(text.contains("cook walked\n"));
}

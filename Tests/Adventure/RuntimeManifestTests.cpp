// The runtime manifest (RuntimeManifest.h): what it stores, that writing is deterministic, and
// what the reader rejects.

#include "TestFramework.h"

#include "Adventure/RuntimeManifest.h"
#include "CompiledRecordChecks.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "TestAssets.h"

#include <string>
#include <utility>
#include <vector>

using namespace schuimm;
using namespace schuimm::adventure;

namespace {

AssetPath asset(std::string_view text)
{
    return AssetPath::parse(text).value();
}

Sha256Digest digestOf(std::string_view text)
{
    return Sha256::of(std::as_bytes(std::span(text.data(), text.size())));
}

void seal(GameManifest& manifest)
{
    const auto [resources, media] = componentFingerprints(manifest.entries);
    manifest.fingerprints.resources = resources;
    manifest.fingerprints.media = media;
}

GameManifest sample()
{
    GameManifest manifest;
    manifest.fingerprints.gameId = "sample";
    manifest.fingerprints.program = digestOf("program");
    manifest.entries = {
        {asset("Actors/Hero.actor.json"), ManifestKind::Actor, digestOf("hero")},
        {asset("Fonts/Body.ttf"), ManifestKind::Font, digestOf("font")},
        {asset("Rooms/Hall.room.json"), ManifestKind::Room, digestOf("hall")},
        {asset("Rooms/Yard.room.json"), ManifestKind::Room, digestOf("yard")},
        {asset("Sample.game.json"), ManifestKind::Game, digestOf("game")},
        {asset("Scripts/Sample.schb"), ManifestKind::Program, digestOf("program bytes")},
        {asset("Sounds/door.ogg"), ManifestKind::Audio, digestOf("door")},
        {asset("hall.png"), ManifestKind::Image, digestOf("image")},
    };
    // The game definition's order, not the entries'.
    manifest.rooms = {{"yard", asset("Rooms/Yard.room.json")}, {"hall", asset("Rooms/Hall.room.json")}};
    seal(manifest);
    return manifest;
}

void rejected(const std::function<void(GameManifest&)>& change, std::string_view expected, bool reseal = true)
{
    GameManifest manifest = sample();
    change(manifest);
    if (reseal) seal(manifest);
    auto decoded = decodeRuntimeManifest(encodeRuntimeManifest(manifest), "Test/resource.json");
    REQUIRE(!decoded.has_value());
    test::checkErrorMentions(decoded.error(), ErrorCode::InvalidData, expected);
}

} // namespace

SCHUIMM_TEST(RuntimeManifest_RoundTripsAndIsDeterministic)
{
    const GameManifest manifest = sample();
    const std::vector<std::byte> bytes = encodeRuntimeManifest(manifest);
    CHECK(bytes == encodeRuntimeManifest(sample()));
    CHECK(std::string_view(reinterpret_cast<const char*>(bytes.data()), 4) == "SCMF");
    auto decoded = decodeRuntimeManifest(bytes, "Sample.game.json");
    if (!decoded) std::printf("    %s\n", decoded.error().message.c_str());
    REQUIRE(decoded.has_value());
    CHECK(*decoded == manifest);
    CHECK(decoded->entries[2].role() == ManifestRole::Resource);
    CHECK(decoded->entries[1].role() == ManifestRole::Media);
    CHECK(decoded->entries[5].role() == ManifestRole::Program);

    CHECK(runtimeManifestPath(asset("Sample.game.json")).value() == asset("Sample.manifestb"));
    CHECK(!runtimeManifestPath(asset("Games/Other.json")).has_value());
    CHECK(!runtimeManifestPath(asset("Sample.png")).has_value());
}

SCHUIMM_TEST(RuntimeManifest_RejectDamagedAndForeignFiles)
{
    test::checkRecordDamageRejected(encodeRuntimeManifest(sample()), "runtime manifest", decodeRuntimeManifest);
}

SCHUIMM_TEST(RuntimeManifest_RejectInconsistentManifests)
{
    rejected([](GameManifest& m) { std::swap(m.entries[0], m.entries[1]); }, "entries[1].path: 'Actors/Hero.actor.json' is not after");
    rejected([](GameManifest& m) { m.entries[1] = m.entries[0]; }, "entries[1].path: 'Actors/Hero.actor.json' is not after");
    rejected([](GameManifest& m) { m.entries[4].kind = ManifestKind::Item; }, "entries: has 0 game definitions");
    rejected([](GameManifest& m) { m.entries[0].kind = ManifestKind::Game; }, "entries: has 2 game definitions");
    rejected([](GameManifest& m) { m.entries[5].kind = ManifestKind::Image; }, "entries: has 0 programs");
    rejected([](GameManifest& m) { m.entries[2].path = m.rooms[1].path = asset("Rooms/Hall.json"); },
             "entries[2].path: expected a file ending in .room.json");
    rejected([](GameManifest& m) { m.rooms[1].id = "yard"; }, "rooms[1].id: 'yard' is used twice");
    rejected([](GameManifest& m) { m.rooms[1].path = m.rooms[0].path; }, "rooms[1].path: 'Rooms/Yard.room.json' is listed twice");
    rejected([](GameManifest& m) { m.rooms[1].path = asset("Actors/Hero.actor.json"); },
             "rooms[1].path: 'Actors/Hero.actor.json' is not an entry of kind room");
    rejected([](GameManifest& m) { m.rooms.pop_back(); }, "rooms: lists 1 rooms, but the entries have 2");
    rejected([](GameManifest& m) { m.rooms[0].id = "not an id"; }, "rooms[0].id");
    rejected([](GameManifest& m) { m.entries[7].digest[0] ^= 1; }, "the component fingerprints do not match the entries", false);
    rejected([](GameManifest& m) { m.fingerprints.resources[0] ^= 1; }, "the component fingerprints do not match the entries",
             false);

    // An unknown kind.
    GameManifest manifest = sample();
    std::vector<std::byte> bytes = encodeRuntimeManifest(manifest);
    const std::string_view path = "hall.png";
    const std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    const std::size_t at = text.find(path);
    REQUIRE(at != std::string::npos);
    bytes[at + path.size()] = std::byte{static_cast<std::uint8_t>(manifestKindCount)};
    test::resealRecord(bytes);
    auto decoded = decodeRuntimeManifest(bytes, "Test/resource.json");
    REQUIRE(!decoded.has_value());
    test::checkErrorMentions(decoded.error(), ErrorCode::InvalidData, "entries[7].kind: unknown value 13");
}

// readRuntimeManifest: the manifest found for a game must be that game's.
SCHUIMM_TEST(RuntimeManifest_ReadChecksTheGame)
{
    const std::string root = test::makeScratchDirectory("runtime-manifest");
    const std::vector<std::byte> bytes = encodeRuntimeManifest(sample());
    REQUIRE(fs::writeFile(path::join(root, "Sample.manifestb"), bytes).has_value());
    REQUIRE(fs::writeFile(path::join(root, "Other.manifestb"), bytes).has_value());
    const AssetLocator compiled = AssetLocator::create(root).value();
    auto read = readRuntimeManifest(compiled, asset("Sample.game.json"));
    REQUIRE(read.has_value());
    CHECK(*read == sample());
    auto foreign = readRuntimeManifest(compiled, asset("Other.game.json"));
    REQUIRE(!foreign.has_value());
    test::checkErrorMentions(foreign.error(), ErrorCode::InvalidData, "Other.game.json: the runtime manifest in '");
    test::checkErrorMentions(foreign.error(), ErrorCode::InvalidData, "belongs to the game 'Sample.game.json'");
    auto missing = readRuntimeManifest(compiled, asset("Missing.game.json"));
    REQUIRE(!missing.has_value());
    test::checkErrorMentions(missing.error(), ErrorCode::NotFound, "Missing.game.json: runtime manifest 'Missing.manifestb' is missing");
}

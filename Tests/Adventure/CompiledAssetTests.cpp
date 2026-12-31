// The compiled asset cache of the game build (CompiledAssets.h) and compiled resources at run time
// (Room/CompiledResources.h), on a scratch copy of the ActorDemo assets: what a repeat build
// reuses, what an edit invalidates, what a failure keeps, and how the runtime reports bad
// binaries.

#include "TestFramework.h"

#include "Adventure/CompiledAssets.h"
#include "Adventure/GameBuild.h"
#include "Adventure/GameExport.h"
#include "Adventure/GameManifest.h"
#include "Adventure/GameRecords.h"
#include "Adventure/GameSession.h"
#include "Adventure/RuntimeManifest.h"
#include "Animation/AnimationRecords.h"
#include "Animation/KeyframeClipBinary.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Image/Image.h"
#include "Core/Logging/Logger.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/Image/ImageEncoder.h"
#include "Room/ActorLibrary.h"
#include "Room/ActorRecords.h"
#include "Room/CompiledResources.h"
#include "Room/RoomResourceLoader.h"
#include "Script/Bytecode/BytecodeWriter.h"
#include "Script/Runtime/ScriptHost.h"
#include "TestAssets.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

using namespace schuimm;
using namespace schuimm::adventure;

namespace {

const AssetPath gamePath = AssetPath::parse("ActorDemo.game.json").value();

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

std::string readText(const std::string& file)
{
    const auto bytes = fs::readFile(file);
    REQUIRE(bytes.has_value());
    return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
}

void writeText(const std::string& file, std::string_view text)
{
    REQUIRE(fs::writeFile(file, std::as_bytes(std::span(text.data(), text.size()))).has_value());
}

// Replaces the first `from` in the file (which must contain it).
void edit(const std::string& file, std::string_view from, std::string_view to)
{
    std::string text = readText(file);
    const auto at = text.find(from);
    REQUIRE(at != std::string::npos);
    text.replace(at, from.size(), to);
    writeText(file, text);
}

// A scratch game (a copy of the ActorDemo assets) and a cache directory beside it.
struct Scratch {
    std::string root;
    std::string assets;
    std::string cache;

    explicit Scratch(std::string_view name)
        : root(test::makeScratchDirectory(name))
        , assets(path::join(root, "Assets"))
        , cache(path::join(root, "Cache"))
    {
        copyTree(SCHUIMM_ACTOR_DEMO_ASSET_DIR, assets);
    }

    [[nodiscard]] std::string asset(std::string_view path) const { return path::join(assets, path); }
    [[nodiscard]] std::string output(std::string_view clip) const
    {
        return path::join(cache, concat("Objects/Actors/Puppet/", clip, ".clipb"));
    }
    // The clip as published in the game's output.
    [[nodiscard]] std::string published(std::string_view clip) const
    {
        return path::join(cache, concat("Output/Actors/Puppet/", clip, ".clipb"));
    }
    [[nodiscard]] std::string record(std::string_view clip) const
    {
        return path::join(cache, concat("Records/Actors/Puppet/", clip, ".clip.json.record"));
    }
};

struct BuildOutcome {
    Status status;
    CompiledAssetReport report;
    std::set<std::string> converted;
};

// One schuimmc --game ... --compiled-assets run: a fresh cache object over `cache` (and
// --archive `archive`, when given).
BuildOutcome build(const std::string& assets, const std::string& cache, const std::string& archive = {})
{
    const AssetLocator locator = AssetLocator::create(assets).value();
    auto opened = CompiledAssetCache::open(cache);
    REQUIRE(opened.has_value());
    if (!archive.empty()) REQUIRE(opened->publishArchive(archive).has_value());
    BuildOutcome outcome;
    auto built = compileGame(locator, gamePath, true, &*opened);
    if (!built) {
        outcome.status = std::unexpected(built.error());
    } else if (!(*built)->result.success) {
        outcome.status = makeError(ErrorCode::InvalidData, "script errors");
    } else {
        outcome.status = opened->commit(); // As schuimmc does once everything else succeeded.
    }
    outcome.report = opened->report();
    for (const AssetPath& asset : outcome.report.convertedAssets) outcome.converted.insert(asset.string());
    return outcome;
}

// A headless game session (no window, textures or audio) of the demo game.
struct HeadlessGame {
    Logger logger{LogLevel::Off};
    script::ScriptHost host{logger};
    std::optional<AdventureNatives> natives;
    std::unique_ptr<GameSession> session;

    ~HeadlessGame()
    {
        if (session) host.stopAll();
    }
};

Result<std::unique_ptr<HeadlessGame>> startHeadless(const AssetLocator* assets, const AssetLocator* compiled,
                                                    const std::string& saves)
{
    auto running = std::make_unique<HeadlessGame>();
    auto natives = AdventureNatives::bind(running->host.natives());
    REQUIRE(natives.has_value());
    running->natives.emplace(std::move(*natives));
    auto created = GameSession::create({.host = &running->host, .natives = &*running->natives, .assets = assets,
                                        .compiledAssets = compiled, .game = gamePath,
                                        .presentation = {.virtualResolution = {640, 360}}, .saveDirectory = saves});
    if (!created) return std::unexpected(created.error());
    running->session = std::move(*created);
    return running;
}

std::set<std::string> puppetClips(std::initializer_list<std::string_view> names)
{
    std::set<std::string> out;
    for (const std::string_view name : names) out.insert(concat("Actors/Puppet/", name, ".clip.json"));
    return out;
}

std::vector<std::string> outputFiles(const std::string& cache)
{
    const auto entries = fs::listDirectory(path::join(cache, "Output/Actors/Puppet"));
    REQUIRE(entries.has_value());
    // The compiled resources only: the puppet's images are staged there too.
    std::vector<std::string> names;
    for (const auto& entry : *entries) {
        if (!entry.name.ends_with(".png")) names.push_back(entry.name);
    }
    return names;
}

constexpr std::size_t demoClipCount = 11;
constexpr std::size_t demoSheetCount = 5;
constexpr std::size_t demoAnimationCount = 12; // Actors, scene objects, interfaces and an item.
constexpr std::size_t demoRigCount = 1;
constexpr std::size_t demoRoomCount = 5;
constexpr std::size_t demoInterfaceCount = 9;
constexpr std::size_t demoActorCount = 7;
constexpr std::size_t demoItemCount = 5;
constexpr std::size_t demoResourceCount = demoClipCount + demoSheetCount + demoAnimationCount + demoRigCount +
                                          demoRoomCount + demoInterfaceCount + demoActorCount + demoItemCount + 1; // The game.
// Actors/Puppet: its clips, its rig, its spritesheet and the actor.
constexpr std::size_t puppetOutputCount = demoClipCount + 3;
const std::string puppetSheet = "Actors/Puppet/puppet.sprites.json";
const std::string puppetRig = "Actors/Puppet/puppet.rig.json";

std::vector<std::byte> fileBytes(const std::string& file)
{
    auto bytes = fs::readFile(file);
    REQUIRE(bytes.has_value());
    return std::move(*bytes);
}

} // namespace

SCHUIMM_TEST(CompiledAssets_RepeatBuildConvertsNothing)
{
    const Scratch scratch("compiled-repeat");
    const BuildOutcome first = build(scratch.assets, scratch.cache);
    REQUIRE(first.status.has_value());
    CHECK_EQ(first.report.converted, demoResourceCount);
    CHECK_EQ(first.report.reused, std::size_t{0});
    CHECK_EQ(outputFiles(scratch.cache).size(), puppetOutputCount);
    CHECK(fs::fileInfo(path::join(scratch.cache, "Output/Rooms/Hall.roomb")).has_value());
    CHECK(fs::fileInfo(path::join(scratch.cache, "Output/Interface/VerbBar.interfaceb")).has_value());
    CHECK(fs::fileInfo(path::join(scratch.cache, "Output/Actors/Puppet/puppet.rigb")).has_value());
    CHECK(fs::fileInfo(path::join(scratch.cache, "Output/Actors/Cook/cook.spritesb")).has_value());
    CHECK(fs::fileInfo(path::join(scratch.cache, "Output/Interface/busy.animb")).has_value());
    CHECK(fs::fileInfo(path::join(scratch.cache, "Output/Items/Orb/orb.animb")).has_value());
    CHECK(fs::fileInfo(path::join(scratch.cache, "Output/Actors/Walker/walker.actorb")).has_value());
    CHECK(fs::fileInfo(path::join(scratch.cache, "Output/Items/Orb/Orb.itemb")).has_value());
    CHECK(fs::fileInfo(path::join(scratch.cache, "Output/ActorDemo.gameb")).has_value());
    const BuildOutcome second = build(scratch.assets, scratch.cache);
    REQUIRE(second.status.has_value());
    CHECK_EQ(second.report.converted, std::size_t{0});
    CHECK_EQ(second.report.reused, demoResourceCount);
}

// Editing one keyframe converts that clip only; a clean build of the edited game gives the same
// bytes for every clip as the incremental one.
SCHUIMM_TEST(CompiledAssets_KeyframeEditConvertsOnlyItsClip)
{
    const Scratch scratch("compiled-keyframe");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const auto before = fs::readFile(scratch.output("wave"));
    REQUIRE(before.has_value());
    edit(scratch.asset("Actors/Puppet/wave.clip.json"), R"("frame": 8, "value": -150)", R"("frame": 8, "value": -140)");
    const BuildOutcome edited = build(scratch.assets, scratch.cache);
    REQUIRE(edited.status.has_value());
    CHECK(edited.converted == puppetClips({"wave"}));
    CHECK_EQ(edited.report.reused, demoResourceCount - 1);
    CHECK(*fs::readFile(scratch.output("wave")) != *before);

    const std::string clean = path::join(scratch.root, "Clean");
    const BuildOutcome cleanBuild = build(scratch.assets, clean);
    REQUIRE(cleanBuild.status.has_value());
    CHECK_EQ(cleanBuild.report.converted, demoResourceCount);
    const auto names = outputFiles(scratch.cache);
    CHECK(names == outputFiles(clean));
    for (const std::string& name : names) {
        const auto incremental = fs::readFile(path::join(scratch.cache, concat("Output/Actors/Puppet/", name)));
        const auto fresh = fs::readFile(path::join(clean, concat("Output/Actors/Puppet/", name)));
        REQUIRE(incremental.has_value());
        REQUIRE(fresh.has_value());
        CHECK(*incremental == *fresh);
    }
}

// A baked rectangle comes from the spritesheet: moving one converts the sheet and invalidates the
// rig and clips using it; reformatting the sheet converts it to the same bytes and invalidates
// nothing else.
SCHUIMM_TEST(CompiledAssets_SpriteSheetEditInvalidatesTheClipsUsingIt)
{
    const Scratch scratch("compiled-sheet");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const std::string sheet = scratch.asset("Actors/Puppet/puppet.sprites.json");
    const auto sheetBefore = fileBytes(path::join(scratch.cache, "Output/Actors/Puppet/puppet.spritesb"));
    writeText(sheet, concat("\n  ", readText(sheet), "\n"));
    const BuildOutcome reformatted = build(scratch.assets, scratch.cache);
    REQUIRE(reformatted.status.has_value());
    CHECK(reformatted.converted == std::set<std::string>{puppetSheet});
    CHECK(fileBytes(path::join(scratch.cache, "Output/Actors/Puppet/puppet.spritesb")) == sheetBefore);

    const auto talkBefore = fs::readFile(scratch.output("talk"));
    edit(sheet, R"("mouth_open": { "page": "face", "source": [20, 0, 6, 6])", R"("mouth_open": { "page": "face", "source": [20, 0, 6, 5])");
    const BuildOutcome moved = build(scratch.assets, scratch.cache);
    REQUIRE(moved.status.has_value());
    std::set<std::string> expected = puppetClips({"sad", "surprised", "talk", "walk"});
    expected.insert({puppetSheet, puppetRig});
    CHECK(moved.converted == expected);
    CHECK_EQ(moved.report.reused, demoResourceCount - expected.size());
    CHECK(*fs::readFile(scratch.output("talk")) != *talkBefore);
}

// An individual grid pivot reaches every compiled user of the sprite, and only those: the sheet, a
// rig's rest sprite, a keyframe clip's sprite and a traditional animation's frame.
SCHUIMM_TEST(CompiledAssets_GridPivotEditReachesEveryConsumer)
{
    const Scratch scratch("compiled-pivots");
    const std::string cook = scratch.asset("Actors/Cook/cook.anim.json");
    edit(cook, R"("spritesheets": {)", R"("spritesheets": { "p": "Actors/Puppet/puppet.sprites.json",)");
    edit(cook, R"("clips": {)", R"("clips": { "stride": { "fps": 2, "loop": true, "frames": [
        { "sheet": "p", "sprite": "legs_stand" }, { "sheet": "p", "sprite": "legs_stride_a" } ] },)");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());

    const auto pivots = [&](Vec2 stand, Vec2 stride) {
        const auto sheet = animation::decodeSpriteSheetRecord(
            fileBytes(path::join(scratch.cache, "Output/Actors/Puppet/puppet.spritesb")), "sheet");
        const auto rig = animation::decodeRigRecord(
            fileBytes(path::join(scratch.cache, "Output/Actors/Puppet/puppet.rigb")), "rig");
        const auto anim = animation::decodeAnimationRecord(
            fileBytes(path::join(scratch.cache, "Output/Actors/Cook/cook.animb")), "anim");
        const auto walk = animation::decodeKeyframeClipBinary(fileBytes(scratch.published("walk")), "walk");
        REQUIRE(sheet.has_value() && rig.has_value() && anim.has_value() && walk.has_value());
        CHECK(sheet->find("legs_stand")->sprite.pivot == stand);
        CHECK(sheet->find("legs_stride_a")->sprite.pivot == stride);
        const auto node = rig->findNode("legs");
        REQUIRE(node.has_value());
        CHECK(rig->nodes[*node].restSprite == sheet->find("legs_stand")->sprite);
        const auto clip = std::find_if(anim->clips.begin(), anim->clips.end(),
                                              [](const animation::AnimationClip& c) { return c.name == "stride"; });
        REQUIRE(clip != anim->clips.end() && clip->frames.size() == 2);
        CHECK(clip->frames[0].sprite == sheet->find("legs_stand")->sprite);
        CHECK(clip->frames[1].sprite == sheet->find("legs_stride_a")->sprite);
        CHECK(std::find(walk->sprites.begin(), walk->sprites.end(), sheet->find("legs_stride_a")->sprite) != walk->sprites.end());
    };
    pivots({9, 16}, {9, 16});

    const std::string sheet = scratch.asset(puppetSheet);
    edit(sheet, R"("pivot": [9, 16],)", R"("pivot": [9, 16], "pivots": { "legs_stride_a": [-3, 21.5] },)");
    const BuildOutcome changed = build(scratch.assets, scratch.cache);
    REQUIRE(changed.status.has_value());
    CHECK(changed.converted.contains(puppetSheet));
    CHECK(changed.converted.contains(puppetRig));
    CHECK(changed.converted.contains("Actors/Cook/cook.anim.json"));
    CHECK(changed.converted.contains("Actors/Puppet/walk.clip.json"));
    CHECK(!changed.converted.contains("Actors/Cook/cook.sprites.json"));
    pivots({9, 16}, {-3, 21.5f});

    // An unchanged build reuses everything; another override value is noticed again.
    CHECK(build(scratch.assets, scratch.cache).converted.empty());
    edit(sheet, "[-3, 21.5]", "[-3, 22]");
    CHECK(build(scratch.assets, scratch.cache).converted.contains(puppetRig));
    pivots({9, 16}, {-3, 22});

    // An override of an unknown cell fails the build and keeps the published output.
    edit(sheet, R"("legs_stride_a": [)", R"("torso": [)");
    CHECK(!build(scratch.assets, scratch.cache).status.has_value());
    pivots({9, 16}, {-3, 22});
}

// Rigs are not clip dependencies: a rig edit converts only the rig and reuses every clip, but
// binding still runs, so a rig without a node a reused clip animates fails the build.
SCHUIMM_TEST(CompiledAssets_RigEditReusesClipsAndRevalidatesBinding)
{
    const Scratch scratch("compiled-rig");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const std::string rig = scratch.asset("Actors/Puppet/puppet.rig.json");
    edit(rig, R"("position": [0, -25])", R"("position": [0, -26])");
    const BuildOutcome moved = build(scratch.assets, scratch.cache);
    REQUIRE(moved.status.has_value());
    CHECK(moved.converted == std::set<std::string>{puppetRig});
    CHECK_EQ(moved.report.reused, demoResourceCount - 1);

    std::string text = readText(rig);
    for (auto at = text.find("\"arm_front\""); at != std::string::npos; at = text.find("\"arm_front\"", at)) {
        text.replace(at, 11, "\"arm_other\"");
    }
    writeText(rig, text);
    const BuildOutcome renamed = build(scratch.assets, scratch.cache);
    REQUIRE(!renamed.status.has_value());
    CHECK(renamed.status.error().message.find("arm_front") != std::string::npos);
    CHECK(renamed.converted == std::set<std::string>{puppetRig}); // The rig itself is valid.
}

// A malformed clip reports its logical path and the JSON field; the last good output and its
// record stay as they were, and fixing the clip converts it again.
SCHUIMM_TEST(CompiledAssets_FailedConversionKeepsTheLastOutput)
{
    const Scratch scratch("compiled-malformed");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const auto output = fs::readFile(scratch.output("wave"));
    const auto record = fs::readFile(scratch.record("wave"));
    const auto published = fs::readFile(scratch.published("wave"));
    REQUIRE(output.has_value());
    REQUIRE(record.has_value());
    REQUIRE(published.has_value());
    CHECK(*published == *output);
    const std::string clip = scratch.asset("Actors/Puppet/wave.clip.json");
    const std::string good = readText(clip);
    edit(clip, R"("frame": 8, "value": -150)", R"("frame": -3, "value": -150)");
    const BuildOutcome broken = build(scratch.assets, scratch.cache);
    REQUIRE(!broken.status.has_value());
    const std::string& message = broken.status.error().message;
    std::printf("    %s\n", message.c_str());
    CHECK(message.find("Actors/Puppet/wave.clip.json: tracks[0].keyframes[1].frame") != std::string::npos);
    CHECK(*fs::readFile(scratch.output("wave")) == *output);
    CHECK(*fs::readFile(scratch.record("wave")) == *record);
    CHECK(*fs::readFile(scratch.published("wave")) == *published); // Nothing was published.
    CHECK(!broken.report.published);
    writeText(clip, good);
    const BuildOutcome fixed = build(scratch.assets, scratch.cache);
    REQUIRE(fixed.status.has_value());
    CHECK_EQ(fixed.report.converted, std::size_t{0}); // The source is the one the kept output was made from.
}

// A damaged cached output or record is never reused: the clip is converted again.
SCHUIMM_TEST(CompiledAssets_DamagedCacheEntriesAreConvertedAgain)
{
    const Scratch scratch("compiled-damaged");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    auto output = fs::readFile(scratch.output("wave"));
    REQUIRE(output.has_value());
    output->back() ^= std::byte{1};
    REQUIRE(fs::writeFile(scratch.output("wave"), *output).has_value());
    writeText(scratch.record("bow"), "garbage");
    REQUIRE(fs::remove(scratch.output("idle")).has_value());
    const BuildOutcome rebuilt = build(scratch.assets, scratch.cache);
    REQUIRE(rebuilt.status.has_value());
    CHECK(rebuilt.converted == puppetClips({"wave", "bow", "idle"}));
    CHECK(animation::decodeKeyframeClipBinary(*fs::readFile(scratch.output("wave")), "wave").has_value());
}

// The runtime's compiled clips: the same actors load, the manifest (reading compiled rooms and
// interfaces too) keeps the source fingerprints, and missing, damaged and unsupported binaries are
// errors that name the clip.
SCHUIMM_TEST(CompiledResources_RuntimeClipsLoadAndReportBadBinaries)
{
    const Scratch scratch("compiled-runtime");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const AssetLocator sources = AssetLocator::create(scratch.assets).value();
    {
        // The manifest hashes the program, which the game build writes.
        auto built = compileGame(sources, gamePath);
        REQUIRE(built.has_value() && (*built)->result.success);
        const auto program = script::writeBytecode((*built)->result.module);
        REQUIRE(program.has_value());
        REQUIRE(fs::createDirectories(scratch.asset("Scripts")).has_value());
        REQUIRE(fs::writeFile(scratch.asset("Scripts/ActorDemo.schb"), *program).has_value());
    }
    const AssetLocator compiled = AssetLocator::create(path::join(scratch.cache, "Output")).value();
    const AssetPath actor = AssetPath::parse("Actors/Puppet/puppet.actor.json").value();
    const AssetPath wave = AssetPath::parse("Actors/Puppet/wave.clip.json").value();

    room::ActorLibrary fromJson(sources);
    const GameResourceSources compiledSources = compiledGameResourceSources(compiled);
    room::ActorLibrary fromBinary(sources, compiledSources);
    REQUIRE(fromJson.load(actor).has_value());
    REQUIRE(fromBinary.load(actor).has_value());
    CHECK(**fromBinary.loadKeyframeClip(wave) == **fromJson.loadKeyframeClip(wave));
    // The rig and its sheet come from their records; compiled sprites read no image header.
    const AssetPath rig = AssetPath::parse("Actors/Puppet/puppet.rig.json").value();
    const AssetPath sheet = AssetPath::parse("Actors/Puppet/puppet.sprites.json").value();
    CHECK(**fromBinary.loadRig(rig) == **fromJson.loadRig(rig));
    CHECK(**fromBinary.loadSpriteSheet(sheet) == **fromJson.loadSpriteSheet(sheet));

    const auto jsonManifest = buildGameManifest(sources, gamePath);
    const auto binaryManifest = buildGameManifest(sources, gamePath, compiledSources);
    REQUIRE(jsonManifest.has_value());
    REQUIRE(binaryManifest.has_value());
    CHECK(jsonManifest->fingerprints.resources == binaryManifest->fingerprints.resources);
    CHECK(jsonManifest->fingerprints.media == binaryManifest->fingerprints.media);
    CHECK_EQ(jsonManifest->entries.size(), binaryManifest->entries.size());

    const auto loadWave = [&]() {
        room::ActorLibrary library(sources, room::compiledResourceSources(compiled));
        return library.loadKeyframeClip(wave);
    };
    const auto bytes = fs::readFile(scratch.published("wave"));
    REQUIRE(bytes.has_value());
    REQUIRE(fs::remove(scratch.published("wave")).has_value());
    auto missing = loadWave();
    REQUIRE(!missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);
    CHECK(missing.error().message.find("Actors/Puppet/wave.clip.json: compiled clip 'Actors/Puppet/wave.clipb' is missing") !=
          std::string::npos);

    auto damaged = *bytes;
    damaged.back() ^= std::byte{1};
    REQUIRE(fs::writeFile(scratch.published("wave"), damaged).has_value());
    auto corrupt = loadWave();
    REQUIRE(!corrupt.has_value());
    CHECK(corrupt.error().code == ErrorCode::InvalidData);
    CHECK(corrupt.error().message.find("Actors/Puppet/wave.clip.json: compiled clip: checksum mismatch") != std::string::npos);

    auto future = *bytes;
    future[4] = std::byte{9};
    REQUIRE(fs::writeFile(scratch.published("wave"), future).has_value());
    auto unsupported = loadWave();
    REQUIRE(!unsupported.has_value());
    CHECK(unsupported.error().code == ErrorCode::Unsupported);
    CHECK(unsupported.error().message.find("format 9.0 is not supported") != std::string::npos);
}

// Rooms and interfaces: an edit converts only that resource; a malformed one reports its field and
// keeps the last output; the files a reused room names are still checked.
SCHUIMM_TEST(CompiledAssets_RoomAndInterfaceEdits)
{
    const Scratch scratch("compiled-rooms");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const std::string hall = scratch.asset("Rooms/Hall.room.json");
    const std::string hallOutput = path::join(scratch.cache, "Output/Rooms/Hall.roomb");
    const std::string hallRecord = path::join(scratch.cache, "Records/Rooms/Hall.room.json.record");
    const std::vector<std::byte> output = fileBytes(hallOutput);
    const std::vector<std::byte> record = fileBytes(hallRecord);

    edit(hall, R"("position": [320, 300], "facing": "south")", R"("position": [321, 300], "facing": "south")");
    const BuildOutcome moved = build(scratch.assets, scratch.cache);
    REQUIRE(moved.status.has_value());
    CHECK(moved.converted == std::set<std::string>({"Rooms/Hall.room.json"}));
    CHECK_EQ(moved.report.reused, demoResourceCount - 1);
    const std::vector<std::byte> movedOutput = fileBytes(hallOutput);
    CHECK(movedOutput != output);

    // Reformatting an interface converts it again (its source bytes are the key) to the same bytes.
    const std::string notice = path::join(scratch.cache, "Output/Interface/Notice.interfaceb");
    const std::vector<std::byte> noticeBefore = fileBytes(notice);
    edit(scratch.asset("Interface/Notice.interface.json"), R"("id": "notice")", R"("id":  "notice")");
    const BuildOutcome spaced = build(scratch.assets, scratch.cache);
    REQUIRE(spaced.status.has_value());
    CHECK(spaced.converted == std::set<std::string>({"Interface/Notice.interface.json"}));
    CHECK(fileBytes(notice) == noticeBefore);

    const std::vector<std::byte> movedRecord = fileBytes(hallRecord);
    edit(hall, R"("facing": "south")", R"("facing": "sideways")");
    const BuildOutcome broken = build(scratch.assets, scratch.cache);
    REQUIRE(!broken.status.has_value());
    std::printf("    %s\n", broken.status.error().message.c_str());
    CHECK(broken.status.error().message.find("Rooms/Hall.room.json: actors[0].facing: unknown facing 'sideways'") !=
          std::string::npos);
    CHECK(fileBytes(hallOutput) == movedOutput);
    CHECK(fileBytes(hallRecord) == movedRecord);
    edit(hall, R"("facing": "sideways")", R"("facing": "south")");
    const BuildOutcome fixed = build(scratch.assets, scratch.cache);
    REQUIRE(fixed.status.has_value());
    CHECK_EQ(fixed.report.converted, std::size_t{0});

    // A reused room whose sprite is gone fails the build like a converted one.
    REQUIRE(fs::remove(scratch.asset("Rooms/Hall/background.png")).has_value());
    const BuildOutcome missing = build(scratch.assets, scratch.cache);
    REQUIRE(!missing.status.has_value());
    CHECK(missing.status.error().message.find("Rooms/Hall.room.json: layers[0].sprite") != std::string::npos);
}

// Two rooms whose compiled files would be the same file.
// Animation resources: an edit converts only that resource; an image it names directly is a
// dependency by its header size, so a resized image converts it again (here to the same bytes:
// every rectangle is explicit), and one too small for a rectangle fails the build.
SCHUIMM_TEST(CompiledAssets_AnimationResourceEdits)
{
    const Scratch scratch("compiled-animations");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const std::string fan = scratch.asset("Rooms/Courtyard/fan.anim.json");
    const std::string fanOutput = path::join(scratch.cache, "Output/Rooms/Courtyard/fan.animb");
    const std::vector<std::byte> before = fileBytes(fanOutput);

    edit(fan, R"("fps": 15)", R"("fps": 16)");
    const BuildOutcome faster = build(scratch.assets, scratch.cache);
    REQUIRE(faster.status.has_value());
    CHECK(faster.converted == std::set<std::string>({"Rooms/Courtyard/fan.anim.json"}));
    CHECK_EQ(faster.report.reused, demoResourceCount - 1);
    CHECK(fileBytes(fanOutput) != before);
    edit(fan, R"("fps": 16)", R"("fps": 15)");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    CHECK(fileBytes(fanOutput) == before);

    // A larger image: the dependency changed, the rectangles still fit.
    const std::string image = scratch.asset("Rooms/Courtyard/fan.png");
    REQUIRE(fs::writeFile(image, fileBytes(scratch.asset("Rooms/Courtyard/background.png"))).has_value());
    const BuildOutcome resized = build(scratch.assets, scratch.cache);
    REQUIRE(resized.status.has_value());
    CHECK(resized.converted == std::set<std::string>({"Rooms/Courtyard/fan.anim.json"}));
    CHECK(fileBytes(fanOutput) == before);

    // A smaller one: the JSON loader rejects the rectangle, and the last output stays.
    REQUIRE(fs::writeFile(image, fileBytes(scratch.asset("Actors/Puppet/puppet_face.png"))).has_value());
    const BuildOutcome tooSmall = build(scratch.assets, scratch.cache);
    REQUIRE(!tooSmall.status.has_value());
    CHECK(tooSmall.status.error().message.find("Rooms/Courtyard/fan.anim.json: clips.idle.frames[0].source") != std::string::npos);
    CHECK(fileBytes(fanOutput) == before);
}

SCHUIMM_TEST(CompiledAssets_RejectsGenericRoomName)
{
    const Scratch scratch("compiled-collision");
    writeText(scratch.asset("Rooms/Hall.json"), readText(scratch.asset("Rooms/Hall.room.json")));
    edit(scratch.asset("ActorDemo.game.json"), R"("Rooms/Hall.room.json",)", R"("Rooms/Hall.room.json", "Rooms/Hall.json",)");
    const BuildOutcome result = build(scratch.assets, scratch.cache);
    REQUIRE(!result.status.has_value());
    CHECK(result.status.error().message.find("must name a room resource (.room.json)") != std::string::npos);
}

// Compiled rooms and interfaces at run time: the same resources as the JSON, and a missing binary
// names the room and the expected file.
SCHUIMM_TEST(CompiledResources_RuntimeRoomsAndInterfaces)
{
    const Scratch scratch("compiled-runtime-rooms");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const AssetLocator sources = AssetLocator::create(scratch.assets).value();
    const AssetLocator compiled = AssetLocator::create(path::join(scratch.cache, "Output")).value();
    const room::ResourceSources fromBinary = room::compiledResourceSources(compiled);
    for (const char* name : {"Rooms/Courtyard.room.json", "Rooms/Hall.room.json", "Rooms/Garden.room.json",
                             "Rooms/Kitchen.room.json", "Rooms/Street.room.json"}) {
        const AssetPath room = AssetPath::parse(name).value();
        auto json = room::loadRoomResource(sources, room);
        auto binary = fromBinary.loadRoom(sources, room);
        REQUIRE(json.has_value());
        REQUIRE(binary.has_value());
        CHECK(*json == *binary);
    }
    const AssetPath menu = AssetPath::parse("Interface/MainMenu.interface.json").value();
    auto jsonMenu = room::loadInterfaceResource(sources, menu);
    auto binaryMenu = fromBinary.loadInterface(sources, menu);
    REQUIRE(jsonMenu.has_value());
    REQUIRE(binaryMenu.has_value());
    CHECK(*jsonMenu == *binaryMenu);

    REQUIRE(fs::remove(path::join(scratch.cache, "Output/Rooms/Garden.roomb")).has_value());
    auto missing = fromBinary.loadRoom(sources, AssetPath::parse("Rooms/Garden.room.json").value());
    REQUIRE(!missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);
    CHECK(missing.error().message.find("Rooms/Garden.room.json: compiled room 'Rooms/Garden.roomb' is missing") != std::string::npos);

    std::vector<std::byte> damaged = fileBytes(path::join(scratch.cache, "Output/Interface/MainMenu.interfaceb"));
    damaged.back() ^= std::byte{1};
    REQUIRE(fs::writeFile(path::join(scratch.cache, "Output/Interface/MainMenu.interfaceb"), damaged).has_value());
    auto corrupt = fromBinary.loadInterface(sources, menu);
    REQUIRE(!corrupt.has_value());
    CHECK(corrupt.error().message.find("Interface/MainMenu.interface.json: compiled interface: checksum mismatch") !=
          std::string::npos);
}

// The demo game in compiled mode, headless: a GameSession reads its rooms, interfaces and clips
// from the compiled root, enters every room with the same resources as the JSON, keeps the
// source fingerprints, and restores a save made in it in the JSON mode and the other way round.
SCHUIMM_TEST(CompiledResources_DemoSessionChangesRoomsAndRestoresSaves)
{
    const Scratch scratch("compiled-session");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const AssetLocator sources = AssetLocator::create(scratch.assets).value();
    {
        auto built = compileGame(sources, gamePath);
        REQUIRE(built.has_value() && (*built)->result.success);
        const auto program = script::writeBytecode((*built)->result.module);
        REQUIRE(program.has_value());
        REQUIRE(fs::createDirectories(scratch.asset("Scripts")).has_value());
        REQUIRE(fs::writeFile(scratch.asset("Scripts/ActorDemo.schb"), *program).has_value());
    }
    const AssetLocator compiled = AssetLocator::create(path::join(scratch.cache, "Output")).value();
    const std::string saves = path::join(scratch.root, "Saves");
    const double dt = 1.0 / 60.0;
    const Image blank = Image::create({640, 360}).value();

    struct Running {
        Logger logger{LogLevel::Off};
        script::ScriptHost host{logger};
        std::optional<AdventureNatives> natives;
        std::unique_ptr<GameSession> session;
    };
    const auto start = [&](const AssetLocator* compiledRoot) -> Result<std::unique_ptr<Running>> {
        auto running = std::make_unique<Running>();
        auto natives = AdventureNatives::bind(running->host.natives());
        REQUIRE(natives.has_value());
        running->natives.emplace(std::move(*natives));
        auto created = GameSession::create({.host = &running->host, .natives = &*running->natives, .assets = &sources,
                                            .compiledAssets = compiledRoot, .game = gamePath,
                                            .presentation = {.virtualResolution = {640, 360}}, .saveDirectory = saves});
        if (!created) return std::unexpected(created.error());
        running->session = std::move(*created);
        return running;
    };
    const auto frames = [&](Running& r, int count) {
        for (int i = 0; i < count; ++i) {
            r.session->update(dt);
            r.host.update(dt);
            r.session->runtime().context().completeCaptures(blank);
        }
    };
    const auto settle = [&](Running& r) {
        for (int i = 0; i < 600 && r.session->snapshotIneligibility(); ++i) frames(r, 1);
        REQUIRE(!r.session->snapshotIneligibility().has_value());
    };
    const auto roomId = [](Running& r) {
        const auto* active = r.session->runtime().activeRoom();
        return active != nullptr ? active->resource().id : std::string();
    };

    auto json = start(nullptr);
    REQUIRE(json.has_value());
    auto binary = start(&compiled);
    if (!binary) std::printf("    %s\n", binary.error().message.c_str());
    REQUIRE(binary.has_value());
    CHECK((*binary)->session->snapshotCompatibility() == (*json)->session->snapshotCompatibility());
    // The runtime manifest the build wrote is the manifest the JSON game computes.
    CHECK((*binary)->session->manifest() == (*json)->session->manifest());
    frames(**binary, 2);
    CHECK((*binary)->session->runtime().interfaceScene("verb_bar") != nullptr);

    for (const char* name : {"Rooms/Courtyard.room.json", "Rooms/Hall.room.json", "Rooms/Garden.room.json",
                             "Rooms/Kitchen.room.json", "Rooms/Street.room.json"}) {
        const AssetPath room = AssetPath::parse(name).value();
        auto entered = (*binary)->session->runtime().enterRoom(room);
        if (!entered) std::printf("    %s\n", entered.error().message.c_str());
        REQUIRE(entered.has_value());
        frames(**binary, 30);
        const auto* active = (*binary)->session->runtime().activeRoom();
        REQUIRE(active != nullptr);
        CHECK(active->resource() == room::loadRoomResource(sources, room).value());
    }

    // A save made in compiled mode loads in JSON mode, and one made in JSON mode in compiled mode.
    REQUIRE((*binary)->session->runtime().enterRoom(AssetPath::parse("Rooms/Hall.room.json").value()).has_value());
    settle(**binary);
    REQUIRE((*binary)->session->writeSave("from_compiled", "From compiled").has_value());
    REQUIRE((*json)->session->runtime().enterRoom(AssetPath::parse("Rooms/Garden.room.json").value()).has_value());
    settle(**json);
    REQUIRE((*json)->session->writeSave("from_json", "From JSON").has_value());

    auto loaded = (*json)->session->loadSave("from_compiled");
    if (!loaded) std::printf("    %s\n", loaded.error().message.c_str());
    REQUIRE(loaded.has_value());
    frames(**json, 2);
    CHECK_EQ(roomId(**json), std::string("hall"));
    loaded = (*binary)->session->loadSave("from_json");
    if (!loaded) std::printf("    %s\n", loaded.error().message.c_str());
    REQUIRE(loaded.has_value());
    frames(**binary, 2);
    CHECK_EQ(roomId(**binary), std::string("garden"));
    (*json)->host.stopAll();
    (*binary)->host.stopAll();
    json->reset();
    binary->reset();

    // The rooms' ids come from the runtime manifest, so the game starts without reading its
    // rooms; a missing compiled room fails when it is entered.
    REQUIRE(fs::remove(path::join(scratch.cache, "Output/Rooms/Street.roomb")).has_value());
    auto incomplete = start(&compiled);
    REQUIRE(incomplete.has_value());
    auto street = (*incomplete)->session->runtime().enterRoom(AssetPath::parse("Rooms/Street.room.json").value());
    REQUIRE(!street.has_value());
    CHECK(street.error().message.find("Rooms/Street.room.json: compiled room 'Rooms/Street.roomb' is missing") !=
          std::string::npos);
    (*incomplete)->host.stopAll();
    incomplete->reset();

    // Without its runtime manifest a compiled game does not start.
    REQUIRE(fs::remove(path::join(scratch.cache, "Output/ActorDemo.manifestb")).has_value());
    auto unlisted = start(&compiled);
    REQUIRE(!unlisted.has_value());
    CHECK(unlisted.error().message.find("ActorDemo.game.json: runtime manifest 'ActorDemo.manifestb' is missing") !=
          std::string::npos);
}

// Actors, items and the game definition: an edit converts only that resource; a reused actor
// resolves its references again, so an animation resource that loses a clip it names fails the
// build at the actor; a malformed actor reports its field and keeps the last output.
SCHUIMM_TEST(CompiledAssets_ActorItemAndGameEdits)
{
    const Scratch scratch("compiled-actors");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const std::string walker = scratch.asset("Actors/Walker/walker.actor.json");
    const std::string walkerOutput = path::join(scratch.cache, "Output/Actors/Walker/walker.actorb");
    const std::vector<std::byte> walkerBefore = fileBytes(walkerOutput);

    edit(walker, R"("default_scale": 2.0)", R"("default_scale": 1.5)");
    const BuildOutcome scaled = build(scratch.assets, scratch.cache);
    REQUIRE(scaled.status.has_value());
    CHECK(scaled.converted == std::set<std::string>({"Actors/Walker/walker.actor.json"}));
    CHECK_EQ(scaled.report.reused, demoResourceCount - 1);
    const std::vector<std::byte> walkerScaled = fileBytes(walkerOutput);
    CHECK(walkerScaled != walkerBefore);

    edit(scratch.asset("Items/Key.item.json"), R"("name": "Brass key")", R"("name": "Old brass key")");
    edit(scratch.asset("ActorDemo.game.json"), R"("speed": 16)", R"("speed": 18)");
    const BuildOutcome renamed = build(scratch.assets, scratch.cache);
    REQUIRE(renamed.status.has_value());
    CHECK(renamed.converted == std::set<std::string>({"Items/Key.item.json", "ActorDemo.game.json"}));
    auto key = decodeItemRecord(fileBytes(path::join(scratch.cache, "Output/Items/Key.itemb")), "Items/Key.item.json");
    REQUIRE(key.has_value());
    CHECK_EQ(key->name, std::string("Old brass key"));

    // The walker's animation resource renames a clip the (unchanged) actor names.
    const std::string animation = scratch.asset("Actors/Walker/walker.anim.json");
    edit(animation, R"("wave_south":)", R"("wave_s":)");
    const BuildOutcome lost = build(scratch.assets, scratch.cache);
    REQUIRE(!lost.status.has_value());
    std::printf("    %s\n", lost.status.error().message.c_str());
    CHECK(lost.status.error().message.find("Actors/Walker/walker.actor.json: animations.wave.south.clip") != std::string::npos);
    CHECK(fileBytes(walkerOutput) == walkerScaled);
    edit(animation, R"("wave_s":)", R"("wave_south":)");

    // A malformed actor: the JSON field, and the last output stays.
    edit(walker, R"("default_facing": "south")", R"("default_facing": "up")");
    const BuildOutcome broken = build(scratch.assets, scratch.cache);
    REQUIRE(!broken.status.has_value());
    CHECK(broken.status.error().message.find("Actors/Walker/walker.actor.json: default_facing: unknown facing 'up'") !=
          std::string::npos);
    CHECK(fileBytes(walkerOutput) == walkerScaled);
}

// Compiled actors, items and the game definition at run time: the same resources as the JSON, and
// a session cannot start without the compiled game.
SCHUIMM_TEST(CompiledResources_RuntimeActorsItemsAndGame)
{
    const Scratch scratch("compiled-runtime-actors");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const AssetLocator sources = AssetLocator::create(scratch.assets).value();
    const AssetLocator compiled = AssetLocator::create(path::join(scratch.cache, "Output")).value();
    const GameResourceSources fromBinary = compiledGameResourceSources(compiled);

    room::ActorLibrary jsonActors(sources);
    room::ActorLibrary binaryActors(sources, fromBinary);
    for (const char* name : {"Actors/Cook/cook.actor.json", "Actors/Lamp/lamp.actor.json", "Actors/Mover/mover.actor.json",
                             "Actors/Puppet/puppet.actor.json", "Actors/Strider/strider.actor.json",
                             "Actors/Strider/strider_plain.actor.json", "Actors/Walker/walker.actor.json"}) {
        const AssetPath actor = AssetPath::parse(name).value();
        auto json = jsonActors.load(actor);
        auto binary = binaryActors.load(actor);
        if (!binary) std::printf("    %s\n", binary.error().message.c_str());
        REQUIRE(json.has_value());
        REQUIRE(binary.has_value());
        CHECK(room::encodeActorRecord(**json) == room::encodeActorRecord(**binary));
        for (const auto& [animation, unused] : (*json)->animations) {
            for (const room::Facing facing : room::allFacings) {
                CHECK((*json)->resolve(animation, facing).has_value() == (*binary)->resolve(animation, facing).has_value());
            }
        }
    }
    // Everything the compiled actors resolved came from the compiled root.
    CHECK_EQ(binaryActors.imageCount(), std::size_t{0});

    auto jsonGame = loadGameResource(sources, gamePath);
    auto binaryGame = loadGameResource(sources, gamePath, nullptr, fromBinary, fromBinary.game);
    REQUIRE(jsonGame.has_value());
    REQUIRE(binaryGame.has_value());
    CHECK(encodeGameRecord(*jsonGame) == encodeGameRecord(*binaryGame));
    REQUIRE(binaryGame->cursors[2].resolved.isValid());
    CHECK(binaryGame->cursors[2].resolved.clip().name == jsonGame->cursors[2].resolved.clip().name);

    auto jsonItems = loadGameItems(sources, jsonGame->items);
    auto binaryItems = loadGameItems(sources, binaryGame->items, fromBinary, fromBinary.items);
    REQUIRE(jsonItems.has_value());
    REQUIRE(binaryItems.has_value());
    REQUIRE(jsonItems->size() == binaryItems->size());
    for (std::size_t i = 0; i < jsonItems->size(); ++i) {
        const ItemResource& a = *(*jsonItems)[i];
        const ItemResource& b = *(*binaryItems)[i];
        CHECK(a.id == b.id);
        CHECK(a.name == b.name);
        CHECK(a.sprite == b.sprite);
        CHECK(a.hotspot == b.hotspot);
        CHECK(a.size == b.size);
        CHECK(a.script == b.script);
        CHECK((a.animations != nullptr) == (b.animations != nullptr));
    }

    REQUIRE(fs::remove(path::join(scratch.cache, "Output/ActorDemo.gameb")).has_value());
    auto missing = loadGameResource(sources, gamePath, nullptr, fromBinary, fromBinary.game);
    REQUIRE(!missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);
    CHECK(missing.error().message.find("ActorDemo.game.json: compiled game 'ActorDemo.gameb' is missing") != std::string::npos);
}

SCHUIMM_TEST(CompiledAssets_RejectsARelativeDirectory)
{
    const auto opened = CompiledAssetCache::open("Build/cache");
    REQUIRE(!opened.has_value());
    CHECK(opened.error().code == ErrorCode::InvalidArgument);
}

// The runtime manifest: the build writes it from the compiled resources and the program it
// compiled, the same as the JSON game's manifest and byte-identical on a repeat build; a failed
// build keeps it. A compiled game starts and changes rooms without any authored resource, and
// refuses a program the manifest was not made from.
SCHUIMM_TEST(CompiledResources_RuntimeManifest)
{
    const Scratch scratch("compiled-manifest");
    const AssetLocator sources = AssetLocator::create(scratch.assets).value();
    const std::string manifestFile = path::join(scratch.cache, "Output/ActorDemo.manifestb");
    auto opened = CompiledAssetCache::open(scratch.cache);
    REQUIRE(opened.has_value());
    auto built = compileGame(sources, gamePath, true, &*opened);
    REQUIRE(built.has_value() && (*built)->result.success);
    REQUIRE((*built)->manifest.has_value());
    REQUIRE(opened->commit().has_value());
    const GameManifest& manifest = *(*built)->manifest;
    const auto program = script::writeBytecode((*built)->result.module);
    REQUIRE(program.has_value());
    REQUIRE(fs::createDirectories(scratch.asset("Scripts")).has_value());
    REQUIRE(fs::writeFile(scratch.asset("Scripts/ActorDemo.schb"), *program).has_value());

    const auto written = fs::readFile(manifestFile);
    REQUIRE(written.has_value());
    auto decoded = decodeRuntimeManifest(*written, gamePath.view());
    REQUIRE(decoded.has_value());
    CHECK(*decoded == manifest);
    auto fromJson = buildGameManifest(sources, gamePath);
    REQUIRE(fromJson.has_value());
    CHECK(*fromJson == manifest);
    CHECK(manifest.fingerprints.program == programFingerprint(*program));
    // Its rooms in the game definition's order, with their ids; every entry has its kind.
    const GameResource game = loadGameResource(sources, gamePath).value();
    REQUIRE(manifest.rooms.size() == game.rooms.size());
    for (std::size_t i = 0; i < game.rooms.size(); ++i) {
        CHECK(manifest.rooms[i].path == game.rooms[i]);
        CHECK(manifest.rooms[i].id == room::loadRoomResource(sources, game.rooms[i]).value().id);
    }
    const auto kindOf = [&](std::string_view path) {
        for (const ManifestEntry& entry : manifest.entries) {
            if (entry.path.view() == path) return std::optional(entry.kind);
        }
        return std::optional<ManifestKind>();
    };
    CHECK(kindOf("ActorDemo.game.json") == ManifestKind::Game);
    CHECK(kindOf("Scripts/ActorDemo.schb") == ManifestKind::Program);
    CHECK(kindOf("Rooms/Hall.room.json") == ManifestKind::Room);
    CHECK(kindOf("Interface/MainMenu.interface.json") == ManifestKind::Interface);
    CHECK(kindOf("Actors/Walker/walker.actor.json") == ManifestKind::Actor);
    CHECK(kindOf("Actors/Walker/walker.sprites.json") == ManifestKind::SpriteSheet);
    CHECK(kindOf("Actors/Puppet/puppet.rig.json") == ManifestKind::Rig);
    CHECK(kindOf("Actors/Puppet/wave.clip.json") == ManifestKind::Clip);
    for (const ManifestEntry& entry : manifest.entries) {
        const std::string_view path = entry.path.view();
        if (path.ends_with(".anim.json")) CHECK(entry.kind == ManifestKind::Animation);
        if (path.ends_with(".item.json")) CHECK(entry.kind == ManifestKind::Item);
        if (path.ends_with(".png")) CHECK(entry.kind == ManifestKind::Image);
        if (path.ends_with(".ttf") || path.ends_with(".otf")) CHECK(entry.kind == ManifestKind::Font);
        if (path.ends_with(".ogg") || path.ends_with(".wav")) CHECK(entry.kind == ManifestKind::Audio);
    }

    // A repeat build writes the same bytes; a failed one leaves them.
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    CHECK(fs::readFile(manifestFile).value() == *written);
    const std::string hall = scratch.asset("Rooms/Hall.room.json");
    const std::string hallText = readText(hall);
    edit(hall, "\"id\"", "\"id\": 5, \"unused\"");
    CHECK(!build(scratch.assets, scratch.cache).status.has_value());
    CHECK(fs::readFile(manifestFile).value() == *written);
    writeText(hall, hallText);

    // Only the program, the media and the compiled output: no authored resource is read.
    const auto removeJson = [](const auto& self, const std::string& directory) -> void {
        const auto entries = fs::listDirectory(directory);
        REQUIRE(entries.has_value());
        for (const fs::DirectoryEntry& entry : *entries) {
            const std::string file = path::join(directory, entry.name);
            if (entry.type == fs::FileType::Directory) self(self, file);
            else if (entry.name.ends_with(".json")) REQUIRE(fs::remove(file).has_value());
        }
    };
    removeJson(removeJson, scratch.assets);
    const AssetLocator compiled = AssetLocator::create(path::join(scratch.cache, "Output")).value();
    const auto start = [&](const AssetLocator* compiledRoot) {
        return startHeadless(&sources, compiledRoot, path::join(scratch.root, "Saves"));
    };
    CHECK(!start(nullptr).has_value());
    {
        auto running = start(&compiled);
        if (!running) std::printf("    %s\n", running.error().message.c_str());
        REQUIRE(running.has_value());
        CHECK((*running)->session->manifest() == manifest);
        for (const ManifestRoom& room : manifest.rooms) {
            auto entered = (*running)->session->runtime().enterRoom(room.path);
            if (!entered) std::printf("    %s\n", entered.error().message.c_str());
            CHECK(entered.has_value());
            CHECK((*running)->session->runtime().activeRoom()->resource().id == room.id);
        }
        (*running)->host.stopAll();
    }

    // A program the manifest was not made from (here: unoptimised) is refused.
    const AssetLocator authored = AssetLocator::create(SCHUIMM_ACTOR_DEMO_ASSET_DIR).value();
    auto unoptimised = compileGame(authored, gamePath, false);
    REQUIRE(unoptimised.has_value() && (*unoptimised)->result.success);
    const auto other = script::writeBytecode((*unoptimised)->result.module);
    REQUIRE(other.has_value() && *other != *program);
    REQUIRE(fs::writeFile(path::join(scratch.cache, "Output/Scripts/ActorDemo.schb"), *other).has_value());
    auto stale = start(&compiled);
    REQUIRE(!stale.has_value());
    CHECK(stale.error().message.find("is not the one the game's manifest was made from") != std::string::npos);
}

// Staging: the build publishes the program and every media file with the compiled resources, so
// the output is a complete game. A repeat build changes nothing; a changed or missing file is
// published again (alone); a compiled session runs, saves and loads with the authored asset root
// gone.
SCHUIMM_TEST(CompiledAssets_StagedProgramAndMedia)
{
    const Scratch scratch("compiled-staging");
    const AssetLocator sources = AssetLocator::create(scratch.assets).value();
    const std::string output = path::join(scratch.cache, "Output");
    auto opened = CompiledAssetCache::open(scratch.cache);
    REQUIRE(opened.has_value());
    auto built = compileGame(sources, gamePath, true, &*opened);
    REQUIRE(built.has_value() && (*built)->result.success && (*built)->manifest.has_value());
    REQUIRE(opened->commit().has_value());
    const GameManifest manifest = *(*built)->manifest;
    const auto program = script::writeBytecode((*built)->result.module);
    REQUIRE(program.has_value());

    std::size_t staged = 0;
    for (const ManifestEntry& entry : manifest.entries) {
        const auto bytes = fs::readFile(path::join(output, entry.path.view()));
        if (entry.role() == ManifestRole::Resource) {
            CHECK(!bytes.has_value()); // Resources are compiled, not copied.
            continue;
        }
        ++staged;
        REQUIRE(bytes.has_value());
        CHECK(Sha256::of(*bytes) == entry.digest);
        if (entry.role() == ManifestRole::Media) CHECK(*bytes == fileBytes(scratch.asset(entry.path.view())));
    }
    CHECK(fs::readFile(path::join(output, "Scripts/ActorDemo.schb")).value() == *program);
    CHECK_EQ(staged + demoResourceCount, manifest.entries.size()); // Every file but the compiled resources.
    // The first build publishes everything: the objects, the staged files and the manifest.
    CHECK(opened->report().published);
    CHECK_EQ(opened->report().outputFiles, demoResourceCount + staged + 1);
    CHECK_EQ(opened->report().changedFiles.size(), demoResourceCount + staged + 1);
    CHECK(opened->report().removedFiles.empty());

    // A repeat build leaves the output alone.
    const auto repeat = build(scratch.assets, scratch.cache);
    REQUIRE(repeat.status.has_value());
    CHECK(!repeat.report.published);
    CHECK(repeat.report.changedFiles.empty());
    CHECK_EQ(repeat.report.outputFiles, demoResourceCount + staged + 1);

    // A changed sound and a deleted image of the output are published again, alone.
    const std::string sound = "Audio/Effects/chime.wav";
    REQUIRE(fs::fileInfo(scratch.asset(sound)).has_value());
    std::vector<std::byte> changed = fileBytes(scratch.asset(sound));
    changed[changed.size() - 1] ^= std::byte{1}; // The last sample.
    REQUIRE(fs::writeFile(scratch.asset(sound), changed).has_value());
    REQUIRE(fs::remove(path::join(output, "Rooms/Hall/background.png")).has_value());
    const auto edited = build(scratch.assets, scratch.cache);
    REQUIRE(edited.status.has_value());
    CHECK(edited.report.published);
    // The manifest records the sound's new digest.
    CHECK(edited.report.changedFiles ==
          std::vector<std::string>({"ActorDemo.manifestb", sound, "Rooms/Hall/background.png"}));
    CHECK(edited.report.removedFiles.empty());
    CHECK_EQ(edited.report.converted, std::size_t{0});
    CHECK(fs::readFile(path::join(output, sound)).value() == changed);
    CHECK(fs::fileInfo(path::join(output, "Rooms/Hall/background.png")).has_value());

    // The compiled output alone: no asset root at all.
    const auto removeTree = [](const auto& self, const std::string& directory) -> void {
        const auto entries = fs::listDirectory(directory);
        REQUIRE(entries.has_value());
        for (const fs::DirectoryEntry& entry : *entries) {
            const std::string file = path::join(directory, entry.name);
            if (entry.type == fs::FileType::Directory) self(self, file);
            else REQUIRE(fs::remove(file).has_value());
        }
        REQUIRE(fs::remove(directory).has_value());
    };
    removeTree(removeTree, scratch.assets);
    REQUIRE(!fs::fileInfo(scratch.assets).has_value());
    const AssetLocator compiled = AssetLocator::create(output).value();
    const std::string saves = path::join(scratch.root, "Saves");
    auto running = startHeadless(nullptr, &compiled, saves);
    if (!running) std::printf("    %s\n", running.error().message.c_str());
    REQUIRE(running.has_value());
    GameSession& session = *(*running)->session;
    for (const ManifestRoom& room : manifest.rooms) {
        auto entered = session.runtime().enterRoom(room.path);
        if (!entered) std::printf("    %s\n", entered.error().message.c_str());
        CHECK(entered.has_value());
    }
    REQUIRE(session.runtime().enterRoom(AssetPath::parse("Rooms/Garden.room.json").value()).has_value());
    const Image blank = Image::create({640, 360}).value();
    for (int i = 0; i < 600 && session.snapshotIneligibility(); ++i) {
        session.update(1.0 / 60.0);
        (*running)->host.update(1.0 / 60.0);
        session.runtime().context().completeCaptures(blank);
    }
    REQUIRE(!session.snapshotIneligibility().has_value());
    REQUIRE(session.writeSave("staged", "Staged").has_value());
    REQUIRE(session.runtime().enterRoom(AssetPath::parse("Rooms/Hall.room.json").value()).has_value());
    auto loaded = session.loadSave("staged");
    if (!loaded) std::printf("    %s\n", loaded.error().message.c_str());
    REQUIRE(loaded.has_value());
    session.update(1.0 / 60.0);
    (*running)->host.update(1.0 / 60.0);
    CHECK_EQ(session.runtime().activeRoom()->resource().id, std::string("garden"));
}

namespace {

// Every file below `root` with its bytes, by its '/'-separated path relative to `root`.
std::map<std::string, std::vector<std::byte>> treeContents(const std::string& root, const std::string& prefix = {})
{
    std::map<std::string, std::vector<std::byte>> files;
    const auto entries = fs::listDirectory(prefix.empty() ? root : path::join(root, prefix));
    REQUIRE(entries.has_value());
    for (const fs::DirectoryEntry& entry : *entries) {
        const std::string relative = prefix.empty() ? entry.name : concat(prefix, "/", entry.name);
        if (entry.type == fs::FileType::Directory) {
            files.merge(treeContents(root, relative));
        } else {
            files.emplace(relative, fileBytes(path::join(root, relative)));
        }
    }
    return files;
}

} // namespace

// Publishing: the output holds exactly the game. A resource and an image the game stops using
// leave the next output (their objects stay in the cache), a file put into the output by hand
// goes, and a failed build (a conversion or a script) publishes nothing, so the last output is
// still the whole game and still plays.
SCHUIMM_TEST(CompiledAssets_PublishRemovesOrphansAndKeepsTheLastGoodOutput)
{
    const Scratch scratch("compiled-publish");
    const std::string output = path::join(scratch.cache, "Output");
    const std::string gameFile = scratch.asset("ActorDemo.game.json");
    const std::string game = readText(gameFile);
    // Two spare cursors: an image and an animation resource only they use.
    writeText(scratch.asset("Interface/spare.anim.json"), readText(scratch.asset("Interface/busy.anim.json")));
    REQUIRE(fs::writeFile(scratch.asset("Interface/spare-cursor.png"), fileBytes(scratch.asset("Interface/cursor-default.png")))
                .has_value());
    edit(gameFile, R"({ "id": "busy", )",
         R"({ "id": "spare_image", "image": "Interface/spare-cursor.png", "hotspot": [1, 1] },
    { "id": "spare_animation", "animation": "Interface/spare.anim.json", "clip": "spin" },
    { "id": "busy", )");
    const auto first = build(scratch.assets, scratch.cache);
    REQUIRE(first.status.has_value());
    CHECK(first.report.published);
    CHECK(fs::fileInfo(path::join(output, "Interface/spare-cursor.png")).has_value());
    CHECK(fs::fileInfo(path::join(output, "Interface/spare.animb")).has_value());
    writeText(path::join(output, "notes.txt"), "not part of the game");

    // The game stops using them: they and the stray file leave the output.
    writeText(gameFile, game);
    const auto second = build(scratch.assets, scratch.cache);
    REQUIRE(second.status.has_value());
    CHECK(second.report.published);
    CHECK(second.report.removedFiles ==
          std::vector<std::string>({"Interface/spare-cursor.png", "Interface/spare.animb", "notes.txt"}));
    CHECK(second.report.changedFiles == std::vector<std::string>({"ActorDemo.gameb", "ActorDemo.manifestb"}));
    CHECK(!fs::fileInfo(path::join(output, "Interface/spare-cursor.png")).has_value());
    CHECK(!fs::fileInfo(path::join(output, "Interface/spare.animb")).has_value());
    CHECK(!fs::fileInfo(path::join(output, "notes.txt")).has_value());
    CHECK(fs::fileInfo(path::join(scratch.cache, "Objects/Interface/spare.animb")).has_value()); // Still cached.
    CHECK(!fs::fileInfo(concat(output, ".next")).has_value());
    CHECK(!fs::fileInfo(concat(output, ".old")).has_value());
    // Exactly the manifest's files: objects, program, media and the manifest.
    const auto published = treeContents(output);
    const GameManifest manifest = readRuntimeManifest(AssetLocator::create(output).value(), gamePath).value();
    CHECK_EQ(published.size(), manifest.entries.size() + 1);
    CHECK_EQ(second.report.outputFiles, published.size());

    // A conversion that fails and a script that does not compile publish nothing.
    const std::string hall = scratch.asset("Rooms/Hall.room.json");
    const std::string hallText = readText(hall);
    edit(hall, "\"id\"", "\"id\": 5, \"unused\"");
    const auto badRoom = build(scratch.assets, scratch.cache);
    REQUIRE(!badRoom.status.has_value());
    CHECK(!badRoom.report.published);
    CHECK(treeContents(output) == published);
    writeText(hall, hallText);
    const std::string global = scratch.asset("Scripts/Global.sch");
    const std::string globalText = readText(global);
    writeText(global, globalText + "\nfunc broken( {\n");
    const auto badScript = build(scratch.assets, scratch.cache);
    REQUIRE(!badScript.status.has_value());
    CHECK(!badScript.report.published);
    CHECK(treeContents(output) == published);

    // The last good output still plays: it starts and enters every room.
    const AssetLocator compiled = AssetLocator::create(output).value();
    auto running = startHeadless(nullptr, &compiled, path::join(scratch.root, "Saves"));
    if (!running) std::printf("    %s\n", running.error().message.c_str());
    REQUIRE(running.has_value());
    for (const ManifestRoom& room : manifest.rooms) CHECK((*running)->session->runtime().enterRoom(room.path).has_value());
}

// An interrupted publish: opening the cache finishes or undoes it. With DIR/Output gone between
// the two renames, DIR/Output.old is moved back; leftover Output.next and Output.old are removed.
SCHUIMM_TEST(CompiledAssets_OpenRecoversAnInterruptedPublish)
{
    const Scratch scratch("compiled-recover");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const std::string output = path::join(scratch.cache, "Output");
    const auto published = treeContents(output);

    // Crashed after Output -> Output.old, with a half-written Output.next.
    REQUIRE(fs::rename(output, concat(output, ".old")).has_value());
    REQUIRE(fs::createDirectories(path::join(concat(output, ".next"), "Rooms")).has_value());
    writeText(path::join(concat(output, ".next"), "Rooms/Hall.roomb"), "partial");
    REQUIRE(CompiledAssetCache::open(scratch.cache).has_value());
    CHECK(treeContents(output) == published);
    CHECK(!fs::fileInfo(concat(output, ".old")).has_value());
    CHECK(!fs::fileInfo(concat(output, ".next")).has_value());

    // Crashed after the swap, before Output.old was removed: the new output stays.
    REQUIRE(fs::createDirectories(concat(output, ".old")).has_value());
    writeText(path::join(concat(output, ".old"), "stale.txt"), "old");
    REQUIRE(CompiledAssetCache::open(scratch.cache).has_value());
    CHECK(treeContents(output) == published);
    CHECK(!fs::fileInfo(concat(output, ".old")).has_value());

    // And a build after that is up to date.
    const auto repeat = build(scratch.assets, scratch.cache);
    REQUIRE(repeat.status.has_value());
    CHECK(!repeat.report.published);
}

// Two files at one output path (an image named like the runtime manifest, a media file at a
// resource's compiled path) or differing in letter case only fail the build with the path and
// both inputs, before anything is written: the last output stays as it was.
SCHUIMM_TEST(CompiledAssets_PublishRejectsCollidingPaths)
{
    const Scratch scratch("compiled-collisions");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const std::string output = path::join(scratch.cache, "Output");
    const auto published = treeContents(output);
    const std::string gameFile = scratch.asset("ActorDemo.game.json");
    const std::string game = readText(gameFile);
    const auto cursor = fileBytes(scratch.asset("Interface/cursor-default.png"));
    const auto collide = [&](const std::string& image, std::string_view expected) {
        // On a case-insensitive file system (macOS, Windows) a case variant is the file itself.
        const bool existed = fs::fileInfo(scratch.asset(image)).has_value();
        if (!existed) REQUIRE(fs::writeFile(scratch.asset(image), cursor).has_value());
        writeText(gameFile, game);
        edit(gameFile, R"({ "id": "busy", )",
             concat(R"({ "id": "clash", "image": ")", image, R"(", "hotspot": [1, 1] },
    { "id": "busy", )"));
        const auto clash = build(scratch.assets, scratch.cache);
        REQUIRE(!clash.status.has_value());
        std::printf("    %s\n", clash.status.error().message.c_str());
        CHECK(clash.status.error().message.find(expected) != std::string::npos);
        CHECK(!clash.report.published);
        CHECK(treeContents(output) == published);
        CHECK(!fs::fileInfo(concat(output, ".next")).has_value());
        if (!existed) REQUIRE(fs::remove(scratch.asset(image)).has_value());
    };
    collide("ActorDemo.manifestb",
            "ActorDemo.manifestb: the runtime manifest of ActorDemo.game.json and the image ActorDemo.manifestb would both be "
            "published there");
    collide("Rooms/Hall.roomb", "Rooms/Hall.roomb: the compiled room Rooms/Hall.room.json and the image Rooms/Hall.roomb would "
                                "both be published there");
    collide("Interface/Cursor-Default.png", "differ only in letter case");
    writeText(gameFile, game);
    const auto fixed = build(scratch.assets, scratch.cache);
    REQUIRE(fixed.status.has_value());
    CHECK(!fixed.report.published); // Back to the published game.
}

// A build whose caller fails after it (schuimmc writing -o, say) and abandons it publishes
// nothing: the last output is unchanged and still plays.
SCHUIMM_TEST(CompiledAssets_UncommittedBuildLeavesTheLastOutputPlayable)
{
    const Scratch scratch("compiled-uncommitted");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const std::string output = path::join(scratch.cache, "Output");
    const auto published = treeContents(output);
    edit(scratch.asset("Rooms/Courtyard.room.json"), "\"position\": [560, 322]", "\"position\": [561, 322]");
    {
        auto opened = CompiledAssetCache::open(scratch.cache);
        REQUIRE(opened.has_value());
        auto built = compileGame(AssetLocator::create(scratch.assets).value(), gamePath, true, &*opened);
        REQUIRE(built.has_value() && (*built)->result.success);
        CHECK(opened->pending()); // Prepared...
        CHECK(fs::fileInfo(concat(output, ".next")).has_value());
        opened->abandon(); // ...and dropped.
        CHECK(!opened->report().published);
    }
    CHECK(!fs::fileInfo(concat(output, ".next")).has_value());
    CHECK(treeContents(output) == published);
    const AssetLocator compiled = AssetLocator::create(output).value();
    const GameManifest manifest = readRuntimeManifest(compiled, gamePath).value();
    auto running = startHeadless(nullptr, &compiled, path::join(scratch.root, "Saves"));
    REQUIRE(running.has_value());
    for (const ManifestRoom& room : manifest.rooms) CHECK((*running)->session->runtime().enterRoom(room.path).has_value());
    // Never committed, the change is published by the next build.
    const auto next = build(scratch.assets, scratch.cache);
    REQUIRE(next.status.has_value());
    CHECK(next.report.published);
    CHECK(next.report.changedFiles == std::vector<std::string>({"ActorDemo.manifestb", "Rooms/Courtyard.roomb"}));
}

#ifndef _WIN32
// The cache's folders are its own: a link at DIR/Output.next, DIR/Output.old or DIR/Output is
// never followed. Recovery removes the link (what it points to keeps its files), a linked
// DIR/Output.old is not restored as the output, and a linked DIR/Output is refused.
SCHUIMM_TEST(CompiledAssets_RecoveryNeverFollowsLinks)
{
    const Scratch scratch("compiled-links");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const std::string output = path::join(scratch.cache, "Output");
    const std::string elsewhere = path::join(scratch.root, "Elsewhere");
    REQUIRE(fs::createDirectories(path::join(elsewhere, "Rooms")).has_value());
    writeText(path::join(elsewhere, "marker.txt"), "keep");
    writeText(path::join(elsewhere, "Rooms/marker.txt"), "keep");
    const auto kept = treeContents(elsewhere);
    const auto link = [&](const std::string& at) { REQUIRE(::symlink(elsewhere.c_str(), at.c_str()) == 0); };

    // Leftover links beside a real output: removed as links.
    link(concat(output, ".next"));
    link(concat(output, ".old"));
    REQUIRE(CompiledAssetCache::open(scratch.cache).has_value());
    CHECK(!fs::linkInfo(concat(output, ".next")).has_value());
    CHECK(!fs::linkInfo(concat(output, ".old")).has_value());
    CHECK(treeContents(elsewhere) == kept);
    CHECK(fs::linkInfo(output).value().type == fs::FileType::Directory);

    // DIR/Output missing and DIR/Output.old a link: not restored, removed; the next build
    // publishes a real directory.
    const auto published = treeContents(output);
    const auto removeTree = [](const auto& self, const std::string& directory) -> void {
        const std::vector<fs::DirectoryEntry> entries = fs::listDirectory(directory).value();
        for (const fs::DirectoryEntry& entry : entries) {
            const std::string file = path::join(directory, entry.name);
            if (entry.type == fs::FileType::Directory) {
                self(self, file);
            } else {
                REQUIRE(fs::remove(file).has_value());
            }
        }
        REQUIRE(fs::remove(directory).has_value());
    };
    removeTree(removeTree, output);
    link(concat(output, ".old"));
    REQUIRE(CompiledAssetCache::open(scratch.cache).has_value());
    CHECK(!fs::linkInfo(output).has_value());
    CHECK(!fs::linkInfo(concat(output, ".old")).has_value());
    CHECK(treeContents(elsewhere) == kept);
    const auto rebuilt = build(scratch.assets, scratch.cache);
    REQUIRE(rebuilt.status.has_value());
    CHECK(rebuilt.report.published);
    CHECK(fs::linkInfo(output).value().type == fs::FileType::Directory);
    CHECK(treeContents(output) == published);

    // DIR/Output itself a link: publishing refuses it and touches nothing.
    REQUIRE(fs::rename(output, path::join(scratch.root, "Real")).has_value());
    link(output);
    edit(scratch.asset("Rooms/Courtyard.room.json"), "\"position\": [560, 322]", "\"position\": [561, 322]");
    const auto refused = build(scratch.assets, scratch.cache);
    REQUIRE(!refused.status.has_value());
    CHECK(refused.status.error().message.find("is a link") != std::string::npos);
    CHECK(fs::linkInfo(output).value().type == fs::FileType::Link);
    CHECK(treeContents(elsewhere) == kept);
}
#endif

// The build resolves every scene animation mapping as the runtime does on entering the room: a
// clip that is not in the animation resource fails the build at the room, object or layer and
// mapping; in a cold build, in a warm one where only the animation resource changed (the room is
// reused), and without compiled assets.
SCHUIMM_TEST(CompiledAssets_SceneAnimationMappingsAreResolved)
{
    const Scratch scratch("compiled-scene-animations");
    const std::string room = scratch.asset("Rooms/Courtyard.room.json");
    const std::string fan = scratch.asset("Rooms/Courtyard/fan.anim.json");
    const std::string roomText = readText(room);
    const std::string fanText = readText(fan);
    const auto jsonBuild = [&]() -> Status {
        auto built = compileGame(AssetLocator::create(scratch.assets).value(), gamePath);
        if (!built) return std::unexpected(built.error());
        return {};
    };
    const auto expectFailure = [](const Status& status, std::string_view expected) {
        REQUIRE(!status.has_value());
        std::printf("    %s\n", status.error().message.c_str());
        CHECK(status.error().message.find(expected) != std::string::npos);
    };

    // Cold: the room names a clip the resource lacks.
    edit(room, R"("spinning": { "resource": "main", "clip": "spinning" })", R"("spinning": { "resource": "main", "clip": "nope" })");
    const std::string missing =
        "Rooms/Courtyard.room.json: objects[8] ('fan'): animations.spinning.clip: no clip 'nope' in 'Rooms/Courtyard/fan.anim.json'";
    expectFailure(build(scratch.assets, scratch.cache).status, missing);
    expectFailure(jsonBuild(), missing);
    writeText(room, roomText);
    const auto good = build(scratch.assets, scratch.cache);
    REQUIRE(good.status.has_value());

    // Warm: the animation resource renames the clip; the room is reused and still fails.
    edit(fan, R"("spinning": {)", R"("spun": {)");
    const auto renamed = build(scratch.assets, scratch.cache);
    expectFailure(renamed.status,
                  "Rooms/Courtyard.room.json: objects[8] ('fan'): animations.spinning.clip: no clip 'spinning' in "
                  "'Rooms/Courtyard/fan.anim.json'");
    CHECK(!renamed.converted.contains("Rooms/Courtyard.room.json"));
    CHECK(renamed.converted.contains("Rooms/Courtyard/fan.anim.json"));
    writeText(fan, fanText);

    // A layer: the same check, named by the layer.
    edit(room, R"({ "id": "crate_front", "sprite": "Rooms/Courtyard/crate.png", "position": [300, 490], "pivot": [20, 36] })",
         R"({ "id": "crate_front", "position": [300, 490],
      "animation_resources": { "main": "Rooms/Courtyard/fan.anim.json" },
      "animations": { "idle": { "resource": "main", "clip": "resting" } }, "default_animation": "idle" })");
    const std::string layer =
        "Rooms/Courtyard.room.json: layers[5] ('crate_front'): animations.idle.clip: no clip 'resting' in "
        "'Rooms/Courtyard/fan.anim.json'";
    expectFailure(build(scratch.assets, scratch.cache).status, layer);
    expectFailure(jsonBuild(), layer);
    writeText(room, roomText);
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
}

// The authored and compiled formats share their collection limits: at the limit, a resource
// builds with and without compiled assets (and round-trips); one over, both refuse it in the
// JSON loader, naming the field. For an animated object's animations and an actor's.
SCHUIMM_TEST(CompiledAssets_AnimationMapLimitsAreShared)
{
    const Scratch scratch("compiled-limits");
    const auto jsonBuild = [&]() -> Status {
        auto built = compileGame(AssetLocator::create(scratch.assets).value(), gamePath);
        if (!built) return std::unexpected(built.error());
        return {};
    };
    const auto entries = [](std::size_t count, std::string_view value) {
        std::string out;
        for (std::size_t i = 0; i < count; ++i) out += concat(i == 0 ? "" : ", ", "\"a", i, "\": ", value);
        return out;
    };

    // An animated object with `count` animations (the courtyard's objects[8]).
    const std::string room = scratch.asset("Rooms/Courtyard.room.json");
    const std::string roomText = readText(room);
    const auto withObject = [&](std::size_t count) {
        writeText(room, roomText);
        edit(room, R"({ "id": "fan", )",
             concat(R"({ "id": "many", "position": [10, 10], "interactive": false,
      "animation_resources": { "main": "Rooms/Courtyard/fan.anim.json" },
      "animations": { )",
                    entries(count, R"({ "resource": "main", "clip": "idle" })"), R"( }, "default_animation": "a0" },
    { "id": "fan", )"));
    };
    withObject(room::maxAnimationEntries);
    CHECK(build(scratch.assets, scratch.cache).status.has_value()); // Converted, round-tripped.
    CHECK(jsonBuild().has_value());
    withObject(room::maxAnimationEntries + 1);
    const std::string objectError = concat("Rooms/Courtyard.room.json: objects[8].animations: at most ", room::maxAnimationEntries,
                                           " animations are supported, found ", room::maxAnimationEntries + 1);
    for (const Status& status : {build(scratch.assets, scratch.cache).status, jsonBuild()}) {
        REQUIRE(!status.has_value());
        std::printf("    %s\n", status.error().message.c_str());
        CHECK(status.error().message.find(objectError) != std::string::npos);
    }
    writeText(room, roomText);

    // An actor with `count` animations (the walker has idle and wave).
    const std::string actor = scratch.asset("Actors/Walker/walker.actor.json");
    const std::string actorText = readText(actor);
    const auto withActor = [&](std::size_t count) {
        writeText(actor, actorText);
        edit(actor, R"("animations": {)",
             concat(R"("animations": { )", entries(count - 2, R"({ "any": { "resource": "main", "clip": "idle_south" } })"), ","));
    };
    withActor(room::maxActorEntries);
    CHECK(build(scratch.assets, scratch.cache).status.has_value());
    CHECK(jsonBuild().has_value());
    withActor(room::maxActorEntries + 1);
    const std::string actorError = concat("Actors/Walker/walker.actor.json: animations: at most ", room::maxActorEntries,
                                          " animations are supported, found ", room::maxActorEntries + 1);
    for (const Status& status : {build(scratch.assets, scratch.cache).status, jsonBuild()}) {
        REQUIRE(!status.has_value());
        std::printf("    %s\n", status.error().message.c_str());
        CHECK(status.error().message.find(actorError) != std::string::npos);
    }
    writeText(actor, actorText);
    CHECK(build(scratch.assets, scratch.cache).status.has_value());
}

// The game archive holds exactly the published output, byte for byte, and follows it: a repeat
// build leaves it alone, a one-clip edit converts one clip and rewrites it with that clip and
// the manifest changed, and a failed or abandoned build leaves it as it was.
SCHUIMM_TEST(CompiledAssets_ArchiveHoldsThePublishedGame)
{
    const Scratch scratch("compiled-archive");
    const std::string archive = path::join(scratch.root, "ActorDemo.schuimm");
    const std::string output = path::join(scratch.cache, "Output");
    const auto entriesOf = [&]() {
        std::map<std::string, std::vector<std::byte>> entries;
        const AssetLocator mounted = AssetLocator::openArchive(archive).value();
        const auto index = treeContents(output);
        for (const auto& [file, bytes] : index) {
            const AssetPath asset = AssetPath::parse(file).value();
            REQUIRE(mounted.exists(asset));
            entries.emplace(file, mounted.readBytes(asset).value());
        }
        return entries;
    };
    const auto first = build(scratch.assets, scratch.cache, archive);
    REQUIRE(first.status.has_value());
    CHECK(first.report.archivePublished);
    CHECK_EQ(first.report.archiveBytes, fileBytes(archive).size());
    CHECK(entriesOf() == treeContents(output)); // Every file of the output, with its bytes...
    const AssetLocator mounted = AssetLocator::openArchive(archive).value();
    CHECK(!mounted.exists(AssetPath::parse("Actors/Puppet/wave.clip.json").value())); // ...and nothing else.
    const auto published = fileBytes(archive);

    // A repeat build: up to date.
    const auto repeat = build(scratch.assets, scratch.cache, archive);
    REQUIRE(repeat.status.has_value());
    CHECK(!repeat.report.archivePublished);
    CHECK(fileBytes(archive) == published);
    // Asking for the archive later writes it even though the output is up to date.
    REQUIRE(fs::remove(archive).has_value());
    const auto again = build(scratch.assets, scratch.cache, archive);
    REQUIRE(again.status.has_value());
    CHECK(!again.report.published);
    CHECK(again.report.archivePublished);
    CHECK(fileBytes(archive) == published);

    // A one-clip edit: one conversion; only the clip and the manifest differ in the new archive.
    const std::string clip = scratch.asset("Actors/Puppet/wave.clip.json");
    const std::string good = readText(clip);
    edit(clip, R"("frame": 8, "value": -150)", R"("frame": 8, "value": -140)");
    const auto edited = build(scratch.assets, scratch.cache, archive);
    REQUIRE(edited.status.has_value());
    CHECK(edited.converted == puppetClips({"wave"}));
    CHECK(edited.report.archivePublished);
    const AssetLocator before = [&] {
        const std::string old = path::join(scratch.root, "Before.schuimm");
        REQUIRE(fs::writeFile(old, published).has_value());
        return AssetLocator::openArchive(old).value();
    }();
    const AssetLocator after = AssetLocator::openArchive(archive).value();
    std::vector<std::string> differing;
    for (const auto& [file, bytes] : treeContents(output)) {
        const AssetPath asset = AssetPath::parse(file).value();
        if (before.readBytes(asset).value() != after.readBytes(asset).value()) differing.push_back(file);
    }
    CHECK(differing == std::vector<std::string>({"ActorDemo.manifestb", "Actors/Puppet/wave.clipb"}));
    const auto editedBytes = fileBytes(archive);

    // A failed build and an abandoned one leave it.
    edit(clip, R"("frame": 8, "value": -140)", R"("frame": -3, "value": -140)");
    const auto broken = build(scratch.assets, scratch.cache, archive);
    REQUIRE(!broken.status.has_value());
    CHECK(fileBytes(archive) == editedBytes);
    writeText(clip, good);
    {
        auto opened = CompiledAssetCache::open(scratch.cache);
        REQUIRE(opened.has_value());
        REQUIRE(opened->publishArchive(archive).has_value());
        auto built = compileGame(AssetLocator::create(scratch.assets).value(), gamePath, true, &*opened);
        REQUIRE(built.has_value() && (*built)->result.success);
        opened->abandon();
    }
    CHECK(fileBytes(archive) == editedBytes);
    // Clean and incremental archives are the same bytes.
    const auto restored = build(scratch.assets, scratch.cache, archive);
    REQUIRE(restored.status.has_value());
    CHECK(fileBytes(archive) == published);
    const std::string clean = path::join(scratch.root, "Clean.schuimm");
    REQUIRE(build(scratch.assets, path::join(scratch.root, "CleanCache"), clean).status.has_value());
    CHECK(fileBytes(clean) == published);
}

// A game runs from its archive as from its directory: same manifest and save fingerprints,
// every room enters, and saves move between the two.
SCHUIMM_TEST(CompiledAssets_ArchiveSessionMatchesTheDirectory)
{
    const Scratch scratch("compiled-archive-session");
    const std::string archive = path::join(scratch.root, "ActorDemo.schuimm");
    REQUIRE(build(scratch.assets, scratch.cache, archive).status.has_value());
    const AssetLocator directory = AssetLocator::create(path::join(scratch.cache, "Output")).value();
    const AssetLocator file = AssetLocator::openArchive(archive).value();
    const std::string saves = path::join(scratch.root, "Saves");
    const double dt = 1.0 / 60.0;
    const Image blank = Image::create({640, 360}).value();
    const auto frames = [&](HeadlessGame& r, int count) {
        for (int i = 0; i < count; ++i) {
            r.session->update(dt);
            r.host.update(dt);
            r.session->runtime().context().completeCaptures(blank);
        }
    };
    const auto settle = [&](HeadlessGame& r) {
        for (int i = 0; i < 600 && r.session->snapshotIneligibility(); ++i) frames(r, 1);
        REQUIRE(!r.session->snapshotIneligibility().has_value());
    };
    const auto roomId = [](HeadlessGame& r) {
        const auto* active = r.session->runtime().activeRoom();
        return active != nullptr ? active->resource().id : std::string();
    };
    auto fromDirectory = startHeadless(nullptr, &directory, saves);
    REQUIRE(fromDirectory.has_value());
    auto fromFile = startHeadless(nullptr, &file, saves);
    if (!fromFile) std::printf("    %s\n", fromFile.error().message.c_str());
    REQUIRE(fromFile.has_value());
    CHECK((*fromFile)->session->manifest() == (*fromDirectory)->session->manifest());
    CHECK((*fromFile)->session->snapshotCompatibility() == (*fromDirectory)->session->snapshotCompatibility());
    for (const ManifestRoom& room : (*fromFile)->session->manifest().rooms) {
        auto entered = (*fromFile)->session->runtime().enterRoom(room.path);
        if (!entered) std::printf("    %s\n", entered.error().message.c_str());
        REQUIRE(entered.has_value());
        frames(**fromFile, 10);
        CHECK_EQ(roomId(**fromFile), room.id);
    }
    REQUIRE((*fromFile)->session->runtime().enterRoom(AssetPath::parse("Rooms/Hall.room.json").value()).has_value());
    settle(**fromFile);
    REQUIRE((*fromFile)->session->writeSave("from_file", "From the game file").has_value());
    REQUIRE((*fromDirectory)->session->runtime().enterRoom(AssetPath::parse("Rooms/Garden.room.json").value()).has_value());
    settle(**fromDirectory);
    REQUIRE((*fromDirectory)->session->writeSave("from_directory", "From the directory").has_value());
    REQUIRE((*fromDirectory)->session->loadSave("from_file").has_value());
    frames(**fromDirectory, 2);
    CHECK_EQ(roomId(**fromDirectory), std::string("hall"));
    REQUIRE((*fromFile)->session->loadSave("from_directory").has_value());
    frames(**fromFile, 2);
    CHECK_EQ(roomId(**fromFile), std::string("garden"));
}

// The export icon is checked by every game build (it is no game content, so nothing else would
// find a broken one before the export), and exportIcons writes each file once.
SCHUIMM_TEST(GameExport_IconIsCheckedAndWritten)
{
    const Scratch scratch("game-export-icons");
    const std::string icon = scratch.asset("Export/Icon.png");
    const auto buildError = [&]() {
        auto built = compileGame(AssetLocator::create(scratch.assets).value(), gamePath);
        REQUIRE(!built.has_value());
        return built.error().message;
    };
    REQUIRE(compileGame(AssetLocator::create(scratch.assets).value(), gamePath).has_value());
    const auto good = fileBytes(icon);

    REQUIRE(fs::writeFile(icon, encodePng(Image::create({300, 200}).value()).value()).has_value());
    CHECK(buildError().find("ActorDemo.game.json: export.icon: 'Export/Icon.png': an icon is a square PNG of at least 256 x 256 pixels, found 300 x 200") != std::string::npos);
    REQUIRE(fs::remove(icon).has_value());
    CHECK(buildError().find("ActorDemo.game.json: export.icon:") != std::string::npos);
    REQUIRE(fs::writeFile(icon, good).has_value());

    const AssetLocator locator = AssetLocator::create(scratch.assets).value();
    const GameResource game = loadGameResource(locator, gamePath).value();
    REQUIRE(game.exportSettings.has_value());
    const std::string icons = path::join(scratch.root, "Icons");
    auto first = exportIcons(locator, *game.exportSettings, icons);
    REQUIRE(first.has_value());
    CHECK_EQ(first->written.size(), std::size_t{11}); // .ico, .icns and nine theme sizes.
    CHECK(first->unchanged.empty());
    CHECK(fs::fileInfo(path::join(icons, "ActorDemo.ico")).has_value());
    CHECK(fs::fileInfo(path::join(icons, "ActorDemo.icns")).has_value());
    CHECK(fs::fileInfo(path::join(icons, "hicolor/1024x1024/apps/org.schuimm.actordemo.png")).has_value());
    auto second = exportIcons(locator, *game.exportSettings, icons);
    REQUIRE(second.has_value());
    CHECK(second->written.empty());
    CHECK(!exportIcons(locator, *game.exportSettings, "Icons").has_value()); // Relative.
}

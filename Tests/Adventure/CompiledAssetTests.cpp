// The compiled asset cache of the game build (CompiledAssets.h) and compiled clips at run time
// (Room/CompiledClips.h), on a scratch copy of the ActorDemo assets: what a repeat build reuses,
// what an edit invalidates, what a failure keeps, and how the runtime reports bad binaries.

#include "TestFramework.h"

#include "Adventure/CompiledAssets.h"
#include "Adventure/GameBuild.h"
#include "Adventure/GameManifest.h"
#include "Animation/KeyframeClipBinary.h"
#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Room/ActorLibrary.h"
#include "Room/CompiledClips.h"
#include "Script/Bytecode/BytecodeWriter.h"
#include "TestAssets.h"

#include <algorithm>
#include <cstdio>
#include <set>
#include <string>
#include <string_view>
#include <vector>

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

// One schuimmc --game ... --compiled-assets run: a fresh cache object over `cache`.
BuildOutcome build(const std::string& assets, const std::string& cache)
{
    const AssetLocator locator = AssetLocator::create(assets).value();
    auto opened = CompiledAssetCache::open(cache);
    REQUIRE(opened.has_value());
    BuildOutcome outcome;
    auto built = compileGame(locator, gamePath, true, &*opened);
    if (!built) {
        outcome.status = std::unexpected(built.error());
    } else if (!(*built)->result.success) {
        outcome.status = makeError(ErrorCode::InvalidData, "script errors");
    }
    outcome.report = opened->report();
    for (const AssetPath& clip : outcome.report.convertedClips) outcome.converted.insert(clip.string());
    return outcome;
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
    std::vector<std::string> names;
    for (const auto& entry : *entries) names.push_back(entry.name);
    return names;
}

constexpr std::size_t demoClipCount = 11;

} // namespace

SCHUIMM_TEST(CompiledAssets_RepeatBuildConvertsNothing)
{
    const Scratch scratch("compiled-repeat");
    const BuildOutcome first = build(scratch.assets, scratch.cache);
    REQUIRE(first.status.has_value());
    CHECK_EQ(first.report.converted, demoClipCount);
    CHECK_EQ(first.report.reused, std::size_t{0});
    CHECK_EQ(outputFiles(scratch.cache).size(), demoClipCount);
    const BuildOutcome second = build(scratch.assets, scratch.cache);
    REQUIRE(second.status.has_value());
    CHECK_EQ(second.report.converted, std::size_t{0});
    CHECK_EQ(second.report.reused, demoClipCount);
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
    CHECK_EQ(edited.report.reused, demoClipCount - 1);
    CHECK(*fs::readFile(scratch.output("wave")) != *before);

    const std::string clean = path::join(scratch.root, "Clean");
    const BuildOutcome cleanBuild = build(scratch.assets, clean);
    REQUIRE(cleanBuild.status.has_value());
    CHECK_EQ(cleanBuild.report.converted, demoClipCount);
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

// A baked rectangle comes from the spritesheet: moving one invalidates the clips using that
// sheet; reformatting the sheet invalidates nothing.
SCHUIMM_TEST(CompiledAssets_SpriteSheetEditInvalidatesTheClipsUsingIt)
{
    const Scratch scratch("compiled-sheet");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const std::string sheet = scratch.asset("Actors/Puppet/puppet.sprites.json");
    writeText(sheet, concat("\n  ", readText(sheet), "\n"));
    const BuildOutcome reformatted = build(scratch.assets, scratch.cache);
    REQUIRE(reformatted.status.has_value());
    CHECK_EQ(reformatted.report.converted, std::size_t{0});

    const auto talkBefore = fs::readFile(scratch.output("talk"));
    edit(sheet, R"("mouth_open": { "page": "face", "source": [20, 0, 6, 6])", R"("mouth_open": { "page": "face", "source": [20, 0, 6, 5])");
    const BuildOutcome moved = build(scratch.assets, scratch.cache);
    REQUIRE(moved.status.has_value());
    CHECK(moved.converted == puppetClips({"sad", "surprised", "talk", "walk"}));
    CHECK_EQ(moved.report.reused, demoClipCount - 4);
    CHECK(*fs::readFile(scratch.output("talk")) != *talkBefore);
}

// Rigs are not clip dependencies: a rig edit reuses every clip, but binding still runs, so a rig
// without a node a reused clip animates fails the build.
SCHUIMM_TEST(CompiledAssets_RigEditReusesClipsAndRevalidatesBinding)
{
    const Scratch scratch("compiled-rig");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const std::string rig = scratch.asset("Actors/Puppet/puppet.rig.json");
    edit(rig, R"("position": [0, -25])", R"("position": [0, -26])");
    const BuildOutcome moved = build(scratch.assets, scratch.cache);
    REQUIRE(moved.status.has_value());
    CHECK_EQ(moved.report.converted, std::size_t{0});
    CHECK_EQ(moved.report.reused, demoClipCount);

    std::string text = readText(rig);
    for (auto at = text.find("\"arm_front\""); at != std::string::npos; at = text.find("\"arm_front\"", at)) {
        text.replace(at, 11, "\"arm_other\"");
    }
    writeText(rig, text);
    const BuildOutcome renamed = build(scratch.assets, scratch.cache);
    REQUIRE(!renamed.status.has_value());
    CHECK(renamed.status.error().message.find("arm_front") != std::string::npos);
    CHECK_EQ(renamed.report.converted, std::size_t{0});
}

// A malformed clip reports its logical path and the JSON field; the last good output and its
// record stay as they were, and fixing the clip converts it again.
SCHUIMM_TEST(CompiledAssets_FailedConversionKeepsTheLastOutput)
{
    const Scratch scratch("compiled-malformed");
    REQUIRE(build(scratch.assets, scratch.cache).status.has_value());
    const auto output = fs::readFile(scratch.output("wave"));
    const auto record = fs::readFile(scratch.record("wave"));
    REQUIRE(output.has_value());
    REQUIRE(record.has_value());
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

// The runtime's compiled clips: the same actors load, the manifest keeps the source fingerprints,
// and missing, damaged and unsupported binaries are errors that name the clip.
SCHUIMM_TEST(CompiledClips_RuntimeSourceLoadsAndReportsBadBinaries)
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
    room::ActorLibrary fromBinary(sources, room::compiledClipSource(compiled));
    REQUIRE(fromJson.load(actor).has_value());
    REQUIRE(fromBinary.load(actor).has_value());
    CHECK(**fromBinary.loadKeyframeClip(wave) == **fromJson.loadKeyframeClip(wave));

    const auto jsonManifest = buildGameManifest(sources, gamePath);
    const auto binaryManifest = buildGameManifest(sources, gamePath, room::compiledClipSource(compiled));
    REQUIRE(jsonManifest.has_value());
    REQUIRE(binaryManifest.has_value());
    CHECK(jsonManifest->fingerprints.resources == binaryManifest->fingerprints.resources);
    CHECK(jsonManifest->fingerprints.media == binaryManifest->fingerprints.media);
    CHECK_EQ(jsonManifest->entries.size(), binaryManifest->entries.size());

    const auto loadWave = [&]() {
        room::ActorLibrary library(sources, room::compiledClipSource(compiled));
        return library.loadKeyframeClip(wave);
    };
    const auto bytes = fs::readFile(scratch.output("wave"));
    REQUIRE(bytes.has_value());
    REQUIRE(fs::remove(scratch.output("wave")).has_value());
    auto missing = loadWave();
    REQUIRE(!missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);
    CHECK(missing.error().message.find("Actors/Puppet/wave.clip.json: compiled clip 'Actors/Puppet/wave.clipb' is missing") !=
          std::string::npos);

    auto damaged = *bytes;
    damaged.back() ^= std::byte{1};
    REQUIRE(fs::writeFile(scratch.output("wave"), damaged).has_value());
    auto corrupt = loadWave();
    REQUIRE(!corrupt.has_value());
    CHECK(corrupt.error().code == ErrorCode::InvalidData);
    CHECK(corrupt.error().message.find("Actors/Puppet/wave.clip.json: compiled clip: checksum mismatch") != std::string::npos);

    auto future = *bytes;
    future[4] = std::byte{9};
    REQUIRE(fs::writeFile(scratch.output("wave"), future).has_value());
    auto unsupported = loadWave();
    REQUIRE(!unsupported.has_value());
    CHECK(unsupported.error().code == ErrorCode::Unsupported);
    CHECK(unsupported.error().message.find("format 9.0 is not supported") != std::string::npos);
}

SCHUIMM_TEST(CompiledAssets_RejectsARelativeDirectory)
{
    const auto opened = CompiledAssetCache::open("Build/cache");
    REQUIRE(!opened.has_value());
    CHECK(opened.error().code == ErrorCode::InvalidArgument);
}

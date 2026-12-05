// Session snapshots (Snapshots.md). Stage A: the content manifest and snapshot compatibility.

#include "TestAssets.h"
#include "TestFramework.h"

#include "Adventure/GameBuild.h"
#include "Adventure/GameManifest.h"
#include "Adventure/SessionSnapshot.h"
#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Script/Bytecode/BytecodeWriter.h"
#include "Script/Runtime/NativeRegistry.h"

#include <algorithm>
#include <string>

using namespace schuimm;
using namespace schuimm::adventure;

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
        if (a.entries[i].path != b.entries[i].path || a.entries[i].role != b.entries[i].role ||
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
        return entry != nullptr ? std::optional(entry->role) : std::nullopt;
    };
    CHECK(role("ActorDemo.game.json") == ManifestRole::Resource);
    CHECK(role("Scripts/ActorDemo.schb") == ManifestRole::Program);
    CHECK(role("Interface/cursor-default.png") == ManifestRole::Media);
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
        CHECK(entry.role == (json ? ManifestRole::Resource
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

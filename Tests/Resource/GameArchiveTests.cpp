// The game archive (Resource/GameArchive.h) and its mount (AssetLocator::openArchive): entries
// round-trip byte for byte, writing is deterministic, and every damaged, truncated or
// unsupported file is refused with a clear error, never read past its bounds.
#include "TestFramework.h"

#include "Core/Common/Crc32.h"
#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/AssetLocator.h"
#include "Resource/GameArchive.h"
#include "TestAssets.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace schuimm;

namespace {

std::vector<std::byte> bytesOf(std::string_view text)
{
    std::vector<std::byte> out;
    for (char c : text) out.push_back(static_cast<std::byte>(c));
    return out;
}

struct Sample {
    std::vector<std::pair<std::string, std::vector<std::byte>>> files{
        {"Game.gameb", bytesOf("game")},
        {"Rooms/Hall.roomb", bytesOf("a room's bytes")},
        {"Rooms/empty.txt", {}},
        {"Scripts/Game.schb", bytesOf("program")},
    };
    [[nodiscard]] std::vector<std::byte> encode() const
    {
        std::vector<GameArchiveInput> inputs;
        for (const auto& [path, bytes] : files) inputs.push_back({AssetPath::parse(path).value(), bytes});
        return encodeGameArchive(inputs).value();
    }
};

std::string write(const std::string& directory, std::string_view name, const std::vector<std::byte>& bytes)
{
    const std::string file = path::join(directory, name);
    REQUIRE(fs::writeFile(file, bytes).has_value());
    return file;
}

void put32(std::vector<std::byte>& out, std::size_t at, std::uint32_t value)
{
    for (int i = 0; i < 4; ++i) out[at + i] = static_cast<std::byte>((value >> (8 * i)) & 0xFFu);
}

// A copy of `bytes` with byte `at` replaced (bounds-checked, so optimizing compilers see no null
// data pointer).
std::vector<std::byte> patched(const std::vector<std::byte>& bytes, std::size_t at, std::byte value)
{
    std::vector<std::byte> out(bytes);
    REQUIRE(at < out.size());
    if (at < out.size()) out[at] = value;
    return out;
}

// Recomputes the header CRC after a deliberate edit, so the test reaches the check behind it.
void resealHeader(std::vector<std::byte>& archive)
{
    put32(archive, 44, crc32(std::span<const std::byte>(archive).first(44)));
}

std::string openError(const std::string& file)
{
    auto opened = AssetLocator::openArchive(file);
    REQUIRE(!opened.has_value());
    return opened.error().message;
}

} // namespace

SCHUIMM_TEST(GameArchive_RoundTripsEntries)
{
    const std::string scratch = test::makeScratchDirectory("game-archive");
    const Sample sample;
    const std::vector<std::byte> archive = sample.encode();
    CHECK(archive == sample.encode()); // Deterministic.
    const auto locator = AssetLocator::openArchive(write(scratch, "Game.schuimm", archive));
    REQUIRE(locator.has_value());
    CHECK(locator->archived());
    CHECK_EQ(locator->root(), path::join(scratch, "Game.schuimm"));
    for (const auto& [name, bytes] : sample.files) {
        const AssetPath asset = AssetPath::parse(name).value();
        CHECK(locator->exists(asset));
        const auto info = locator->info(asset);
        REQUIRE(info.has_value());
        CHECK(info->type == fs::FileType::Regular);
        CHECK_EQ(info->size, bytes.size());
        CHECK(locator->readBytes(asset).value() == bytes);
    }
    const AssetPath missing = AssetPath::parse("Rooms/Garden.roomb").value();
    CHECK(!locator->exists(missing));
    const auto notFound = locator->readBytes(missing);
    REQUIRE(!notFound.has_value());
    CHECK(notFound.error().code == ErrorCode::NotFound);
    CHECK(notFound.error().message.find("Rooms/Garden.roomb") != std::string::npos);
    CHECK(!locator->info(missing).has_value());
    // The limit of the caller holds.
    const auto tooLarge = locator->readBytes(AssetPath::parse("Rooms/Hall.roomb").value(), 4);
    REQUIRE(!tooLarge.has_value());
    // A copy shares the index.
    const AssetLocator copy = *locator;
    CHECK(copy.readBytes(AssetPath::parse("Game.gameb").value()).value() == bytesOf("game"));
    // An empty archive is valid.
    CHECK(AssetLocator::openArchive(write(scratch, "Empty.schuimm", encodeGameArchive({}).value())).has_value());
    // Unsorted input is refused by the writer.
    const std::vector<std::byte> one = bytesOf("1");
    const std::vector<GameArchiveInput> unsorted{{AssetPath::parse("b").value(), one}, {AssetPath::parse("a").value(), one}};
    CHECK(!encodeGameArchive(unsorted).has_value());
}

SCHUIMM_TEST(GameArchive_RefusesDamagedFiles)
{
    const std::string scratch = test::makeScratchDirectory("game-archive-damaged");
    const std::vector<std::byte> good = Sample{}.encode();
    const auto damaged = [&](std::vector<std::byte> bytes, std::string_view expected, ErrorCode code = ErrorCode::InvalidData) {
        const std::string file = write(scratch, "Damaged.schuimm", bytes);
        auto opened = AssetLocator::openArchive(file);
        REQUIRE(!opened.has_value());
        if (opened.error().message.find(expected) == std::string::npos) std::printf("    %s\n", opened.error().message.c_str());
        CHECK(opened.error().message.find(expected) != std::string::npos);
        CHECK(opened.error().code == code);
    };

    // Every truncation, and trailing bytes.
    for (std::size_t size = 0; size < good.size(); ++size) {
        const std::string file = write(scratch, "Short.schuimm", std::vector<std::byte>(good.begin(), good.begin() + size));
        CHECK(!AssetLocator::openArchive(file).has_value());
    }
    {
        auto shortened = good;
        shortened.resize(good.size() - 3);
        damaged(shortened, concat("is truncated: the header says ", good.size(), " bytes, the file has ", good.size() - 3));
        auto longer = good;
        longer.push_back(std::byte{0});
        damaged(longer, "1 bytes after its stated end");
    }
    // Magic, version, flags, reserved bytes, checksums.
    {
        damaged(patched(good, 0, std::byte{'X'}), "not a SCHUIMM game archive");
        auto bytes = patched(good, 4, std::byte{2});
        resealHeader(bytes);
        damaged(bytes, "game archive version 2.0 is not supported (this engine reads 1.0); build the game again",
                ErrorCode::Unsupported);
        bytes = patched(good, 6, std::byte{1});
        resealHeader(bytes);
        damaged(bytes, "game archive version 1.1 is not supported", ErrorCode::Unsupported);
        bytes = patched(good, 8, std::byte{1});
        damaged(bytes, "the header is damaged");
        resealHeader(bytes);
        damaged(bytes, "unknown flags or reserved bytes");
        bytes = patched(good, 60, std::byte{1});
        damaged(bytes, "unknown flags or reserved bytes");
        damaged(patched(good, good.size() - 1, good.back() ^ std::byte{1}), "the index is damaged");
    }
    // Index range and entries: rewrite the index by hand and reseal.
    const auto withIndex = [&](const std::vector<std::tuple<std::string, std::uint64_t, std::uint64_t>>& entries,
                               std::uint64_t dataSize) {
        std::vector<std::byte> bytes(64 + dataSize, std::byte{0});
        std::vector<std::byte> index;
        const auto u32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) index.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFFu)); };
        const auto u64 = [&](std::uint64_t v) { for (int i = 0; i < 8; ++i) index.push_back(static_cast<std::byte>((v >> (8 * i)) & 0xFFu)); };
        u32(static_cast<std::uint32_t>(entries.size()));
        for (const auto& [name, offset, size] : entries) {
            u32(static_cast<std::uint32_t>(name.size()));
            for (char c : name) index.push_back(static_cast<std::byte>(c));
            u64(offset);
            u64(size);
            u32(crc32(std::vector<std::byte>(size, std::byte{0})));
        }
        bytes.insert(bytes.end(), index.begin(), index.end());
        std::copy(good.begin(), good.begin() + 8, bytes.begin()); // Magic and version.
        const auto put64 = [&](std::size_t at, std::uint64_t v) { for (int i = 0; i < 8; ++i) bytes[at + i] = static_cast<std::byte>((v >> (8 * i)) & 0xFFu); };
        put64(16, bytes.size());
        put64(24, 64 + dataSize);
        put64(32, index.size());
        put32(bytes, 40, crc32(index));
        resealHeader(bytes);
        return bytes;
    };
    CHECK(AssetLocator::openArchive(write(scratch, "Hand.schuimm", withIndex({{"a", 64, 2}, {"b", 66, 3}}, 5))).has_value());
    damaged(withIndex({{"b", 64, 2}, {"a", 66, 3}}, 5), "index entry 1 ('a') is out of order or repeated");
    damaged(withIndex({{"a", 64, 2}, {"a", 66, 3}}, 5), "index entry 1 ('a') is out of order or repeated");
    damaged(withIndex({{"a", 64, 2}, {"b", 67, 2}}, 5), "index entry 1 ('b'): bytes 67 + 2 do not follow");  // A gap.
    damaged(withIndex({{"a", 64, 3}, {"b", 66, 3}}, 5), "index entry 1 ('b'): bytes 66 + 3 do not follow"); // An overlap.
    damaged(withIndex({{"a", 64, 2}, {"b", 66, 9}}, 5), "index entry 1 ('b'): bytes 66 + 9 do not follow"); // Into the index.
    damaged(withIndex({{"a", 64, 2}}, 5), "the data ends at 66, not at the index (69)");
    damaged(withIndex({{"../a", 64, 5}}, 5), "index entry 0");
    // A relative path is refused; a missing file is NotFound.
    CHECK(openError("Game.schuimm").find("is not an absolute path") != std::string::npos);
    auto missing = AssetLocator::openArchive(path::join(scratch, "None.schuimm"));
    REQUIRE(!missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);
}

// A damaged entry opens (only the header and index are checked then) and fails when read.
SCHUIMM_TEST(GameArchive_ChecksEntriesWhenRead)
{
    const std::string scratch = test::makeScratchDirectory("game-archive-entry");
    const std::vector<std::byte> good = Sample{}.encode();
    const std::vector<std::byte> bytes = patched(good, 64, good[64] ^ std::byte{1}); // The first byte of Game.gameb.
    const auto locator = AssetLocator::openArchive(write(scratch, "Game.schuimm", bytes));
    REQUIRE(locator.has_value());
    const auto read = locator->readBytes(AssetPath::parse("Game.gameb").value());
    REQUIRE(!read.has_value());
    CHECK(read.error().code == ErrorCode::InvalidData);
    CHECK(read.error().message.find("entry 'Game.gameb' is damaged (checksum mismatch)") != std::string::npos);
    CHECK(locator->readBytes(AssetPath::parse("Rooms/Hall.roomb").value()).has_value());
}

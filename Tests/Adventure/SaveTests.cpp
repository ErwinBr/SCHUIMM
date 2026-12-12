// Save files (SaveFiles.md): the binary snapshot encoding and the save container.

#include "TestFramework.h"
#include "WorldGame.h"

#include "Adventure/SaveContainer.h"
#include "Adventure/SaveRepository.h"
#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Adventure/SessionSnapshotCodec.h"
#include "Resource/Image/ImageDecoder.h"
#include "Resource/Image/ImageEncoder.h"
#include "Script/Bytecode/Crc32.h"
#include "Script/Runtime/ScriptSnapshotCodec.h"

#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <tuple>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace schuimm;
using namespace schuimm::adventure;
using namespace schuimm::adventure::test_world;
namespace snap = schuimm::script::snapshot;

namespace {

std::vector<std::byte> bytes(std::initializer_list<int> values)
{
    std::vector<std::byte> out;
    for (const int v : values) out.push_back(static_cast<std::byte>(v));
    return out;
}

std::vector<std::byte> encoded(const snap::ValueRecord& value)
{
    ByteWriter out;
    snap::encodeValue(out, value);
    return out.take();
}

// Decodes one value that must take all of `data`.
std::optional<snap::ValueRecord> decodedValue(std::span<const std::byte> data)
{
    snap::SnapshotDecoder in(data);
    snap::ValueRecord value;
    if (!snap::decodeValue(in, value) || !in.finish()) return std::nullopt;
    return value;
}

// Encode, decode, encode again: the same bytes, and a snapshot the session accepts.
SessionSnapshot throughBytes(const SessionSnapshot& snapshot)
{
    const std::vector<std::byte> first = encodeSessionSnapshot(snapshot);
    auto decoded = decodeSessionSnapshot(first);
    if (!decoded) std::fprintf(stderr, "%s\n", decoded.error().message.c_str());
    REQUIRE(decoded.has_value());
    CHECK(encodeSessionSnapshot(*decoded) == first);
    return std::move(*decoded);
}

// Runs `scene` for `frames` frames straight, then for every k: k frames, a capture that goes
// through the encoding, a restore of the decoded copy, and the rest: frame for frame the same.
void roundTripsThroughBytes(const char* scene, int frames)
{
    std::vector<std::string> straight;
    {
        WorldGame w;
        (void)w.joined();
        w.call(scene);
        straight = trace(w, frames);
    }
    for (int k = 0; k < frames; ++k) {
        WorldGame w;
        (void)w.joined();
        w.call(scene);
        (void)trace(w, k);
        auto snapshot = w.session->captureSnapshot();
        REQUIRE(snapshot.has_value());
        const SessionSnapshot decoded = throughBytes(*snapshot);
        const Status restored = w.session->restoreSnapshot(decoded);
        if (!restored) std::fprintf(stderr, "%s frame %d: %s\n", scene, k, restored.error().message.c_str());
        REQUIRE(restored.has_value());
        const std::vector<std::string> after = trace(w, frames - k);
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (after[i] != straight[static_cast<std::size_t>(k) + i]) {
                std::fprintf(stderr, "%s, encoded after frame %d, frame %zu differs:\n--- straight\n%s--- restored\n%s", scene, k,
                             static_cast<std::size_t>(k) + i, straight[static_cast<std::size_t>(k) + i].c_str(), after[i].c_str());
                CHECK(false);
                break;
            }
        }
    }
}

} // namespace

// --- encoding ----------------------------------------------------------------------------------------

SCHUIMM_TEST(Codec_EncodedSessionsContinueExactly)
{
    roundTripsThroughBytes("act", actFrames);
    roundTripsThroughBytes("noise", noiseFrames);
    roundTripsThroughBytes("change_minds", 30);
}

SCHUIMM_TEST(Codec_EncodedWorldKeepsItsIdentities)
{
    // The prepared game: changed entities, a shown image shared by a global and an object,
    // shared arrays, stale references, suspended coroutines in every kind of owner.
    WorldGame w;
    w.prepare();
    (void)w.joined();
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    const std::string before = describe(w);
    CHECK(fenceDepth(w) == 3.0f * room::maxEntityDepth); // A depth line moved past 2^20 after set_depth.
    const SessionSnapshot decoded = throughBytes(*snapshot);
    REQUIRE(w.session->restoreSnapshot(decoded).has_value());
    CHECK_EQ(describe(w), before);
    CHECK(fenceDepth(w) == 3.0f * room::maxEntityDepth);
    CHECK(w.runtime().activeRoom()->lightMap() == "dusk");
    CHECK(!w.runtime().activeRoom()->actor("cook")->lightMapEnabled());
    CHECK(w.runtime().activeRoom()->layer("pennant")->lightMapEnabled());
    w.call("report");
    w.frames(1, 0.0);
    const std::string report = w.joined();
    CHECK(report.contains("old cook valid False same True"));
    CHECK(report.contains("cook True Chef"));
    CHECK(report.contains("picture 3 words 3"));
}

SCHUIMM_TEST(Codec_EncodingIsDeterministic)
{
    WorldGame w;
    (void)w.joined();
    w.call("act");
    w.frames(5, 0.1);
    auto a = w.session->captureSnapshot();
    auto b = w.session->captureSnapshot();
    REQUIRE(a.has_value() && b.has_value());
    CHECK(encodeSessionSnapshot(*a) == encodeSessionSnapshot(*a));
    CHECK(encodeSessionSnapshot(*a) == encodeSessionSnapshot(*b));
}

SCHUIMM_TEST(Codec_DistinctImagesStayDistinct)
{
    snap::ScriptSnapshot script;
    snap::ImageRecord image{2, 1, {1, 2, 3, 4, 5, 6, 7, 8}};
    script.images = {image, image};
    ByteWriter out;
    snap::encodeScriptSnapshot(out, script);
    snap::SnapshotDecoder in(out.data());
    snap::ScriptSnapshot decoded;
    REQUIRE(snap::decodeScriptSnapshot(in, decoded) && in.finish());
    REQUIRE(decoded.images.size() == 2u);
    CHECK(decoded.images[1].pixels == image.pixels);
}

// The bytes of primitive records, written out by hand: the same on every platform.
SCHUIMM_TEST(Codec_PrimitivesHaveFixedBytes)
{
    snap::ValueRecord v;
    v.type = script::ScriptType::Int;
    v.intValue = -2;
    CHECK(encoded(v) == bytes({2, 0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}));
    v = {};
    v.type = script::ScriptType::Float;
    v.x = 1.5;
    CHECK(encoded(v) == bytes({3, 0, 0, 0, 0, 0, 0, 0xF8, 0x3F}));
    v = {};
    v.type = script::ScriptType::String;
    v.text = "h\xC3\xA9";
    CHECK(encoded(v) == bytes({4, 3, 0, 0, 0, 'h', 0xC3, 0xA9}));
    v = {};
    v.type = script::ScriptType::Vec2;
    v.x = -0.0;
    v.y = 2.0;
    CHECK(encoded(v) == bytes({9, 0, 0, 0, 0, 0, 0, 0, 0x80, 0, 0, 0, 0, 0, 0, 0, 0x40}));
    v = {};
    v.type = script::ScriptType::Operation;
    v.reference = snap::Reference::live(snap::Domain::Token, 5);
    CHECK(encoded(v) == bytes({12, 2, 1, 5, 0, 0, 0}));
    v.reference = snap::Reference::stale(snap::Domain::Token, 258);
    CHECK(encoded(v) == bytes({12, 2, 2, 2, 1, 0, 0}));
    v.reference = snap::Reference::null(snap::Domain::Token);
    CHECK(encoded(v) == bytes({12, 2, 0, 0, 0, 0, 0}));
    v = {};
    v.type = script::ScriptType::Bool;
    v.boolValue = true;
    CHECK(encoded(v) == bytes({1, 1}));

    // And back, exactly (a NaN keeps its payload).
    const auto stale = decodedValue(bytes({12, 2, 2, 2, 1, 0, 0}));
    REQUIRE(stale.has_value());
    CHECK(stale->reference == snap::Reference::stale(snap::Domain::Token, 258));
    v = {};
    v.type = script::ScriptType::Float;
    v.x = std::bit_cast<double>(0x7FF8000000000123ull);
    const auto nan = decodedValue(encoded(v));
    REQUIRE(nan.has_value());
    CHECK(std::bit_cast<std::uint64_t>(nan->x) == 0x7FF8000000000123ull);
    const auto vec = decodedValue(bytes({9, 0, 0, 0, 0, 0, 0, 0, 0x80, 0, 0, 0, 0, 0, 0, 0, 0x40}));
    REQUIRE(vec.has_value());
    CHECK(std::signbit(vec->x));
    CHECK(vec->y == 2.0);
}

// --- malformed input ---------------------------------------------------------------------------------

namespace {

bool rejectsValue(std::vector<std::byte> data, const char* reason)
{
    snap::SnapshotDecoder in(data);
    snap::ValueRecord value;
    const bool ok = snap::decodeValue(in, value) && in.finish();
    if (ok) return false;
    const std::string message = in.error().message;
    if (!message.contains(reason)) std::fprintf(stderr, "rejected for another reason: %s\n", message.c_str());
    return message.contains(reason) && in.error().code == ErrorCode::InvalidData;
}

// A valid encoding of the compatibility record and an empty script state up to its globals.
ByteWriter compatibilityPrefix()
{
    ByteWriter out;
    encodeCompatibility(out, SnapshotCompatibility{});
    return out;
}

} // namespace

SCHUIMM_TEST(Codec_MalformedPrimitivesAreRejected)
{
    CHECK(rejectsValue(bytes({1, 2}), "invalid boolean"));
    CHECK(rejectsValue(bytes({99}), "unknown type"));
    CHECK(rejectsValue(bytes({5}), "declared-only type"));
    CHECK(rejectsValue(bytes({2, 1, 2, 3}), "truncated"));
    CHECK(rejectsValue(bytes({12, 15, 1, 0, 0, 0, 0}), "reference domain"));
    CHECK(rejectsValue(bytes({12, 2, 3, 0, 0, 0, 0}), "reference state"));
    CHECK(rejectsValue(bytes({12, 2, 0, 1, 0, 0, 0}), "null reference with an id"));
    CHECK(rejectsValue(bytes({4, 0xFF, 0xFF, 0xFF, 0x7F}), "-byte"));
    CHECK(rejectsValue(bytes({4, 9, 0, 0, 0, 'a'}), "truncated"));
    CHECK(rejectsValue(bytes({4, 2, 0, 0, 0, 0xC0, 0x80}), "UTF-8"));
    CHECK(rejectsValue(bytes({1, 1, 0}), "trailing"));
}

SCHUIMM_TEST(Codec_MalformedRecordsAreRejected)
{
    const auto rejects = [](ByteWriter& out, const char* reason) {
        auto decoded = decodeSessionSnapshot(out.data());
        if (decoded) return false;
        if (!decoded.error().message.contains(reason)) std::fprintf(stderr, "rejected for another reason: %s\n", decoded.error().message.c_str());
        return decoded.error().message.contains(reason);
    };
    {
        ByteWriter out = compatibilityPrefix();
        out.u32(0xFFFFFFFFu); // Globals.
        CHECK(rejects(out, "at most"));
    }
    {
        ByteWriter out = compatibilityPrefix();
        out.u32(1000); // Globals the input cannot hold.
        out.u8(0);
        CHECK(rejects(out, "cannot fit"));
    }
    {
        ByteWriter out = compatibilityPrefix();
        out.u32(0); // Globals, arrays.
        out.u32(0);
        out.u32(1); // One image of 40000 x 40000.
        out.i32(40000);
        out.i32(40000);
        out.u32(0);
        CHECK(rejects(out, "an image of 40000 x 40000"));
    }
    {
        ByteWriter out = compatibilityPrefix();
        out.u32(0);
        out.u32(0);
        out.u32(1); // 2 x 2 pixels need 16 bytes.
        out.i32(2);
        out.i32(2);
        out.u32(15);
        for (int i = 0; i < 15; ++i) out.u8(0);
        CHECK(rejects(out, "15 bytes of pixels"));
    }
    {
        ByteWriter out;
        out.u32(0xFFFFFFF0u); // A game id longer than any string may be.
        CHECK(rejects(out, "-byte the game id"));
    }
}

SCHUIMM_TEST(Codec_RealEncodingsFailCleanlyWhenDamaged)
{
    WorldGame w;
    (void)w.joined();
    w.call("act");
    w.frames(5, 0.1);
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    const std::vector<std::byte> good = encodeSessionSnapshot(*snapshot);
    REQUIRE(decodeSessionSnapshot(good).has_value());
    // Every truncation fails (a sample of lengths: the start, every 61st, the end).
    for (std::size_t length = 0; length < good.size(); ++length) {
        if (length > 256 && length + 256 < good.size() && length % 61 != 0) continue;
        auto decoded = decodeSessionSnapshot(std::span(good).first(length));
        if (decoded) std::fprintf(stderr, "truncated to %zu bytes: decoded\n", length);
        CHECK(!decoded.has_value());
    }
    // Trailing data fails.
    std::vector<std::byte> longer = good;
    longer.push_back(std::byte{0});
    CHECK(!decodeSessionSnapshot(longer).has_value());
    // A budget smaller than the snapshot's records fails before allocating them.
    {
        snap::SnapshotDecoder in(good, 1024);
        SnapshotCompatibility compatibility;
        snap::ScriptSnapshot script;
        CHECK(!(decodeCompatibility(in, compatibility) && snap::decodeScriptSnapshot(in, script)));
        CHECK(in.error().message.contains("decoding budget"));
    }
    // Each damaged byte (flipped) is refused by the decoder or judged by the validator; neither
    // crashes, and a damaged snapshot never restores into something the validator refused.
    std::size_t decodedCount = 0;
    for (std::size_t i = 0; i < good.size(); i += (i < 2048 ? 1 : 13)) {
        std::vector<std::byte> damaged = good;
        damaged[i] ^= std::byte{0xFF};
        auto decoded = decodeSessionSnapshot(damaged);
        if (!decoded) continue;
        if (++decodedCount % 8 == 0) (void)w.session->validateSnapshot(*decoded);
    }
    CHECK(decodedCount > 0);
    // The game is unharmed.
    CHECK(w.session->restoreSnapshot(*snapshot).has_value());
}

// --- the save container ------------------------------------------------------------------------------

namespace {

struct ContainerFixture {
    WorldGame w;
    SessionSnapshot snapshot;
    SaveMetadata metadata;

    ContainerFixture()
    {
        (void)w.joined();
        w.call("act");
        w.frames(5, 0.1);
        auto captured = w.session->captureSnapshot();
        REQUIRE(captured.has_value());
        snapshot = std::move(*captured);
        metadata.id = "slot_1";
        metadata.name = "In de keuken \xE2\x80\x94 1";
        metadata.timestampNanoseconds = 1'765'000'000'000'000'000;
        metadata.playtimeNanoseconds = snapshot.playtimeNanoseconds;
        metadata.compatibility = snapshot.compatibility;
    }

    [[nodiscard]] std::vector<std::byte> file(std::span<const std::byte> thumbnail = {},
                                              SaveCompression compression = SaveCompression::Deflate) const
    {
        auto bytes = writeSaveContainer(metadata, thumbnail, snapshot, compression);
        if (!bytes) std::fprintf(stderr, "%s\n", bytes.error().message.c_str());
        REQUIRE(bytes.has_value());
        return std::move(*bytes);
    }
};

// A small image with a gradient, transparent pixels that still carry colour, and half alpha.
Image testThumbnail()
{
    auto image = Image::create({7, 5});
    REQUIRE(image.has_value());
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 7; ++x) {
            const auto p = image->pixel(x, y);
            p[0] = static_cast<std::uint8_t>(x * 36);
            p[1] = static_cast<std::uint8_t>(y * 60);
            p[2] = static_cast<std::uint8_t>(200 - x * y);
            p[3] = static_cast<std::uint8_t>(x == 0 ? 0 : x == 1 ? 128 : 255);
        }
    }
    return std::move(*image);
}

std::vector<std::byte> png(const Image& image)
{
    auto bytes = encodePng(image);
    REQUIRE(bytes.has_value());
    return std::move(*bytes);
}

void putU32(std::vector<std::byte>& file, std::size_t at, std::uint32_t value)
{
    for (int i = 0; i < 4; ++i) file[at + static_cast<std::size_t>(i)] = static_cast<std::byte>(value >> (8 * i));
}

void putU64(std::vector<std::byte>& file, std::size_t at, std::uint64_t value)
{
    for (int i = 0; i < 8; ++i) file[at + static_cast<std::size_t>(i)] = static_cast<std::byte>(value >> (8 * i));
}

std::uint64_t getU64(const std::vector<std::byte>& file, std::size_t at)
{
    std::uint64_t value = 0;
    for (int i = 0; i < 8; ++i) value |= static_cast<std::uint64_t>(file[at + static_cast<std::size_t>(i)]) << (8 * i);
    return value;
}

// The header CRC after an edit, so that the edited field itself is judged.
void resealHeader(std::vector<std::byte>& file) { putU32(file, 92, script::crc32(std::span(file).first(92))); }

// Header offsets (SaveFiles.md, "Save container").
constexpr std::size_t atVersion = 8, atHeaderSize = 10, atEncoding = 12, atSchema = 16, atCompression = 20, atFlags = 21,
                      atReserved = 22, atMetadataOffset = 24, atMetadataLength = 32, atThumbnailOffset = 40, atThumbnailLength = 48,
                      atSnapshotOffset = 56, atSnapshotLength = 64, atSnapshotSize = 72, atMetadataCrc = 80, atThumbnailCrc = 84;

bool failsWith(const Result<SaveHeader>& header, ErrorCode code, const char* reason)
{
    if (header) return false;
    if (header.error().code != code || !header.error().message.contains(reason)) {
        std::fprintf(stderr, "rejected otherwise: %s\n", header.error().message.c_str());
        return false;
    }
    return true;
}

Result<SaveHeader> headerOf(const std::vector<std::byte>& file) { return readSaveHeader(file, file.size()); }

} // namespace

SCHUIMM_TEST(Container_RoundTripsWithAndWithoutThumbnail)
{
    ContainerFixture f;
    const std::vector<std::byte> encoding = encodeSessionSnapshot(f.snapshot);
    const Image thumbnail = testThumbnail();
    const std::vector<std::byte> thumbnailPng = png(thumbnail);
    for (const SaveCompression compression : {SaveCompression::Deflate, SaveCompression::Stored}) {
        for (const bool withThumbnail : {true, false}) {
            const auto file = f.file(withThumbnail ? std::span<const std::byte>(thumbnailPng) : std::span<const std::byte>{}, compression);
            auto header = headerOf(file);
            REQUIRE(header.has_value());
            CHECK(header->hasThumbnail == withThumbnail);
            CHECK(header->compression == compression);
            CHECK(header->snapshotSize == encoding.size());
            if (!withThumbnail) {
                CHECK(header->thumbnail.offset == 0 && header->thumbnail.length == 0 && header->thumbnail.crc == 0);
            }
            auto metadata = readSaveMetadata(file);
            REQUIRE(metadata.has_value());
            CHECK(metadata->id == f.metadata.id);
            CHECK(metadata->name == f.metadata.name);
            CHECK(metadata->timestampNanoseconds == f.metadata.timestampNanoseconds);
            CHECK(metadata->playtimeNanoseconds == f.metadata.playtimeNanoseconds);
            CHECK(metadata->compatibility == f.snapshot.compatibility);
            auto snapshot = readSaveSnapshot(file);
            REQUIRE(snapshot.has_value());
            CHECK(encodeSessionSnapshot(*snapshot) == encoding);
            CHECK(f.w.session->restoreSnapshot(*snapshot).has_value());
            auto image = readSaveThumbnail(file);
            if (withThumbnail) {
                REQUIRE(image.has_value());
                CHECK(image->size() == thumbnail.size());
                CHECK(std::ranges::equal(image->pixels(), thumbnail.pixels()));
            } else {
                CHECK(!image && image.error().code == ErrorCode::NotFound);
            }
        }
    }
    // Compression pays for itself, and the same input gives the same file.
    CHECK(f.file().size() < f.file({}, SaveCompression::Stored).size());
    CHECK(f.file(thumbnailPng) == f.file(thumbnailPng));
}

SCHUIMM_TEST(Container_PngKeepsColourUnderTransparentPixels)
{
    const Image image = testThumbnail();
    const auto bytes = png(image);
    auto info = readImageInfo(bytes, "test");
    REQUIRE(info.has_value());
    CHECK(info->format == ImageFileFormat::Png);
    auto decoded = decodeImage(bytes, "test");
    REQUIRE(decoded.has_value());
    CHECK(std::ranges::equal(decoded->pixels(), image.pixels()));
    CHECK(decoded->pixel(0, 4)[3] == 0 && decoded->pixel(0, 4)[1] == 240);
    CHECK(!encodePng(Image{}).has_value());
}

SCHUIMM_TEST(Container_HeaderDamageIsRefused)
{
    ContainerFixture f;
    const auto thumbnailPng = png(testThumbnail());
    const auto good = f.file(thumbnailPng);
    REQUIRE(headerOf(good).has_value());
    const auto edited = [&](auto edit) {
        auto file = good;
        edit(file);
        return file;
    };
    // Too short, wrong magic, any byte of the header changed without resealing it.
    CHECK(failsWith(readSaveHeader(std::span(good).first(95), good.size()), ErrorCode::InvalidData, "header"));
    CHECK(failsWith(readSaveHeader(good, 95), ErrorCode::InvalidData, "header"));
    CHECK(failsWith(headerOf(edited([](auto& b) { b[0] = std::byte{'X'}; })), ErrorCode::InvalidData, "not a SCHUIMM save"));
    for (std::size_t i = 8; i < saveHeaderSize; ++i) {
        auto header = headerOf(edited([i](auto& b) { b[i] ^= std::byte{0x10}; }));
        CHECK(!header.has_value());
    }
    // Versions from elsewhere are incompatible, not damaged.
    CHECK(failsWith(headerOf(edited([](auto& b) { b[atVersion] = std::byte{2}; resealHeader(b); })), ErrorCode::Incompatible,
                    "container version 2"));
    // Another encoding or schema: the metadata still reads (a catalogue lists it), the snapshot not.
    const std::uint32_t future = snapshotSchemaVersion + 1; // A schema of a later engine.
    const std::string futureSchema = concat("schema ", future);
    for (const auto& [at, value, reason] : {std::tuple{atEncoding, 9u, "encoding 9"}, std::tuple{atSchema, future, futureSchema.c_str()},
                                               std::tuple{atSchema, 1u, "schema 1"},  // 1: before Milestone 4.9
                                               std::tuple{atSchema, 2u, "schema 2"}}) { // 2: before 4.9 Part II
        const auto file = edited([&](auto& b) { putU32(b, at, value); resealHeader(b); });
        CHECK(readSaveMetadata(file).has_value());
        auto snapshot = readSaveSnapshot(file);
        CHECK(!snapshot && snapshot.error().code == ErrorCode::Incompatible && snapshot.error().message.contains(reason));
    }
    // Fields the header CRC covers, each judged on its own.
    const auto damagedBy = [&](auto edit, const char* reason) {
        return failsWith(headerOf(edited([&](auto& b) { edit(b); resealHeader(b); })), ErrorCode::InvalidData, reason);
    };
    CHECK(damagedBy([](auto& b) { b[atHeaderSize] = std::byte{97}; }, "the header"));
    CHECK(damagedBy([](auto& b) { b[atCompression] = std::byte{2}; }, "compression"));
    CHECK(damagedBy([](auto& b) { b[atFlags] = std::byte{3}; }, "flags"));
    CHECK(damagedBy([](auto& b) { b[atReserved] = std::byte{1}; }, "flags"));
    CHECK(damagedBy([](auto& b) { putU64(b, atMetadataOffset, 97); }, "metadata section"));
    CHECK(damagedBy([](auto& b) { putU64(b, atMetadataLength, 0); }, "metadata section"));
    CHECK(damagedBy([](auto& b) { putU64(b, atMetadataLength, maxSaveMetadataBytes + 1); }, "metadata section"));
    CHECK(damagedBy([](auto& b) { putU64(b, atMetadataLength, ~std::uint64_t{0}); }, "metadata section"));
    CHECK(damagedBy([](auto& b) { putU64(b, atThumbnailOffset, getU64(b, atThumbnailOffset) - 1); }, "thumbnail section")); // Overlap.
    CHECK(damagedBy([](auto& b) { putU64(b, atThumbnailOffset, getU64(b, atThumbnailOffset) + 1); }, "thumbnail section")); // Gap.
    CHECK(damagedBy([](auto& b) { putU64(b, atThumbnailLength, ~std::uint64_t{0} - 50); }, "thumbnail section"));     // Overflow.
    CHECK(damagedBy([](auto& b) { putU64(b, atSnapshotOffset, getU64(b, atSnapshotOffset) + 1); }, "snapshot section"));
    CHECK(damagedBy([](auto& b) { putU64(b, atSnapshotLength, getU64(b, atSnapshotLength) + 1); }, "snapshot section"));
    CHECK(damagedBy([](auto& b) { putU64(b, atSnapshotLength, getU64(b, atSnapshotLength) - 1); }, "snapshot section"));
    CHECK(damagedBy([](auto& b) { putU64(b, atSnapshotSize, 0); }, "snapshot size"));
    CHECK(damagedBy([](auto& b) { putU64(b, atSnapshotSize, maxSaveSnapshotBytes + 1); }, "snapshot size"));
    // A thumbnail section without the flag, and the flag without a section.
    CHECK(damagedBy([](auto& b) { b[atFlags] = std::byte{0}; }, "thumbnail"));
    {
        auto plain = f.file();
        plain[atFlags] = std::byte{1};
        resealHeader(plain);
        CHECK(failsWith(headerOf(plain), ErrorCode::InvalidData, "thumbnail section"));
    }
    // The file must end where the snapshot ends.
    CHECK(failsWith(readSaveHeader(good, good.size() + 1), ErrorCode::InvalidData, "snapshot section"));
    CHECK(failsWith(readSaveHeader(good, good.size() - 1), ErrorCode::InvalidData, "snapshot section"));
    auto longer = good;
    longer.push_back(std::byte{0});
    CHECK(!readSaveMetadata(longer).has_value());
    CHECK(!readSaveSnapshot(std::span(good).first(good.size() - 1)).has_value());
}

SCHUIMM_TEST(Container_SectionsAreReadIndependently)
{
    ContainerFixture f;
    const auto thumbnailPng = png(testThumbnail());
    const auto good = f.file(thumbnailPng);
    auto header = headerOf(good);
    REQUIRE(header.has_value());
    const auto flipAt = [&](std::uint64_t offset) {
        auto file = good;
        file[static_cast<std::size_t>(offset)] ^= std::byte{0x01};
        return file;
    };
    // A damaged snapshot: the catalogue still reads the metadata and the thumbnail.
    {
        const auto file = flipAt(header->snapshot.offset + header->snapshot.length / 2);
        CHECK(readSaveMetadata(file).has_value());
        CHECK(readSaveThumbnail(file).has_value());
        auto snapshot = readSaveSnapshot(file);
        CHECK(!snapshot && snapshot.error().code == ErrorCode::InvalidData && snapshot.error().message.contains("snapshot checksum"));
    }
    // A damaged thumbnail: unavailable, nothing else affected.
    {
        const auto file = flipAt(header->thumbnail.offset + 20);
        CHECK(readSaveMetadata(file).has_value());
        CHECK(readSaveSnapshot(file).has_value());
        auto image = readSaveThumbnail(file);
        CHECK(!image && image.error().code == ErrorCode::InvalidData && image.error().message.contains("thumbnail checksum"));
    }
    // Damaged metadata: neither the metadata nor the snapshot (which is checked against it).
    {
        const auto file = flipAt(header->metadata.offset + 3);
        auto metadata = readSaveMetadata(file);
        CHECK(!metadata && metadata.error().message.contains("metadata checksum"));
        CHECK(!readSaveSnapshot(file).has_value());
        CHECK(readSaveThumbnail(file).has_value());
    }
    // A wrong section length handed to a section reader.
    CHECK(!readSaveMetadata(*header, std::span(good).subspan(96, 3)).has_value());
}

namespace {

// A file of `f` with `thumbnail` spliced in as its thumbnail section, checksums and header sealed:
// a thumbnail the writer itself refuses to store.
std::vector<std::byte> withForeignThumbnail(const ContainerFixture& f, std::span<const std::byte> thumbnail)
{
    const std::vector<std::byte> plain = f.file();
    const std::size_t metaEnd = static_cast<std::size_t>(96 + getU64(plain, atMetadataLength));
    std::vector<std::byte> file(plain.begin(), plain.begin() + static_cast<std::ptrdiff_t>(metaEnd));
    file.insert(file.end(), thumbnail.begin(), thumbnail.end());
    file.insert(file.end(), plain.begin() + static_cast<std::ptrdiff_t>(metaEnd), plain.end());
    file[atFlags] = std::byte{1};
    putU64(file, atThumbnailOffset, metaEnd);
    putU64(file, atThumbnailLength, thumbnail.size());
    putU64(file, atSnapshotOffset, metaEnd + thumbnail.size());
    putU32(file, atThumbnailCrc, script::crc32(thumbnail));
    resealHeader(file);
    return file;
}

} // namespace

SCHUIMM_TEST(Container_SealedDamageInsideSectionsIsRefused)
{
    ContainerFixture f;
    // A thumbnail with valid CRCs that is not a PNG, or one larger than any thumbnail may be.
    // The writer stores neither (Container_TheWriterOnlyWritesWhatTheReaderAccepts).
    {
        const std::vector<std::byte> notPng(40, std::byte{0x42});
        CHECK(!writeSaveContainer(f.metadata, notPng, f.snapshot).has_value());
        auto image = readSaveThumbnail(withForeignThumbnail(f, notPng));
        CHECK(!image && image.error().code == ErrorCode::InvalidData);
        auto huge = Image::create({maxThumbnailSize + 1, 1});
        REQUIRE(huge.has_value());
        auto big = readSaveThumbnail(withForeignThumbnail(f, png(*huge)));
        CHECK(!big && big.error().message.contains("4097 x 1"));
    }
    // A metadata section that describes another game than its snapshot (CRCs resealed).
    {
        auto file = f.file();
        auto header = headerOf(file);
        REQUIRE(header.has_value());
        const auto last = static_cast<std::size_t>(header->metadata.offset + header->metadata.length - 1);
        file[last] ^= std::byte{0x01}; // The last byte of the media digest.
        putU32(file, atMetadataCrc, script::crc32(std::span(file).subspan(96, static_cast<std::size_t>(header->metadata.length))));
        resealHeader(file);
        CHECK(readSaveMetadata(file).has_value());
        auto snapshot = readSaveSnapshot(file);
        CHECK(!snapshot && snapshot.error().message.contains("does not match its metadata"));
    }
    // Metadata values a writer never produces.
    {
        ContainerFixture g;
        g.metadata.id = "con";
        CHECK(!writeSaveContainer(g.metadata, {}, g.snapshot).has_value());
        g.metadata.id = "ok";
        g.metadata.name = std::string(maxSaveNameBytes + 1, 'n');
        CHECK(!writeSaveContainer(g.metadata, {}, g.snapshot).has_value());
        g.metadata.name = "\xC0\x80";
        CHECK(!writeSaveContainer(g.metadata, {}, g.snapshot).has_value());
        g.metadata.name = "ok";
        g.metadata.playtimeNanoseconds = -1;
        CHECK(!writeSaveContainer(g.metadata, {}, g.snapshot).has_value());
        g.metadata.playtimeNanoseconds = g.snapshot.playtimeNanoseconds;
        g.metadata.compatibility.gameId = "other";
        CHECK(!writeSaveContainer(g.metadata, {}, g.snapshot).has_value());
    }
    (void)atThumbnailCrc;
}

SCHUIMM_TEST(Container_TheWriterOnlyWritesWhatTheReaderAccepts)
{
    ContainerFixture f;
    // Incompressible bytes: DEFLATE would make them larger, so they are stored as they are. (A
    // whole snapshot always has enough redundancy for DEFLATE; the rule is checked directly.)
    std::vector<std::byte> noise(std::size_t{1} << 16);
    std::uint32_t x = 2463534242u;
    for (std::byte& value : noise) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        value = static_cast<std::byte>(x >> 24);
    }
    REQUIRE(deflateBytes(noise)->size() > noise.size());
    auto section = storeSnapshot(noise, SaveCompression::Deflate);
    REQUIRE(section.has_value());
    CHECK(section->compression == SaveCompression::Stored);
    CHECK(section->bytes == noise);
    const std::vector<std::byte> zeros(4096);
    CHECK(storeSnapshot(zeros, SaveCompression::Deflate)->compression == SaveCompression::Deflate);
    CHECK(storeSnapshot(zeros, SaveCompression::Stored)->compression == SaveCompression::Stored);
    CHECK(headerOf(f.file())->compression == SaveCompression::Deflate);
    // A snapshot of noise pixels compresses barely; it reads back either way.
    ContainerFixture noisy;
    script::snapshot::ImageRecord pixels{.width = 256, .height = 256, .pixels = {}};
    pixels.pixels.resize(std::size_t{256} * 256 * 4);
    for (std::uint8_t& value : pixels.pixels) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        value = static_cast<std::uint8_t>(x >> 24);
    }
    noisy.snapshot.script.images.push_back(std::move(pixels));
    CHECK(headerOf(noisy.file(std::span<const std::byte>{}, SaveCompression::Stored))->compression == SaveCompression::Stored);

    // Every file the writer makes reads back completely: snapshots that compress and that do
    // not, without a thumbnail and with thumbnails at the limits.
    auto tiny = Image::create({1, 1});
    auto wide = Image::create({maxThumbnailSize, 1});
    REQUIRE(tiny.has_value());
    REQUIRE(wide.has_value());
    for (const ContainerFixture* fixture : {&f, &noisy}) {
        for (const std::vector<std::byte>& thumbnail : {std::vector<std::byte>{}, png(*tiny), png(*wide)}) {
            const std::vector<std::byte> file = fixture->file(thumbnail);
            CHECK(headerOf(file).has_value());
            CHECK(readSaveMetadata(file).has_value());
            CHECK(readSaveSnapshot(file).has_value());
            if (!thumbnail.empty()) CHECK(readSaveThumbnail(file).has_value());
        }
    }
    // A thumbnail the reader would refuse is not written.
    auto huge = Image::create({maxThumbnailSize + 1, 1});
    REQUIRE(huge.has_value());
    auto refused = writeSaveContainer(f.metadata, png(*huge), f.snapshot);
    CHECK(!refused && refused.error().code == ErrorCode::InvalidArgument && refused.error().message.contains("4097 x 1"));
}

SCHUIMM_TEST(Natives_AnExplicitThumbnailMustFitASave)
{
    WorldGame w;
    (void)w.joined();
    auto huge = Image::create({maxThumbnailSize + 1, 2});
    REQUIRE(huge.has_value());
    w.call("save_with", {script::Value::fromString("too_big"), script::Value::fromImage(std::make_shared<const Image>(std::move(*huge)))});
    w.frames(3, 0.1);
    const std::string refused = w.joined();
    CHECK(refused.contains("4097 x 2 pixels: at most 4096 x 4096")); // The caller's error; nothing resized.
    CHECK(!w.session->saves()->exists("too_big"));
    auto fits = Image::create({maxThumbnailSize, 2});
    REQUIRE(fits.has_value());
    w.call("save_with", {script::Value::fromString("fits"), script::Value::fromImage(std::make_shared<const Image>(std::move(*fits)))});
    w.frames(3, 0.1);
    CHECK(w.joined().contains("saved with True"));
    auto thumbnail = w.session->saves()->readThumbnail("fits");
    REQUIRE(thumbnail.has_value() && thumbnail->has_value());
    CHECK((**thumbnail).size() == (Extent2D{maxThumbnailSize, 2}));
}

SCHUIMM_TEST(Container_CompressedStreamsAreChecked)
{
    std::vector<std::byte> data(100'000);
    for (std::size_t i = 0; i < data.size(); ++i) data[i] = static_cast<std::byte>((i * 7) ^ (i >> 5));
    auto packed = deflateBytes(data);
    REQUIRE(packed.has_value());
    auto unpacked = inflateBytes(*packed, data.size());
    REQUIRE(unpacked.has_value());
    CHECK(*unpacked == data);
    const auto refused = [](const Result<std::vector<std::byte>>& r, const char* reason) {
        if (r) return false;
        if (!r.error().message.contains(reason)) std::fprintf(stderr, "refused otherwise: %s\n", r.error().message.c_str());
        return r.error().code == ErrorCode::InvalidData && r.error().message.contains(reason);
    };
    CHECK(refused(inflateBytes(*packed, data.size() - 1), "more than its declared size"));
    CHECK(refused(inflateBytes(*packed, data.size() + 1), "fewer bytes than declared"));
    CHECK(refused(inflateBytes(std::span(*packed).first(packed->size() / 2), data.size()), "truncated"));
    CHECK(refused(inflateBytes(std::span(*packed).first(packed->size() - 1), data.size()), "truncated"));
    auto trailing = *packed;
    trailing.push_back(std::byte{0});
    CHECK(refused(inflateBytes(trailing, data.size()), "after the compressed snapshot"));
    auto corrupt = *packed;
    corrupt[0] = std::byte{0x00}; // Not a zlib header.
    CHECK(refused(inflateBytes(corrupt, data.size()), "corrupt"));
    auto checksum = *packed;
    checksum.back() ^= std::byte{0xFF}; // The Adler-32 at the end.
    CHECK(refused(inflateBytes(checksum, data.size()), "corrupt"));
    CHECK(refused(inflateBytes(*packed, maxSaveSnapshotBytes + 1), "larger than any save"));
    // A bomb: 64 MiB of zeros in a few KiB, declared as 1 KiB; it stops at the declared size.
    {
        const std::vector<std::byte> zeros(64u << 20);
        auto bomb = deflateBytes(zeros);
        REQUIRE(bomb.has_value());
        CHECK(bomb->size() < 128u << 10);
        CHECK(refused(inflateBytes(*bomb, 1024), "more than its declared size"));
    }
    // An empty stream round-trips to nothing.
    auto empty = deflateBytes({});
    REQUIRE(empty.has_value());
    auto nothing = inflateBytes(*empty, 0);
    CHECK(nothing.has_value() && nothing->empty());
}

SCHUIMM_TEST(Container_SaveIdentifiers)
{
    for (const char* id : {"a", "slot_1", "quick-save", "autosave", "0", "con1", "comx", "com0", "lpt10", "console", "nul_"}) {
        if (!isValidSaveId(id)) std::fprintf(stderr, "refused: %s\n", id);
        CHECK(isValidSaveId(id));
    }
    CHECK(isValidSaveId(std::string(maxSaveIdLength, 'x')));
    for (const char* id : {"", "Slot", "a b", "a.sav", "../x", "a/b", "a\\b", "con", "prn", "aux", "nul", "com1", "com9", "lpt1", "lpt9",
                           "\xC3\xA9", ".", "slot\n"}) {
        if (isValidSaveId(id)) std::fprintf(stderr, "accepted: %s\n", id);
        CHECK(!isValidSaveId(id));
    }
    CHECK(!isValidSaveId(std::string(maxSaveIdLength + 1, 'x')));
}

// --- the save repository -----------------------------------------------------------------------------

namespace {

void removeTree(const std::string& directory)
{
    if (auto entries = fs::listDirectory(directory)) {
        for (const auto& entry : *entries) {
            const std::string path = path::join(directory, entry.name);
            auto info = fs::linkInfo(path);
            if (info && info->type == fs::FileType::Directory) {
                removeTree(path);
            } else {
                (void)fs::remove(path);
            }
        }
    }
    (void)fs::remove(directory);
}

// A fresh directory below the build tree for one test, removed with everything in it.
class ScratchDirectory {
public:
    explicit ScratchDirectory(const char* name)
        : path_(path::join(SCHUIMM_TEST_OUTPUT_DIR, concat("saves-", name, "-", std::chrono::steady_clock::now().time_since_epoch().count())))
    {
    }
    ~ScratchDirectory() { removeTree(path_); }
    ScratchDirectory(const ScratchDirectory&) = delete;
    ScratchDirectory& operator=(const ScratchDirectory&) = delete;
    [[nodiscard]] const std::string& path() const { return path_; }
    [[nodiscard]] std::string file(std::string_view name) const { return path::join(path_, name); }

private:
    std::string path_;
};

std::vector<std::string> namesIn(const std::string& directory)
{
    std::vector<std::string> names;
    if (auto entries = fs::listDirectory(directory)) {
        for (const auto& entry : *entries) names.push_back(entry.name);
    }
    return names;
}

std::vector<std::string> idsOf(const SaveCatalogue& catalogue)
{
    std::vector<std::string> ids;
    for (const auto& save : catalogue.saves) ids.push_back(save.id);
    return ids;
}

SaveMetadata metadataFor(const ContainerFixture& f, std::string id, std::int64_t timestamp, std::string name = "A save")
{
    SaveMetadata metadata = f.metadata;
    metadata.id = std::move(id);
    metadata.name = std::move(name);
    metadata.timestampNanoseconds = timestamp;
    return metadata;
}

} // namespace

SCHUIMM_TEST(Repository_WritesReadsListsAndDeletes)
{
    ContainerFixture f;
    ScratchDirectory scratch("basic");
    SaveRepository saves(path::join(scratch.path(), "Game/Saves")); // Created by the first write.
    CHECK(saves.list()->saves.empty());
    CHECK(!saves.exists("first"));
    const auto thumbnailPng = png(testThumbnail());
    REQUIRE(saves.write(metadataFor(f, "first", 100), thumbnailPng, f.snapshot).has_value());
    REQUIRE(saves.write(metadataFor(f, "second", 300), {}, f.snapshot).has_value());
    REQUIRE(saves.write(metadataFor(f, "b_same", 200), {}, f.snapshot).has_value());
    REQUIRE(saves.write(metadataFor(f, "a_same", 200), {}, f.snapshot).has_value());
    CHECK_EQ(saves.pathOf("first"), path::join(scratch.path(), "Game/Saves/first.sav"));
    CHECK(namesIn(saves.directory()) == (std::vector<std::string>{"a_same.sav", "b_same.sav", "first.sav", "second.sav"}));

    // Newest first, equal times by id.
    auto catalogue = saves.list();
    REQUIRE(catalogue.has_value());
    CHECK(idsOf(*catalogue) == (std::vector<std::string>{"second", "a_same", "b_same", "first"}));
    CHECK(catalogue->skipped.empty());

    CHECK(saves.exists("first"));
    CHECK(saves.readMetadata("first")->timestampNanoseconds == 100);
    CHECK(saves.readThumbnail("first").value().has_value());
    CHECK(!saves.readThumbnail("second").value().has_value()); // Saved without one.
    auto snapshot = saves.readSnapshot("second");
    REQUIRE(snapshot.has_value());
    CHECK(encodeSessionSnapshot(*snapshot) == encodeSessionSnapshot(f.snapshot));
    CHECK(saves.readMetadata("missing").error().code == ErrorCode::NotFound);
    CHECK(saves.readSnapshot("missing").error().code == ErrorCode::NotFound);

    // Overwriting replaces the whole save.
    REQUIRE(saves.write(metadataFor(f, "first", 400, "Renamed"), {}, f.snapshot).has_value());
    CHECK(saves.readMetadata("first")->name == "Renamed");
    CHECK(!saves.readThumbnail("first").value().has_value());
    CHECK(saves.list()->saves.front().id == "first");

    CHECK(*saves.remove("first"));
    CHECK(!*saves.remove("first"));
    CHECK(!saves.exists("first"));
    CHECK(saves.list()->saves.size() == 3);
}

SCHUIMM_TEST(Repository_RefusesInvalidIdentifiers)
{
    ContainerFixture f;
    ScratchDirectory scratch("ids");
    SaveRepository saves(scratch.path());
    for (const char* id : {"", "Slot", "../escape", "a/b", "nul", "com3", "x.sav"}) {
        CHECK(saves.write(metadataFor(f, id, 1), {}, f.snapshot).error().code == ErrorCode::InvalidArgument);
        CHECK(saves.readMetadata(id).error().code == ErrorCode::InvalidArgument);
        CHECK(saves.readSnapshot(id).error().code == ErrorCode::InvalidArgument);
        CHECK(saves.remove(id).error().code == ErrorCode::InvalidArgument);
        CHECK(!saves.exists(id));
    }
    CHECK(namesIn(scratch.path()).empty());
}

SCHUIMM_TEST(Repository_FailedWritesKeepTheOldSave)
{
    ContainerFixture f;
    ScratchDirectory scratch("failures");
    std::optional<fs::AtomicWriteStep> failing;
    SaveRepository::Hooks hooks;
    hooks.beforeWriteStep = [&](fs::AtomicWriteStep step) -> Status {
        if (failing == step) return makeError(ErrorCode::IoFailure, "injected");
        return {};
    };
    SaveRepository saves(scratch.path(), hooks);
    REQUIRE(saves.write(metadataFor(f, "slot", 1, "Old"), {}, f.snapshot).has_value());
    const auto old = fs::readFile(saves.pathOf("slot"));
    REQUIRE(old.has_value());
    for (const auto step : {fs::AtomicWriteStep::Create, fs::AtomicWriteStep::Write, fs::AtomicWriteStep::Flush, fs::AtomicWriteStep::Close,
                            fs::AtomicWriteStep::Verify, fs::AtomicWriteStep::Rename}) {
        failing = step;
        auto written = saves.write(metadataFor(f, "slot", 2, "New"), {}, f.snapshot);
        CHECK(!written.has_value() && written.error().message.contains("injected") && written.error().message.contains("save 'slot'"));
        CHECK(*fs::readFile(saves.pathOf("slot")) == *old);
        CHECK(namesIn(scratch.path()) == std::vector<std::string>{"slot.sav"});
    }
    failing = fs::AtomicWriteStep::SyncDirectory;
    auto written = saves.write(metadataFor(f, "slot", 2, "New"), {}, f.snapshot);
    REQUIRE(written.has_value());
    CHECK(written->durabilityWarning.has_value());
    CHECK(saves.readMetadata("slot")->name == "New");
#if !defined(_WIN32)
    // A directory the user may not write to (root ignores modes).
    failing.reset();
    if (::geteuid() != 0) {
        const auto current = *fs::readFile(saves.pathOf("slot"));
        REQUIRE(::chmod(scratch.path().c_str(), 0500) == 0);
        auto refused = saves.write(metadataFor(f, "slot", 3, "Blocked"), {}, f.snapshot);
        CHECK(!refused.has_value() && refused.error().code == ErrorCode::PermissionDenied);
        REQUIRE(::chmod(scratch.path().c_str(), 0700) == 0);
        CHECK(*fs::readFile(saves.pathOf("slot")) == current);
    }
#endif
}

SCHUIMM_TEST(Repository_CatalogueRules)
{
    ContainerFixture f;
    ScratchDirectory scratch("catalogue");
    SaveRepository saves(scratch.path());
    REQUIRE(saves.write(metadataFor(f, "good", 50), {}, f.snapshot).has_value());
    // A damaged snapshot and another snapshot encoding still list (and fail to load).
    REQUIRE(saves.write(metadataFor(f, "broken", 40), {}, f.snapshot).has_value());
    {
        auto bytes = *fs::readFile(saves.pathOf("broken"));
        bytes[bytes.size() - 5] ^= std::byte{0x20};
        REQUIRE(fs::writeFile(saves.pathOf("broken"), bytes).has_value());
        CHECK(saves.readSnapshot("broken").error().code == ErrorCode::InvalidData);
    }
    REQUIRE(saves.write(metadataFor(f, "older", 30), {}, f.snapshot).has_value());
    {
        auto bytes = *fs::readFile(saves.pathOf("older"));
        putU32(bytes, atEncoding, snapshotEncodingVersion + 1);
        resealHeader(bytes);
        REQUIRE(fs::writeFile(saves.pathOf("older"), bytes).has_value());
        CHECK(saves.readSnapshot("older").error().code == ErrorCode::Incompatible);
    }
    // Skipped quietly: names that are not <id>.sav, temporary files, directories named like saves.
    REQUIRE(fs::writeFile(scratch.file("notes.txt"), bytesOf("x")).has_value());
    REQUIRE(fs::writeFile(scratch.file("Upper.sav"), bytesOf("x")).has_value());
    REQUIRE(fs::writeFile(scratch.file(".good.sav.tmp-abc123"), bytesOf("x")).has_value());
    REQUIRE(fs::createDirectory(scratch.file("folder.sav")).has_value());
    // Skipped with a reason: unreadable metadata, a file holding another id.
    REQUIRE(fs::writeFile(scratch.file("junk.sav"), bytesOf("not a save at all")).has_value());
    REQUIRE(fs::writeFile(scratch.file("moved.sav"), *fs::readFile(saves.pathOf("good"))).has_value());
#if !defined(_WIN32)
    // A link, even to a valid save.
    REQUIRE(::symlink(saves.pathOf("good").c_str(), scratch.file("linked.sav").c_str()) == 0);
#endif
    auto catalogue = saves.list();
    REQUIRE(catalogue.has_value());
    CHECK(idsOf(*catalogue) == (std::vector<std::string>{"good", "broken", "older"}));
    std::string skipped;
    for (const auto& error : catalogue->skipped) skipped += error.message + "\n";
#if !defined(_WIN32)
    CHECK_EQ(catalogue->skipped.size(), std::size_t{4});
    CHECK(skipped.contains("save 'linked'"));
#else
    CHECK_EQ(catalogue->skipped.size(), std::size_t{3});
#endif
    CHECK(skipped.contains("save 'folder'"));
    CHECK(skipped.contains("save 'junk'"));
    CHECK(skipped.contains("holds the save 'good'"));
}

SCHUIMM_TEST(Repository_DeletionRules)
{
    ContainerFixture f;
    ScratchDirectory scratch("delete");
    SaveRepository saves(path::join(scratch.path(), "Saves"));
    CHECK(!*saves.remove("never")); // Not even a directory yet.
    REQUIRE(saves.write(metadataFor(f, "keep", 1), {}, f.snapshot).has_value());
    // A directory named like a save is refused and kept.
    REQUIRE(fs::createDirectory(saves.pathOf("folder")).has_value());
    CHECK(saves.remove("folder").error().code == ErrorCode::InvalidArgument);
    CHECK(fs::linkInfo(saves.pathOf("folder"))->type == fs::FileType::Directory);
    // A damaged file is deleted without being read.
    REQUIRE(fs::writeFile(saves.pathOf("garbage"), bytesOf("garbage")).has_value());
    CHECK(*saves.remove("garbage"));
#if !defined(_WIN32)
    // A link to a file outside the directory: refused for every operation; the target stays.
    const std::string outside = scratch.file("outside.sav");
    REQUIRE(fs::writeFile(outside, *fs::readFile(saves.pathOf("keep"))).has_value());
    REQUIRE(::symlink(outside.c_str(), saves.pathOf("evil").c_str()) == 0);
    CHECK(saves.remove("evil").error().code == ErrorCode::InvalidArgument);
    CHECK(saves.readMetadata("evil").error().code == ErrorCode::InvalidArgument);
    CHECK(saves.readSnapshot("evil").error().code == ErrorCode::InvalidArgument);
    CHECK(!saves.exists("evil"));
    CHECK(saves.write(metadataFor(f, "evil", 2), {}, f.snapshot).error().code == ErrorCode::InvalidArgument);
    CHECK(fs::fileInfo(outside).has_value());
    CHECK(*fs::readFile(outside) == *fs::readFile(saves.pathOf("keep")));
#endif
    CHECK(saves.exists("keep"));
}

SCHUIMM_TEST(Repository_DefaultDirectory)
{
    auto base = fs::userDataDirectory();
    REQUIRE(base.has_value());
    auto directory = SaveRepository::defaultDirectory("ActorDemo");
    REQUIRE(directory.has_value());
    CHECK_EQ(*directory, path::join(*base, "ActorDemo/Saves"));
    for (const char* id : {"CON", "nul", "Lpt1", "", "with space"}) {
        CHECK(SaveRepository::defaultDirectory(id).error().code == ErrorCode::InvalidArgument);
    }
    CHECK(!SaveRepository::defaultDirectory(std::string(65, 'g')).has_value());
}

// --- saving and loading during play (GameSession) -----------------------------------------------------

namespace {

using script::Value;

void start(WorldGame& w, std::string_view function, std::initializer_list<std::string_view> arguments = {})
{
    std::vector<Value> values;
    for (const std::string_view argument : arguments) values.push_back(Value::fromString(std::string(argument)));
    w.call(function, std::move(values));
}

// Frames until `done` (at most `limit`); how many it took.
int framesUntil(WorldGame& w, const std::function<bool()>& done, int limit = 40)
{
    for (int i = 1; i <= limit; ++i) {
        w.frames(1, 0.1);
        if (done()) return i;
    }
    return -1;
}

bool noLifecycleHandlers(const std::string& output)
{
    for (const char* handler : {"start_game", " init", " ready", " exit"}) {
        if (output.contains(handler)) return false;
    }
    return true;
}

} // namespace

SCHUIMM_TEST(Persist_SaveContinuesWithTrueAndTheLoadedGameDoesToo)
{
    WorldGame w;
    (void)w.joined();
    start(w, "save_here", {"one"});
    w.frames(1, 0.1); // The request.
    CHECK(!w.session->saves()->exists("one"));
    const int discarded = w.discarded;
    w.frames(1, 0.1); // Saved at the boundary; the caller hears True in the same frame.
    CHECK_EQ(w.discarded, discarded + 1);
    CHECK(w.joined().contains("saved one True 1"));
    auto metadata = w.session->saves()->readMetadata("one");
    REQUIRE(metadata.has_value());
    CHECK(metadata->name == "one");
    CHECK(metadata->playtimeNanoseconds > 0);
    CHECK(metadata->compatibility == w.session->snapshotCompatibility());
    // Headless: nothing is drawn, so the save has no thumbnail.
    CHECK(!w.session->saves()->readThumbnail("one").value().has_value());

    w.frames(5, 0.1);
    start(w, "load_here", {"one"});
    w.frames(1, 0.1);
    CHECK(w.joined().contains("loading one"));
    w.frames(1, 0.1); // Loaded: the restored game continues at the next update.
    CHECK_EQ(w.discarded, discarded + 2);
    w.frames(1, 0.1);
    const std::string after = w.joined();
    CHECK(after.contains("saved one True 1"));    // The save's continuation, once more.
    CHECK(!after.contains("loaded one"));         // A load that works never returns.
    CHECK(noLifecycleHandlers(after));
    CHECK_EQ(w.global("saves"), std::int64_t{1});
    // The continuation did not save again.
    CHECK(w.session->saves()->readMetadata("one")->timestampNanoseconds == metadata->timestampNanoseconds);
    CHECK(w.errors.empty());
}

SCHUIMM_TEST(Persist_FailuresReturnFalseAndKeepTheGame)
{
    WorldGame w;
    REQUIRE(fs::writeFile(w.saveDirectory, bytesOf("a file where the directory should be")).has_value());
    (void)w.joined();
    const std::int64_t handlers = w.global("handlers");
    start(w, "save_here", {"one"});
    w.frames(2, 0.1);
    const std::string failed = w.joined();
    CHECK(failed.contains("saved one False 1"));
    CHECK(failed.contains("save error: Could not save 'one': "));
    CHECK(!w.session->failure().has_value());
    start(w, "load_here", {"one"});
    w.frames(3, 0.1);
    const std::string output = w.joined();
    CHECK(output.contains("loaded one False"));
    CHECK(noLifecycleHandlers(output));
    CHECK_EQ(w.global("handlers"), handlers);
    CHECK(w.runtime().context().findRoom(w.runtime().context().currentRoom())->id == "kitchen");
    // A save that is not there.
    WorldGame v;
    (void)v.joined();
    start(v, "load_here", {"never"});
    v.frames(3, 0.1);
    const std::string never = v.joined();
    CHECK(never.contains("loaded never False"));
    CHECK(never.contains("load error: There is no save 'never'."));
}

SCHUIMM_TEST(Persist_OneSaveAndOneLoadAtATime)
{
    WorldGame w;
    (void)w.joined();
    w.call("save_twice");
    w.frames(2, 0.1); // The spawned savers run at the next update.
    const std::string busy = w.joined();
    CHECK(busy.contains("saved second False 2")); // At once: the first is waiting.
    CHECK(busy.contains("save error: Another save is already in progress."));
    w.frames(1, 0.1);
    CHECK(w.joined().contains("saved first True 2"));
    CHECK(!w.session->saves()->exists("second"));
    w.call("load_twice");
    w.frames(4, 0.1);
    const std::string output = w.joined();
    CHECK(output.contains("loaded two False"));
    CHECK(output.contains("loaded one False"));
    CHECK(output.find("loaded two False") < output.find("loaded one False"));
}

SCHUIMM_TEST(Persist_TheSaveBelongsToTheSession)
{
    // A cancelled caller: the save still happens; the loaded game has no caller to continue.
    WorldGame w;
    (void)w.joined();
    auto handle = w.runtime().start("save_here", {Value::fromString("gone")});
    REQUIRE(handle.has_value());
    w.frames(1, 0.1);
    CHECK(w.host.cancel(*handle));
    w.frames(2, 0.1);
    CHECK(w.session->saves()->exists("gone"));
    CHECK(!w.joined().contains("saved gone"));
    start(w, "load_here", {"gone"});
    w.frames(4, 0.1);
    CHECK(!w.joined().contains("saved gone"));
    CHECK(w.errors.empty());

    // A caller that belongs to the room, which a room change destroys before the save.
    WorldGame v;
    (void)v.joined();
    REQUIRE(v.runtime().dispatchObject("mug", "stash").has_value());
    v.call("leave");
    CHECK(framesUntil(v, [&] { return v.session->saves()->exists("mug"); }) > 0);
    CHECK(!v.joined().contains("stashed"));
    start(v, "load_here", {"mug"});
    v.frames(4, 0.1);
    const std::string loaded = v.joined();
    CHECK(!loaded.contains("stashed"));
    CHECK(v.runtime().context().findRoom(v.runtime().context().currentRoom())->id == "garden");
    CHECK(v.errors.empty());
}

SCHUIMM_TEST(Persist_ASaveWithAnImpossibleWalkIsRefused)
{
    // A save file whose snapshot is well formed but holds a walk the engine never makes: the
    // cook's approach (an interaction's walk) turned into a forced straight line.
    WorldGame w;
    (void)w.joined();
    w.call("act");
    w.frames(22, 0.1); // The cook approaches the fan.
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(!snapshot->operations.walks.empty());
    REQUIRE(snapshot->operations.walks[0].playerInteraction);
    room::ActorInstance::State& cook = snapshot->world.room->actors[snapshot->operations.walks[0].actor.id].state;
    REQUIRE(cook.movement.status == room::MovementStatus::Moving);
    cook.movement.mode = room::MovementMode::Forced;
    cook.movement.requested = cook.movement.resolved;
    cook.movement.path = {cook.position, cook.movement.resolved};
    cook.movement.nextWaypoint = 1;
    cook.movement.travelled = 0.0;
    SaveMetadata metadata;
    metadata.id = "forced";
    metadata.name = "A forced approach";
    metadata.timestampNanoseconds = 1'765'000'000'000'000'000;
    metadata.playtimeNanoseconds = snapshot->playtimeNanoseconds;
    metadata.compatibility = snapshot->compatibility;
    REQUIRE(w.session->saves()->write(metadata, {}, *snapshot).has_value());

    const room::ActorInstance* walker = w.runtime().activeRoom()->actor("cook");
    REQUIRE(walker != nullptr);
    const Vec2 before = walker->position();
    const room::MovementRequestId request = walker->movement().request;
    (void)w.joined();
    start(w, "load_here", {"forced"});
    w.frames(3, 0.1);
    const std::string text = w.joined();
    if (!text.contains("loaded forced False")) std::fprintf(stderr, "%s", text.c_str());
    CHECK(text.contains("loaded forced False"));
    CHECK(text.contains("load error: "));
    // The running game is untouched by the refused load (and goes on walking).
    walker = w.runtime().activeRoom()->actor("cook");
    REQUIRE(walker != nullptr);
    CHECK(walker->movement().request == request);
    CHECK(walker->movement().mode == room::MovementMode::Navigated);
    CHECK(walker->position() != before); // It walked on in this frame.
    CHECK(!w.session->failure().has_value());
}

SCHUIMM_TEST(Persist_ContinuationsOfNestedSpawnedAndFrozenCallers)
{
    WorldGame w;
    (void)w.joined();
    start(w, "save_deeply", {"deep"});
    w.frames(2, 0.1);
    CHECK(w.joined().contains("deep True 10"));
    start(w, "save_spawned", {"spawned"});
    CHECK(framesUntil(w, [&] { return w.session->saves()->exists("spawned"); }) > 0);
    CHECK(w.joined().contains("spawned a save"));
    // Saving while the game is paused works; a frozen caller hears the outcome when it may run.
    start(w, "save_here", {"paused"});
    w.call("hold_still");
    w.frames(2, 0.1);
    CHECK(w.session->saves()->exists("paused"));
    CHECK(!w.joined().contains("saved paused"));
    w.runtime().context().setGamePaused(false);
    w.frames(1, 0.1);
    CHECK(w.joined().contains("saved paused True"));

    // Each continues after a load: through the nested call, and unpaused (a loaded game is).
    start(w, "load_here", {"deep"});
    w.frames(3, 0.1);
    CHECK(w.joined().contains("deep True 10"));
    start(w, "load_here", {"spawned"});
    w.frames(3, 0.1);
    CHECK(w.errors.empty());
    (void)w.joined();
    start(w, "load_here", {"paused"});
    w.frames(3, 0.1);
    CHECK(!w.runtime().context().isGamePaused());
    CHECK(w.joined().contains("saved paused True"));
    CHECK(w.errors.empty());
}

SCHUIMM_TEST(Persist_SavesWaitForASafeMoment)
{
    // A room transition: the save waits until the new room is entered and shows it.
    WorldGame w;
    (void)w.joined();
    start(w, "save_and_leave", {"trip"});
    const int waited = framesUntil(w, [&] { return w.session->saves()->exists("trip"); });
    CHECK(waited > 2);
    CHECK(w.joined().contains("saved trip True 1"));
    start(w, "load_here", {"trip"});
    w.frames(3, 0.1);
    CHECK(w.runtime().context().findRoom(w.runtime().context().currentRoom())->id == "garden");
    CHECK(noLifecycleHandlers(w.joined()));

    // A capture_thumbnail() waiting for a frame (none is drawn headless): the save waits, and an
    // ordinary capture is refused, since the waiting save has no record.
    WorldGame v;
    (void)v.joined();
    v.call("thumbnail");
    start(v, "save_here", {"later"});
    v.frames(3, 0.1);
    CHECK(!v.session->saves()->exists("later"));
    auto refused = v.session->captureSnapshot();
    CHECK(!refused && refused.error().message.contains("waiting to be saved"));
    auto frame = Image::create({16, 9});
    REQUIRE(frame.has_value());
    v.runtime().context().completeCaptures(*frame);
    v.frames(2, 0.1);
    CHECK(v.session->saves()->exists("later"));
    CHECK(v.joined().contains("saved later True 1"));
    CHECK(v.session->captureSnapshot().has_value());

    // An explicit thumbnail is the save's.
    start(v, "save_picture", {"pictured"});
    v.frames(1, 0.1);
    v.runtime().context().completeCaptures(*frame);
    v.frames(3, 0.1);
    CHECK(v.joined().contains("saved picture True"));
    auto thumbnail = v.session->saves()->readThumbnail("pictured");
    REQUIRE((thumbnail.has_value() && thumbnail->has_value()));
    CHECK((*thumbnail)->size() == (Extent2D{8, 5})); // 16 x 9 fitted in 8 x 6, as captured: not fitted again.
    CHECK(v.session->saves()->readMetadata("pictured")->name == "Pictured");
}

SCHUIMM_TEST(Persist_QuitRestartLoadSave)
{
    {
        WorldGame w;
        start(w, "save_and_quit", {"q"});
        w.frames(3, 0.1);
        CHECK(w.session->quitRequested());
        CHECK(!w.session->saves()->exists("q"));
    }
    {
        WorldGame w;
        (void)w.joined();
        start(w, "save_and_restart", {"r"});
        w.frames(3, 0.1);
        CHECK_EQ(w.session->restarts(), std::uint32_t{1});
        CHECK(!w.session->saves()->exists("r"));
        CHECK(w.joined().contains("start_game"));
    }
    WorldGame w;
    (void)w.joined();
    start(w, "save_here", {"base"});
    w.frames(2, 0.1);
    REQUIRE(w.session->saves()->exists("base"));
    (void)w.joined();
    // A load that fails first, then the waiting save.
    start(w, "save_and_load", {"kept", "missing"});
    w.frames(5, 0.1); // Spawned at the next update, carried out at the one after.
    std::string output = w.joined();
    CHECK(output.contains("loaded missing False"));
    CHECK(output.contains("saved kept True"));
    // A load that works replaces the game with the save still waiting in it.
    start(w, "save_and_load", {"dropped", "base"});
    w.frames(5, 0.1);
    CHECK(!w.session->saves()->exists("dropped"));
    output = w.joined();
    CHECK(output.contains("saved base True 1"));
    CHECK(!output.contains("saved dropped"));
    // A restart wins over a load.
    start(w, "load_and_restart", {"base"});
    w.frames(5, 0.1);
    output = w.joined();
    CHECK(output.contains("start_game"));
    CHECK(!output.contains("saved base"));
    CHECK_EQ(w.session->restarts(), std::uint32_t{1});
}

SCHUIMM_TEST(Persist_ArgumentsAreChecked)
{
    WorldGame w;
    (void)w.joined();
    start(w, "save_here", {"Not An Id"});
    w.frames(1, 0.1);
    CHECK(w.joined().contains("is not a save id"));
    start(w, "load_here", {"con"});
    w.frames(1, 0.1);
    CHECK(w.joined().contains("is not a save id"));
    start(w, "save_named", {"named", std::string(300, 'n')});
    w.frames(1, 0.1);
    CHECK(w.joined().contains("at most 256"));
    start(w, "save_named", {"named", "In de keuken \xE2\x80\x94 ochtend"});
    w.frames(2, 0.1);
    CHECK(w.joined().contains("saved named True"));
    CHECK(w.session->saves()->readMetadata("named")->name == "In de keuken \xE2\x80\x94 ochtend");
    for (const char* function : {"delete_here", "save_facts", "report_error"}) {
        if (std::string_view(function) == "report_error") continue; // Takes no id.
        start(w, function, {"../escape"});
        w.frames(1, 0.1);
        CHECK(w.joined().contains("is not a save id"));
    }
}


// --- Stage E: the immediate natives and get_save_error() ------------------------------------------

namespace {

const room::RoomObject* objectNamed(WorldGame& w, std::string_view id)
{
    for (const room::RoomObject& object : w.runtime().activeRoom()->objects()) {
        if (object.id() == id) return &object;
    }
    return nullptr;
}

// The size of the image the object shows instead of its artwork, if any.
std::optional<Extent2D> shownImageSize(const room::RoomObject& object)
{
    const room::ImageOverride* shown = object.imageOverride();
    if (shown == nullptr) return std::nullopt;
    const Image* image = shown->image.get();
    if (image == nullptr) return std::nullopt;
    return image->size();
}

std::string displayed(double value) { return script::toDisplayString(script::Value::fromFloat(value)); }

} // namespace

SCHUIMM_TEST(Natives_AnswerFromTheMetadataOrFailNeutrally)
{
    WorldGame w;
    (void)w.joined();
    start(w, "save_picture", {"facts"});
    w.frames(1, 0.1);
    auto frame = Image::create({16, 9});
    REQUIRE(frame.has_value());
    w.runtime().context().completeCaptures(*frame); // Headless: the frame capture_thumbnail() waits for.
    REQUIRE(framesUntil(w, [&] { return w.session->saves()->exists("facts"); }) > 0);
    w.frames(2, 0.1);
    auto metadata = w.session->saves()->readMetadata("facts");
    REQUIRE(metadata.has_value());
    (void)w.joined();
    start(w, "save_facts", {"facts"});
    w.frames(1, 0.1);
    std::string facts = w.joined();
    CHECK(facts.contains("has True []"));
    CHECK(facts.contains("name [Pictured] []"));
    CHECK(facts.contains(concat("timestamp ", metadata->timestampNanoseconds / 1'000'000'000, "\n")));
    CHECK(facts.contains(concat("playtime ", displayed(static_cast<double>(metadata->playtimeNanoseconds) / 1e9), "\n")));
    CHECK(facts.contains("thumbnail True []"));
    CHECK(facts.contains("shown True []"));
    // YYYY-MM-DD HH:MM, local time.
    const std::size_t date = facts.find("date [");
    REQUIRE(date != std::string::npos);
    const std::string shown = facts.substr(date + 6, 17);
    CHECK(shown.size() == 17 && shown[4] == '-' && shown[7] == '-' && shown[10] == ' ' && shown[13] == ':' && shown[16] == ']');
    const room::RoomObject* mug = objectNamed(w, "mug");
    REQUIRE(mug != nullptr);
    CHECK(shownImageSize(*mug) == std::optional<Extent2D>(Extent2D{8, 5}));

    // Without a thumbnail: None and False, and the mug keeps what it shows.
    start(w, "save_here", {"plain"});
    REQUIRE(framesUntil(w, [&] { return w.session->saves()->exists("plain"); }) > 0);
    w.frames(2, 0.1);
    (void)w.joined();
    start(w, "save_facts", {"plain"});
    w.frames(1, 0.1);
    facts = w.joined();
    CHECK(facts.contains("has True []"));
    CHECK(facts.contains("name [plain] []"));
    CHECK(facts.contains("thumbnail False [The save 'plain' has no thumbnail.]"));
    CHECK(facts.contains("shown False [The save 'plain' has no thumbnail.]"));
    CHECK(shownImageSize(*mug) == std::optional<Extent2D>(Extent2D{8, 5}));

    // A save that is not there: every neutral value. Not being there is an answer for has_save().
    start(w, "save_facts", {"absent"});
    w.frames(1, 0.1);
    facts = w.joined();
    CHECK(facts.contains("has False []"));
    CHECK(facts.contains("name [] [There is no save 'absent'.]"));
    CHECK(facts.contains("date []"));
    CHECK(facts.contains("timestamp 0\n"));
    CHECK(facts.contains(concat("playtime ", displayed(0.0), "\n")));
    CHECK(facts.contains("thumbnail False [There is no save 'absent'.]"));
    CHECK(facts.contains("shown False [There is no save 'absent'.]"));

    // A damaged file: not recognised, not listed, but deletable.
    REQUIRE(fs::writeFile(path::join(w.saveDirectory, "broken.sav"), bytesOf("not a save at all")).has_value());
    start(w, "save_facts", {"broken"});
    w.frames(1, 0.1);
    facts = w.joined();
    CHECK(facts.contains("has False [The save 'broken' is damaged.]"));
    CHECK(facts.contains("name [] [The save 'broken' is damaged.]"));

    // get_saves(): newest first, a new array each time.
    w.call("list_saves");
    w.frames(1, 0.1);
    CHECK(w.joined().contains("saves plain facts []"));

    start(w, "delete_here", {"plain"});
    start(w, "delete_here", {"broken"});
    w.frames(1, 0.1);
    start(w, "delete_here", {"plain"});
    w.frames(1, 0.1);
    const std::string deleted = w.joined();
    CHECK(deleted.contains("deleted plain True []"));
    CHECK(deleted.contains("deleted broken True []"));
    CHECK(deleted.contains("deleted plain False [There is no save 'plain'.]"));
    CHECK(!w.session->saves()->exists("plain"));
    CHECK(!w.session->saves()->exists("broken"));

    // A directory that cannot be listed: an empty array and the reason.
    WorldGame u;
    REQUIRE(fs::writeFile(u.saveDirectory, bytesOf("a file where the directory should be")).has_value());
    (void)u.joined();
    u.call("list_saves");
    u.frames(1, 0.1);
    const std::string listed = u.joined();
    CHECK(listed.contains("saves [Could not list the saves: "));
}

SCHUIMM_TEST(Natives_ErrorsBelongToTheirCoroutine)
{
    WorldGame w;
    (void)w.joined();
    const std::string missing = "[There is no save 'missing'.]";
    w.call("errors_apart");
    w.frames(4, 0.1);
    const std::string output = w.joined();
    CHECK(output.contains("nested " + missing)); // A function call shares its caller's error.
    CHECK(output.contains("again " + missing));  // Reading it does not clear it, nor do other natives.
    CHECK(output.contains("spawned []"));         // A spawned coroutine has its own.
    CHECK(output.contains("later " + missing));
    CHECK(output.contains("cleared []")); // An operation that worked.

    // A coroutine that ended with an error leaves nothing behind for the next one.
    start(w, "delete_here", {"missing"});
    w.frames(1, 0.1);
    CHECK(w.joined().contains("deleted missing False " + missing));
    start(w, "report_error", {"fresh"});
    w.frames(1, 0.1);
    CHECK(w.joined().contains("fresh []"));
    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    CHECK(snapshot->operations.saveErrors.empty());
}

SCHUIMM_TEST(Natives_ErrorsAreSavedAndLoadedWithTheirCoroutine)
{
    WorldGame w;
    (void)w.joined();
    w.call("attempt_load");
    w.frames(3, 0.1); // The load fails at the boundary; its caller waits.
    start(w, "fail_then_save", {"during"});
    REQUIRE(framesUntil(w, [&] { return w.joined().contains("continued True []"); }, 10) > 0);

    auto snapshot = w.session->captureSnapshot();
    REQUIRE(snapshot.has_value());
    REQUIRE(snapshot->operations.saveErrors.size() == 1u);
    CHECK(snapshot->operations.saveErrors[0].message == "There is no save 'slot_missing'.");
    auto decoded = decodeSessionSnapshot(encodeSessionSnapshot(*snapshot));
    REQUIRE(decoded.has_value());
    REQUIRE(decoded->operations.saveErrors.size() == 1u);
    CHECK(decoded->operations.saveErrors[0].coroutine == snapshot->operations.saveErrors[0].coroutine);
    CHECK(decoded->operations.saveErrors[0].message == snapshot->operations.saveErrors[0].message);
    CHECK(w.session->validateSnapshot(*decoded).has_value());
    const auto rejected = [&](const std::function<void(SessionSnapshot&)>& corrupt) {
        SessionSnapshot copy = *snapshot;
        corrupt(copy);
        const Status status = w.session->validateSnapshot(copy);
        return !status && status.error().message.contains("save error");
    };
    CHECK(rejected([](SessionSnapshot& s) { s.operations.saveErrors.push_back(s.operations.saveErrors[0]); }));
    CHECK(rejected([](SessionSnapshot& s) { s.operations.saveErrors[0].message.clear(); }));
    CHECK(rejected([](SessionSnapshot& s) { s.operations.saveErrors[0].message = std::string(2000, 'x'); }));
    CHECK(rejected([](SessionSnapshot& s) {
        s.script.staleCoroutines = 1;
        s.operations.saveErrors[0].coroutine = snap::Reference::stale(snap::Domain::Coroutine, 0);
    }));

    // Another game loads the save: the waiting caller still knows why its load failed, and the
    // save's own caller continues without the error it had before saving.
    WorldGame v(nullptr, w.saveDirectory);
    (void)v.joined();
    start(v, "load_here", {"during"});
    v.frames(30, 0.1);
    const std::string loaded = v.joined();
    CHECK(loaded.contains("continued True []"));
    CHECK(loaded.contains("attempt False [There is no save 'slot_missing'.]"));
}

// --- Stage F: saves across a relaunch, rejected files, time ----------------------------------------

namespace {

// Path B of the persistent continuation (SaveFiles.md, "Tests"): the game runs `k` frames of
// `scene` and the host writes it to disk; every object of that game is destroyed; a new game
// built from scratch loads the file and runs the remaining frames.
std::vector<std::string> continuedFromDisk(const std::function<void(WorldGame&)>& scene, int k, int frames,
                                           const std::string& directory)
{
    {
        WorldGame w(nullptr, directory);
        (void)w.joined();
        scene(w);
        (void)trace(w, k);
        const Status written = w.session->writeSave("disk", "Disk");
        if (!written) std::fprintf(stderr, "frame %d: %s\n", k, written.error().message.c_str());
        REQUIRE(written.has_value());
    }
    WorldGame v(nullptr, directory);
    (void)v.joined();
    const Status loaded = v.session->loadSave("disk");
    if (!loaded) std::fprintf(stderr, "frame %d: %s\n", k, loaded.error().message.c_str());
    REQUIRE(loaded.has_value());
    CHECK_EQ(v.joined(), std::string()); // No lifecycle handler ran.
    return trace(v, frames - k);
}

// Path A (straight) against path B after every frame.
void expectTheSameContinuation(const char* name, const std::function<void(WorldGame&)>& scene, int frames)
{
    std::vector<std::string> straight;
    {
        WorldGame w;
        (void)w.joined();
        scene(w);
        straight = trace(w, frames);
    }
    ScratchDirectory directory(name);
    for (int k = 1; k < frames; ++k) {
        const std::vector<std::string> after = continuedFromDisk(scene, k, frames, directory.path());
        REQUIRE(after.size() == static_cast<std::size_t>(frames - k));
        for (std::size_t i = 0; i < after.size(); ++i) {
            if (after[i] != straight[static_cast<std::size_t>(k) + i]) {
                std::fprintf(stderr, "%s, saved after frame %d, frame %zu differs:\n--- straight\n%s--- loaded\n%s", name, k,
                             static_cast<std::size_t>(k) + i, straight[static_cast<std::size_t>(k) + i].c_str(), after[i].c_str());
                CHECK(false);
                break;
            }
        }
    }
}

} // namespace

SCHUIMM_TEST(Disk_OperationsContinueAfterARelaunch)
{
    // Walks, interactions and their handlers, playbacks, speech, room and interface fades.
    expectTheSameContinuation("act", [](WorldGame& w) { w.call("act"); }, actFrames);
    expectTheSameContinuation("change-minds", [](WorldGame& w) { w.call("change_minds"); }, 30);
}

SCHUIMM_TEST(Disk_AudioAndChangedWorldsContinueAfterARelaunch)
{
    // Simulated sounds, waits on them and a music crossfade.
    expectTheSameContinuation("noise", [](WorldGame& w) { w.call("noise"); }, noiseFrames);
    // Changed entities, a shared image and array, the inventory, interfaces, the cursor and
    // coroutines suspended in the session, a room, an actor, an object and an interface.
    expectTheSameContinuation("prepared", [](WorldGame& w) { w.prepare(); }, 12);
}

SCHUIMM_TEST(Disk_AnotherBuildIsRefusedBeforeItsSnapshotIsRead)
{
    WorldGame w;
    (void)w.joined();
    REQUIRE(w.session->writeSave("good", "Good").has_value());
    // A save of another build of the game (another compiled program), whose snapshot section is
    // also damaged: the load must refuse it for the build, from the metadata alone.
    auto snapshot = w.session->saves()->readSnapshot("good");
    REQUIRE(snapshot.has_value());
    SaveMetadata other = w.session->saves()->readMetadata("good").value();
    other.id = "other";
    other.compatibility.program[0] ^= 1;
    snapshot->compatibility = other.compatibility;
    REQUIRE(w.session->saves()->write(other, {}, *snapshot).has_value());
    auto bytes = fs::readFile(w.session->saves()->pathOf("other"));
    REQUIRE(bytes.has_value());
    auto header = readSaveHeader(*bytes, bytes->size());
    REQUIRE(header.has_value());
    (*bytes)[static_cast<std::size_t>(header->snapshot.offset + header->snapshot.length / 2)] ^= std::byte{0x5A};
    REQUIRE(fs::writeFile(w.session->saves()->pathOf("other"), *bytes).has_value());
    // The repository on its own reads the snapshot and finds the damage...
    auto damaged = w.session->saves()->readSnapshot("other");
    CHECK(!damaged && damaged.error().code == ErrorCode::InvalidData);
    // ...the game's load stops at the metadata.
    const std::string before = describe(w);
    const Status status = w.session->loadSave("other");
    REQUIRE(!status.has_value());
    CHECK(status.error().code == ErrorCode::Incompatible);
    CHECK(status.error().message.contains("compiled program"));
    CHECK_EQ(describe(w), before);
    auto direct = w.session->saves()->readSnapshot("other", w.session->snapshotCompatibility());
    CHECK(!direct && direct.error().code == ErrorCode::Incompatible);
    // A save of this build still loads through the same path.
    CHECK(w.session->saves()->readSnapshot("good", w.session->snapshotCompatibility()).has_value());
}

SCHUIMM_TEST(Disk_RejectedFilesLeaveTheGameAsItWas)
{
    WorldGame w;
    (void)w.joined();
    w.prepare();
    (void)w.joined();
    REQUIRE(w.session->writeSave("good", "Good").has_value());
    auto bytes = fs::readFile(w.session->saves()->pathOf("good"));
    REQUIRE(bytes.has_value());
    auto header = readSaveHeader(*bytes, bytes->size());
    REQUIRE(header.has_value());
    // Damaged in the snapshot, cut short, and made by another version of the game.
    std::vector<std::byte> damaged = *bytes;
    damaged[static_cast<std::size_t>(header->snapshot.offset + header->snapshot.length / 2)] ^= std::byte{0x5A};
    REQUIRE(fs::writeFile(w.session->saves()->pathOf("damaged"), damaged).has_value());
    REQUIRE(fs::writeFile(w.session->saves()->pathOf("cut"), std::span(*bytes).first(bytes->size() - 40)).has_value());
    auto snapshot = w.session->saves()->readSnapshot("good");
    REQUIRE(snapshot.has_value());
    SaveMetadata other = w.session->saves()->readMetadata("good").value();
    other.id = "other";
    other.compatibility.program[0] ^= 1;
    snapshot->compatibility = other.compatibility;
    REQUIRE(w.session->saves()->write(other, {}, *snapshot).has_value());

    for (const char* id : {"damaged", "cut", "other", "absent"}) {
        const std::string before = describe(w);
        const std::int64_t playtime = w.session->playtimeNanoseconds();
        const std::int64_t ticks = w.global("ticks");
        const Status status = w.session->loadSave(id);
        CHECK(!status.has_value());
        CHECK(!w.session->failure().has_value());
        CHECK_EQ(describe(w), before);
        CHECK_EQ(w.session->playtimeNanoseconds(), playtime);
        // The game goes on as before: its coroutines run, its clock advances.
        w.frames(3, 0.1);
        CHECK(w.global("ticks") > ticks);
        CHECK(w.session->playtimeNanoseconds() > playtime);
    }
    // The scripts hear why.
    start(w, "load_here", {"damaged"});
    start(w, "load_here", {"other"});
    w.frames(1, 0.1); // The first load is asked for; the second is busy.
    w.frames(3, 0.1);
    const std::string output = w.joined();
    CHECK(output.contains("load error: The save 'damaged' is damaged."));
    CHECK(output.contains("load error: Another load is already in progress."));
    start(w, "load_here", {"other"});
    w.frames(3, 0.1);
    CHECK(w.joined().contains("load error: The save 'other' was made by another version of the game."));
    // And the good save still loads.
    REQUIRE(w.session->loadSave("good").has_value());
}

namespace {

// Two copies of the same game, played the same way; in `slow` every save operation takes two
// seconds of wall time. The time is discarded, so the two must stay in step.
struct TwinGames {
    WorldGame plain;
    WorldGame slow;
    TwinGames()
    {
        slow.stall = std::chrono::seconds(2);
        (void)plain.joined();
        (void)slow.joined();
    }
    template <typename Step> void both(Step&& step)
    {
        step(plain);
        step(slow);
    }
    void frames(int count)
    {
        both([&](WorldGame& w) { w.frames(count, 0.1); });
    }
    void call(std::string_view function, std::initializer_list<std::string_view> arguments = {})
    {
        both([&](WorldGame& w) { start(w, function, arguments); });
    }
    // Same positions, waits, playtime; and since the last check `slow` stalled and discarded it.
    void inStep(bool stalled)
    {
        CHECK(plain.runtime().activeRoom()->actor("cook")->position() == slow.runtime().activeRoom()->actor("cook")->position());
        CHECK_EQ(plain.global("ticks"), slow.global("ticks"));
        CHECK_EQ(plain.session->playtimeNanoseconds(), slow.session->playtimeNanoseconds());
        if (stalled) CHECK(slow.discarded > discardedBefore);
        discardedBefore = slow.discarded;
    }
    int discardedBefore = 0;
};

} // namespace

SCHUIMM_TEST(Time_ASaveOrLoadIsNotGameTime)
{
    TwinGames t;
    t.call("act"); // The cook walks, lines are spoken, the room fades.
    t.frames(3);
    t.inStep(false);

    t.call("save_here", {"timed"});
    t.frames(1); // Asked for.
    t.frames(1); // Saved at the boundary, then this frame's update.
    CHECK(t.slow.session->saves()->exists("timed"));
    CHECK(t.slow.discardedTime >= std::chrono::seconds(2)); // Not yet taken off a frame.
    for (int i = 0; i < 4; ++i) {
        t.frames(1);
        t.inStep(i == 0);
    }

    // A load: the loaded game's frame runs with the frame's own time, and so does the next.
    t.call("load_here", {"timed"});
    t.frames(1); // Asked for.
    t.frames(1); // Loaded, then the loaded game's update.
    for (int i = 0; i < 4; ++i) {
        t.frames(1);
        t.inStep(i == 0);
    }
    // Host saves and loads are measured the same way.
    t.both([](WorldGame& w) { REQUIRE(w.session->writeSave("host", "Host").has_value()); });
    t.frames(2);
    t.inStep(true);
    t.both([](WorldGame& w) { REQUIRE(w.session->loadSave("host").has_value()); });
    t.frames(2);
    t.inStep(true);
}

SCHUIMM_TEST(Time_ImmediateSaveFunctionsAreNotGameTime)
{
    TwinGames t;
    t.call("act");
    t.call("save_here", {"facts"});
    t.frames(3);
    t.inStep(true);
    // has_save, the metadata, get_save_thumbnail and set_save_thumbnail; get_saves; delete_save:
    // each of them two seconds on the slow game's disk.
    for (const std::string_view function : {"save_facts", "list_saves", "delete_here"}) {
        if (function == "list_saves") {
            t.call(function);
        } else {
            t.call(function, {"facts"});
        }
        t.frames(1);
        t.frames(1);
        t.inStep(true);
        CHECK(t.slow.errors.empty());
    }
    t.frames(5);
    t.inStep(false);
}

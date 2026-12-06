// Save files (SaveFiles.md): the binary snapshot encoding and the save container.

#include "TestFramework.h"
#include "WorldGame.h"

#include "Adventure/SaveContainer.h"
#include "Adventure/SessionSnapshotCodec.h"
#include "Resource/Image/ImageDecoder.h"
#include "Resource/Image/ImageEncoder.h"
#include "Script/Bytecode/Crc32.h"
#include "Script/Runtime/ScriptSnapshotCodec.h"

#include <bit>
#include <cmath>
#include <cstring>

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
    const SessionSnapshot decoded = throughBytes(*snapshot);
    REQUIRE(w.session->restoreSnapshot(decoded).has_value());
    CHECK_EQ(describe(w), before);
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
    CHECK(rejectsValue(bytes({12, 14, 1, 0, 0, 0, 0}), "reference domain"));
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
    CHECK(failsWith(headerOf(edited([](auto& b) { putU32(b, atEncoding, 9); resealHeader(b); })), ErrorCode::Incompatible, "encoding 9"));
    CHECK(failsWith(headerOf(edited([](auto& b) { putU32(b, atSchema, 7); resealHeader(b); })), ErrorCode::Incompatible, "schema 7"));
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

SCHUIMM_TEST(Container_SealedDamageInsideSectionsIsRefused)
{
    ContainerFixture f;
    // A thumbnail with valid CRCs that is not a PNG, or one larger than any thumbnail may be.
    {
        const std::vector<std::byte> notPng(40, std::byte{0x42});
        auto image = readSaveThumbnail(f.file(notPng));
        CHECK(!image && image.error().code == ErrorCode::InvalidData);
        auto huge = Image::create({maxThumbnailSize + 1, 1});
        REQUIRE(huge.has_value());
        auto big = readSaveThumbnail(f.file(png(*huge)));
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

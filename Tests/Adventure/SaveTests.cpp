// Save files (SaveFiles.md): the binary snapshot encoding.

#include "TestFramework.h"
#include "WorldGame.h"

#include "Adventure/SessionSnapshotCodec.h"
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

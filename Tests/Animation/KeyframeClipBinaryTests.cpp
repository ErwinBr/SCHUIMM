// Compiled keyframe clips (*.clipb, KeyframeClipBinary.h): the binary decodes into the same
// KeyframeClip as the JSON, plays identically on a rig (poses, sprite changes, events) and is
// rejected with a clear error when damaged, truncated, out of bounds or of another version.

#include "TestFramework.h"

#include "Animation/AnimationPlayer.h"
#include "Animation/AnimationTime.h"
#include "Animation/KeyframeClipBinary.h"
#include "Animation/KeyframeClipLoader.h"
#include "Animation/Pose.h"
#include "Animation/RigLoader.h"
#include "Animation/SpriteSheetLoader.h"
#include "Core/Common/Crc32.h"
#include "Core/Common/StringBuilder.h"
#include "Resource/Image/ImageLoader.h"
#include "Resource/ResourceCache.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace schuimm;
using namespace schuimm::animation;

namespace {

constexpr std::uint64_t U = timelineUnitsPerFrame;

const char* const actorDemoClips[] = {"blink", "bow",  "idle",     "sad",  "spin", "squash",
                                      "surprised", "swap", "talk", "walk", "wave"};

AssetPath pathOf(std::string_view text)
{
    return AssetPath::parse(text).value();
}

std::span<const std::byte> bytesOf(std::string_view text)
{
    return std::as_bytes(std::span(text.data(), text.size()));
}

// The ActorDemo assets with shared image-header and spritesheet caches, as the actor library has.
struct DemoAssets {
    AssetLocator locator = AssetLocator::create(SCHUIMM_ACTOR_DEMO_ASSET_DIR).value();
    ResourceCache<ImageInfo> images{locator, loadImageInfo};
    ResourceCache<SpriteSheet> sheets{locator, [this](const AssetLocator& l, const AssetPath& p) {
                                          return loadSpriteSheet(l, p, images);
                                      }};
    SpriteSheetFunction sheetOf = [this](const AssetPath& p) { return sheets.load(ResourceId<SpriteSheet>(p)); };

    Result<KeyframeClip> clip(std::string_view name)
    {
        return loadKeyframeClip(locator, pathOf(concat("Actors/Puppet/", name, ".clip.json")), images, sheetOf);
    }
    Result<Rig> rig() { return loadRig(locator, pathOf("Actors/Puppet/puppet.rig.json"), images, sheetOf); }
};

Result<Extent2D> fakeImageSize(const AssetPath& image)
{
    if (image.view() == "Images/body.png") return Extent2D{64, 64};
    return makeError(ErrorCode::NotFound, concat("asset '", image.view(), "' does not exist"));
}

Result<std::shared_ptr<const SpriteSheet>> noSheets(const AssetPath& path)
{
    return makeError(ErrorCode::NotFound, concat("asset '", path.view(), "' does not exist"));
}

// A dense clip: `nodes` nodes with a track for every property, `keys` keyframes each, all
// interpolations, image sprites and events. Deterministic.
std::string denseClipJson(int nodes, int keys)
{
    const int length = keys * 2;
    std::string tracks;
    const char* interpolations[] = {"linear", "ease_in", "ease_out", "ease_in_out", "step"};
    for (int n = 0; n < nodes; ++n) {
        for (const char* property : {"position", "rotation", "scale", "opacity", "tint", "visible", "flip_x", "flip_y",
                                     "draw_order", "sprite"}) {
            std::string keyframes;
            for (int k = 0; k < keys; ++k) {
                const int v = (n * 31 + k * 7) % 97;
                std::string value;
                const std::string_view p = property;
                if (p == "position") value = concat("[", v - 40, ".25, ", 13 - v, ".5]");
                else if (p == "rotation") value = concat(v * 3.75 - 120.0);
                else if (p == "scale") value = concat("[", v / 50.0, ", ", -(v / 70.0), "]");
                else if (p == "opacity") value = concat(v / 96.0);
                else if (p == "visible" || p == "flip_x" || p == "flip_y") value = (v % 2) != 0 ? "true" : "false";
                else if (p == "draw_order") value = concat(v - 50);
                else value = (v % 5) == 0 ? std::string("null")
                                          : concat(R"({ "image": "Images/body.png", "source": [)", v % 32, ", ", v % 16, R"(, 8, 8], "pivot": [)",
                                                   v % 9, ".5, ", v % 4, "] }");
                if (p == "tint") {
                    char code[8];
                    std::snprintf(code, sizeof code, "#%02X%02X%02X", (v * 5) % 256, (v * 11) % 256, (v * 17) % 256);
                    value = concat("\"", code, "\"");
                }
                const bool continuous = p == "position" || p == "rotation" || p == "scale" || p == "opacity" || p == "tint";
                const std::string interpolation =
                    continuous ? concat(R"(, "interpolation": ")", interpolations[(n + k) % 5], "\"") : std::string();
                keyframes += concat(k == 0 ? "" : ", ", R"({ "frame": )", k * 2, R"(, "value": )", value, interpolation, " }");
            }
            tracks += concat(tracks.empty() ? "" : ", ", R"({ "node": "n)", n, R"(", "property": ")", property,
                             R"(", "keyframes": [ )", keyframes, " ] }");
        }
    }
    return concat(R"({ "version": 1, "fps": 24, "length": )", length, R"(, "loop": true, "tracks": [ )", tracks,
                  R"( ], "events": [ { "frame": 0, "event": "start" }, { "frame": 3, "event": "step" }, { "frame": 3, "event": "again" } ] })");
}

Result<KeyframeClip> denseClip(int nodes, int keys)
{
    const std::string text = denseClipJson(nodes, keys);
    const SpriteSheetFunction sheets = noSheets;
    const ImageSizeFunction sizes = fakeImageSize;
    return decodeKeyframeClip(bytesOf(text), "Dense/dense.clip.json", sizes, sheets);
}

template <class T>
bool failsWith(const Result<T>& result, std::string_view expected, ErrorCode code = ErrorCode::InvalidData)
{
    if (result.has_value()) {
        std::fprintf(stderr, "    decoded, expected an error containing: %.*s\n", static_cast<int>(expected.size()), expected.data());
        return false;
    }
    if (result.error().code != code || result.error().message.find(expected) == std::string::npos) {
        std::fprintf(stderr, "    error: %s (%s)\n    expected: %.*s\n", result.error().message.c_str(),
                     toString(result.error().code), static_cast<int>(expected.size()), expected.data());
        return false;
    }
    return true;
}

void putU32(std::vector<std::byte>& data, std::size_t at, std::uint32_t value)
{
    for (std::size_t i = 0; i < 4; ++i) data[at + i] = static_cast<std::byte>((value >> (8 * i)) & 0xFFu);
}

// Re-seals the size and checksum after a test edits the body, so the reader reaches the body.
void reseal(std::vector<std::byte>& data)
{
    putU32(data, 12, static_cast<std::uint32_t>(data.size()));
    putU32(data, 16, crc32(std::span<const std::byte>(data).subspan(compiledClipHeaderSize)));
}

bool sameValues(const NodeValues& a, const NodeValues& b)
{
    const bool sprites = (a.sprite == nullptr) == (b.sprite == nullptr) && (a.sprite == nullptr || *a.sprite == *b.sprite);
    return sprites && a.position == b.position && a.rotation == b.rotation && a.scale == b.scale && a.opacity == b.opacity &&
           a.tint == b.tint && a.visible == b.visible && a.flipX == b.flipX && a.flipY == b.flipY && a.drawOrder == b.drawOrder;
}

} // namespace

SCHUIMM_TEST(ClipBinary_RoundTripsEveryActorDemoClip)
{
    DemoAssets demo;
    for (const char* name : actorDemoClips) {
        const auto clip = demo.clip(name);
        REQUIRE(clip.has_value());
        const std::vector<std::byte> bytes = encodeKeyframeClip(*clip);
        CHECK(bytes == encodeKeyframeClip(*clip)); // Deterministic.
        const auto decoded = decodeKeyframeClipBinary(bytes, name);
        REQUIRE(decoded.has_value());
        CHECK(*decoded == *clip);
    }
}

SCHUIMM_TEST(ClipBinary_RoundTripsADenseClip)
{
    const auto clip = denseClip(12, 40);
    REQUIRE(clip.has_value());
    CHECK_EQ(clip->tracks.size(), std::size_t{120});
    CHECK(!clip->sprites.empty());
    CHECK_EQ(clip->events.size(), std::size_t{3});
    const auto bytes = encodeKeyframeClip(*clip);
    const auto decoded = decodeKeyframeClipBinary(bytes, "Dense/dense.clip.json");
    REQUIRE(decoded.has_value());
    CHECK(*decoded == *clip);
    // Every track samples the same at every quarter frame.
    for (std::size_t t = 0; t < clip->tracks.size(); ++t) {
        for (std::uint64_t p = 0; p <= std::uint64_t{clip->length} * U; p += U / 4) {
            CHECK(sampleTrack(decoded->tracks[t], p) == sampleTrack(clip->tracks[t], p));
        }
    }
}

// The puppet's clips on its rig, played side by side from JSON and from the binary: the same
// poses (sprite changes included) and the same events in the same order, over two loops.
SCHUIMM_TEST(ClipBinary_PlaysLikeTheJsonClipOnTheRig)
{
    DemoAssets demo;
    const auto rig = demo.rig();
    REQUIRE(rig.has_value());
    for (const char* name : actorDemoClips) {
        const auto json = demo.clip(name);
        REQUIRE(json.has_value());
        const auto binary = decodeKeyframeClipBinary(encodeKeyframeClip(*json), name);
        REQUIRE(binary.has_value());
        auto boundJson = bindClip(*rig, std::make_shared<const KeyframeClip>(*json), "puppet", name);
        auto boundBinary = bindClip(*rig, std::make_shared<const KeyframeClip>(*binary), "puppet", name);
        REQUIRE(boundJson.has_value());
        REQUIRE(boundBinary.has_value());
        const auto refJson = AnimationClipRef::keyframes(std::make_shared<const BoundClip>(std::move(*boundJson)));
        const auto refBinary = AnimationClipRef::keyframes(std::make_shared<const BoundClip>(std::move(*boundBinary)));
        AnimationPlayer playerJson;
        AnimationPlayer playerBinary;
        CHECK(playerJson.play(refJson));
        CHECK(playerBinary.play(refBinary));
        // A step that is not a whole number of frames, so positions fall between keyframes.
        const std::uint64_t step = flicksPerSecond / json->fps / 3 + 1;
        const std::uint64_t steps = 2 * std::uint64_t{json->length} * 3 + 2;
        std::size_t events = 0;
        for (std::uint64_t i = 0; i < steps; ++i) {
            const AdvanceResult a = playerJson.advance(step);
            const AdvanceResult b = playerBinary.advance(step);
            CHECK_EQ(playerJson.position(), playerBinary.position());
            std::vector<std::string> seenJson;
            std::vector<std::string> seenBinary;
            forEachCrossedEvent(refJson, a, maxEventsPerAdvance, [&](const ClipEvent& e) { seenJson.push_back(concat(e.frame, e.name)); });
            forEachCrossedEvent(refBinary, b, maxEventsPerAdvance, [&](const ClipEvent& e) { seenBinary.push_back(concat(e.frame, e.name)); });
            CHECK(seenJson == seenBinary);
            events += seenJson.size();
            Pose poseJson;
            Pose poseBinary;
            const PoseContribution cj{&refJson.bound(), playerJson.position()};
            const PoseContribution cb{&refBinary.bound(), playerBinary.position()};
            poseJson.evaluate(*rig, std::span(&cj, 1));
            poseBinary.evaluate(*rig, std::span(&cb, 1));
            REQUIRE(poseJson.nodes().size() == poseBinary.nodes().size());
            for (std::size_t n = 0; n < poseJson.nodes().size(); ++n) {
                CHECK(sameValues(poseJson.nodes()[n].local, poseBinary.nodes()[n].local));
            }
            CHECK(std::ranges::equal(poseJson.drawOrder(), poseBinary.drawOrder()));
        }
        if (!json->events.empty()) CHECK(events > 0);
    }
}

SCHUIMM_TEST(ClipBinary_RejectsDamagedAndForeignFiles)
{
    DemoAssets demo;
    const auto clip = demo.clip("wave");
    REQUIRE(clip.has_value());
    const std::vector<std::byte> good = encodeKeyframeClip(*clip);
    // Every truncation, header included.
    for (std::size_t size = 0; size < good.size(); ++size) {
        CHECK(!decodeKeyframeClipBinary(std::span(good).first(size), "c").has_value());
    }
    auto bad = good;
    bad[0] = std::byte{'X'};
    CHECK(failsWith(decodeKeyframeClipBinary(bad, "Actors/Puppet/wave.clip.json"),
                    "Actors/Puppet/wave.clip.json: compiled clip: not a compiled clip (wrong magic)"));
    bad = good;
    bad[4] = std::byte{2}; // Format 2.0.
    CHECK(failsWith(decodeKeyframeClipBinary(bad, "w"), "format 2.0 is not supported", ErrorCode::Unsupported));
    bad = good;
    bad[6] = std::byte{1}; // Format 1.1: newer than this reader.
    CHECK(failsWith(decodeKeyframeClipBinary(bad, "w"), "format 1.1 is not supported", ErrorCode::Unsupported));
    bad = good;
    bad[good.size() - 1] ^= std::byte{1};
    CHECK(failsWith(decodeKeyframeClipBinary(bad, "w"), "checksum mismatch"));
    bad = good;
    bad.push_back(std::byte{0});
    CHECK(failsWith(decodeKeyframeClipBinary(bad, "w"), "does not match the file size"));
    bad.pop_back();
    bad.push_back(std::byte{0});
    reseal(bad);
    CHECK(failsWith(decodeKeyframeClipBinary(bad, "w"), "1 unexpected bytes"));
    bad = good;
    bad[8] = std::byte{1};
    CHECK(failsWith(decodeKeyframeClipBinary(bad, "w"), "unknown flags"));
    bad = good;
    bad[25] = std::byte{1};
    CHECK(failsWith(decodeKeyframeClipBinary(bad, "w"), "reserved header bytes"));
}

// The body is validated like the JSON: limits, order, enum ranges, sprite indices, stepping.
SCHUIMM_TEST(ClipBinary_RejectsInvalidContent)
{
    const auto encoded = [](const KeyframeClip& clip) { return encodeKeyframeClip(clip); };
    KeyframeClip base;
    base.fps = 12;
    base.length = 10;
    base.loop = false;
    base.tracks.push_back({"arm", NodeProperty::Rotation, {{0, Interpolation::Linear, {}}, {5, Interpolation::Step, {}}}});
    REQUIRE(decodeKeyframeClipBinary(encoded(base), "c").has_value());

    auto clip = base;
    clip.fps = 0;
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "fps 0 is outside 1 to 240"));
    clip = base;
    clip.length = maxClipLength + 1;
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "length"));
    clip = base;
    clip.tracks.clear();
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "at least one track"));
    clip = base;
    clip.tracks[0].keyframes[1].frame = 0;
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "not in increasing frame order"));
    clip = base;
    clip.tracks[0].keyframes[1].frame = 11;
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "past the length"));
    clip = base;
    clip.tracks.push_back(clip.tracks[0]);
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "node 'arm' has two rotation tracks"));
    clip = base;
    clip.tracks[0].node = "no-dash";
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "invalid node name"));
    clip = base;
    clip.tracks[0].keyframes[0].value.scalar = 2e6f;
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "rotation"));
    clip = base;
    clip.tracks[0] = {"arm", NodeProperty::Visible, {{0, Interpolation::Linear, {}}}};
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "visible only changes in steps"));
    clip = base;
    clip.tracks[0] = {"arm", NodeProperty::Sprite, {{0, Interpolation::Step, {.integer = 0}}}};
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "sprite index 0 is outside -1 to -1"));
    clip = base;
    clip.tracks[0] = {"arm", NodeProperty::Opacity, {{0, Interpolation::Linear, {.scalar = 1.5f}}}};
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "opacity 1.5 is outside 0 to 1"));
    clip = base;
    clip.events = {{10, "end"}, {2, "early"}};
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "events are not in frame order"));
    clip = base;
    clip.loop = true;
    clip.events = {{10, "end"}};
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "outside the clip"));
    clip = base;
    clip.images = {pathOf("b.png"), pathOf("a.png")};
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "not sorted and unique"));
    clip = base;
    clip.sprites.push_back({pathOf("a.png"), {0, 0, 0, 4}, {}});
    CHECK(failsWith(decodeKeyframeClipBinary(encoded(clip), "c"), "invalid source rectangle"));

    // Enum values and counts beyond the limits, edited in the body.
    auto bytes = encoded(base);
    const std::size_t propertyAt = compiledClipHeaderSize + 9 + 4 + 4 + 4 + 3; // fps, length, loop, sprites, tracks, "arm".
    CHECK_EQ(static_cast<int>(bytes[propertyAt]), static_cast<int>(NodeProperty::Rotation));
    bytes[propertyAt] = std::byte{10};
    reseal(bytes);
    CHECK(failsWith(decodeKeyframeClipBinary(bytes, "c"), "unknown property 10"));
    bytes = encoded(base);
    bytes[propertyAt + 1 + 4 + 4] = std::byte{9}; // The first keyframe's interpolation.
    reseal(bytes);
    CHECK(failsWith(decodeKeyframeClipBinary(bytes, "c"), "unknown interpolation 9"));
    bytes = encoded(base);
    putU32(bytes, compiledClipHeaderSize + 9 + 4, static_cast<std::uint32_t>(maxClipTracks + 1)); // Track count.
    reseal(bytes);
    CHECK(failsWith(decodeKeyframeClipBinary(bytes, "c"), "tracks exceed the limit"));
    bytes = encoded(base);
    putU32(bytes, compiledClipHeaderSize + 9, 1000); // 1000 sprites in a few bytes.
    reseal(bytes);
    CHECK(failsWith(decodeKeyframeClipBinary(bytes, "c"), "truncated in sprites"));
}

SCHUIMM_TEST(ClipBinary_CompiledPathReplacesTheExtension)
{
    CHECK(compiledClipPath(pathOf("Actors/Puppet/walk.clip.json"))->view() == "Actors/Puppet/walk.clipb");
    CHECK(!compiledClipPath(pathOf("Actors/Puppet/walk.json")).has_value());
    CHECK(!compiledClipPath(pathOf(".clip.json")).has_value());
}

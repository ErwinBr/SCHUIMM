#include "TestFramework.h"

#include "Animation/AnimationTime.h"
#include "Animation/KeyframeClipLoader.h"
#include "Animation/Pose.h"
#include "Animation/RigLoader.h"
#include "Animation/SpriteSheetLoader.h"
#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/Image/ImageLoader.h"
#include "TestAssets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <memory>
#include <string>
#include <string_view>

using namespace schuimm;
using namespace schuimm::animation;

namespace {

constexpr std::uint64_t U = timelineUnitsPerFrame;

std::span<const std::byte> bytesOf(std::string_view text)
{
    return std::as_bytes(std::span(text.data(), text.size()));
}

Result<Extent2D> fakeImageSize(const AssetPath& image)
{
    static const std::map<std::string, Extent2D, std::less<>> sizes = {
        {"Images/body.png", {64, 64}}, {"Images/arm.png", {8, 30}}, {"Images/face.png", {32, 32}},
    };
    const auto found = sizes.find(image.view());
    if (found == sizes.end()) return makeError(ErrorCode::NotFound, concat("asset '", image.view(), "' does not exist"));
    return found->second;
}

Result<std::shared_ptr<const SpriteSheet>> fakeSpriteSheet(const AssetPath& path)
{
    if (path.view() != "Sheets/puppet.sprites.json") {
        return makeError(ErrorCode::NotFound, concat("asset '", path.view(), "' does not exist"));
    }
    constexpr std::string_view text = R"({ "version": 1, "pages": { "a": "Images/body.png", "b": "Images/face.png" },
        "sprites": { "torso": { "page": "a", "source": [0, 0, 20, 40], "pivot": [10, 40] },
                     "head": { "page": "a", "source": [20, 0, 16, 16], "pivot": [8, 16] },
                     "mouth_open": { "page": "b", "source": [0, 0, 8, 4], "pivot": [4, 2] },
                     "mouth_shut": { "page": "b", "source": [8, 0, 8, 2], "pivot": [4, 1] } } })";
    auto sheet = decodeSpriteSheet(bytesOf(text), path.view(), fakeImageSize);
    if (!sheet) return std::unexpected(sheet.error());
    return std::make_shared<const SpriteSheet>(std::move(*sheet));
}

Result<Rig> decodeRigText(std::string_view text)
{
    return decodeRig(bytesOf(text), "puppet.rig.json", fakeImageSize, fakeSpriteSheet);
}

Result<KeyframeClip> decodeClipText(std::string_view text)
{
    return decodeKeyframeClip(bytesOf(text), "wave.clip.json", fakeImageSize, fakeSpriteSheet);
}

bool contains(std::string_view text, std::string_view part)
{
    if (text.find(part) != std::string_view::npos) return true;
    std::fprintf(stderr, "    message: %.*s\n    expected to contain: %.*s\n", static_cast<int>(text.size()),
                 text.data(), static_cast<int>(part.size()), part.data());
    return false;
}

// An InvalidData error (`code`: another error code, e.g. a missing asset's NotFound).
template <typename T>
bool failsWith(const Result<T>& result, std::string_view expected, ErrorCode code = ErrorCode::InvalidData)
{
    if (result.has_value()) {
        std::fprintf(stderr, "    decoded, expected an error containing: %.*s\n", static_cast<int>(expected.size()),
                     expected.data());
        return false;
    }
    return result.error().code == code && contains(result.error().message, expected);
}

// A rig with the given nodes (JSON array members) and the puppet sheet.
std::string rigWith(std::string_view nodes)
{
    return concat(R"({ "version": 1, "spritesheets": { "p": "Sheets/puppet.sprites.json" }, "nodes": [ )", nodes, " ] }");
}

// A 10-frame, 10 FPS clip with the given tracks.
std::string clipWith(std::string_view tracks, std::string_view loop = "false")
{
    return concat(R"({ "version": 1, "fps": 10, "length": 10, "loop": )", loop,
                  R"(, "spritesheets": { "p": "Sheets/puppet.sprites.json" }, "tracks": [ )", tracks, " ] }");
}

// One track of `property` on node "a" with the given keyframes.
std::string trackOf(std::string_view property, std::string_view keyframes, std::string_view node = "a")
{
    return concat(R"({ "node": ")", node, R"(", "property": ")", property, R"(", "keyframes": [ )", keyframes, " ] }");
}

Rig rigOf(std::string_view text)
{
    auto rig = decodeRigText(text);
    if (!rig) std::fprintf(stderr, "%s\n", rig.error().message.c_str());
    return std::move(rig).value();
}

std::shared_ptr<const KeyframeClip> clipOf(std::string_view text)
{
    auto clip = decodeClipText(text);
    if (!clip) std::fprintf(stderr, "%s\n", clip.error().message.c_str());
    return std::make_shared<const KeyframeClip>(std::move(clip).value());
}

BoundClip bound(const Rig& rig, std::string_view clipText)
{
    auto result = bindClip(rig, clipOf(clipText), "puppet", "wave.clip.json");
    if (!result) std::fprintf(stderr, "%s\n", result.error().message.c_str());
    return std::move(result).value();
}

bool near(Vec2 a, Vec2 b, float tolerance = 1e-4f)
{
    if (std::fabs(a.x - b.x) <= tolerance && std::fabs(a.y - b.y) <= tolerance) return true;
    std::fprintf(stderr, "    (%g, %g) != (%g, %g)\n", static_cast<double>(a.x), static_cast<double>(a.y),
                 static_cast<double>(b.x), static_cast<double>(b.y));
    return false;
}

// Rig "a" (root) -> "b" -> "c", no artwork.
constexpr std::string_view chain = R"({ "version": 1, "nodes": [ { "name": "a" }, { "name": "b", "parent": "a" },
    { "name": "c", "parent": "b" } ] })";

} // namespace

// --- Rig format ---

SCHUIMM_TEST(Rig_DecodesNodesRestPosesAndSprites)
{
    // Parents may be declared after their children.
    const Rig rig = rigOf(rigWith(R"(
        { "name": "arm", "parent": "torso", "position": [-6, -30], "rotation": 10, "draw_order": -1,
          "sprite": { "image": "Images/arm.png", "pivot": [4, 2] } },
        { "name": "root" },
        { "name": "torso", "parent": "root", "position": [0, -40], "scale": [1.5, 0.5], "opacity": 0.5,
          "tint": "#FF8000", "visible": false, "flip_x": true, "flip_y": true,
          "sprite": { "sheet": "p", "sprite": "torso" } })"));
    REQUIRE(rig.nodes.size() == 3);
    const RigNode& arm = rig.nodes[0];
    CHECK_EQ(arm.name, std::string("arm"));
    CHECK(arm.parent == std::optional<std::size_t>{2});
    CHECK_EQ(arm.depth, std::size_t{3});
    CHECK(arm.rest.position == (Vec2{-6.0f, -30.0f}));
    CHECK_EQ(arm.rest.rotation, 10.0f);
    CHECK_EQ(arm.rest.drawOrder, -1);
    REQUIRE(arm.restSprite.has_value());
    CHECK(arm.restSprite->source == (RectI{0, 0, 8, 30}));
    CHECK(arm.restSprite->pivot == (Vec2{4.0f, 2.0f}));
    CHECK(arm.restValues().sprite == &*arm.restSprite);
    const RigNode& root = rig.nodes[1];
    CHECK(!root.parent.has_value());
    CHECK(!root.restSprite.has_value());
    CHECK(root.restValues().sprite == nullptr);
    // Defaults.
    CHECK(root.rest.position == (Vec2{0.0f, 0.0f}));
    CHECK(root.rest.scale == (Vec2{1.0f, 1.0f}));
    CHECK_EQ(root.rest.opacity, 1.0f);
    CHECK(root.rest.tint == whiteTintColor);
    CHECK(root.rest.visible && !root.rest.flipX && !root.rest.flipY);
    CHECK_EQ(root.rest.drawOrder, 0);
    const RigNode& torso = rig.nodes[2];
    CHECK(torso.rest.scale == (Vec2{1.5f, 0.5f}));
    CHECK_EQ(torso.rest.opacity, 0.5f);
    CHECK_NEAR(torso.rest.tint[1], 128.0f / 255.0f, 1e-6);
    CHECK(!torso.rest.visible && torso.rest.flipX && torso.rest.flipY);
    CHECK(torso.restSprite->pivot == (Vec2{10.0f, 40.0f}));
    // Parents before children; the sheet and the image are recorded.
    CHECK(rig.evaluationOrder == (std::vector<std::size_t>{1, 2, 0}));
    CHECK(rig.spriteSheets == std::vector<AssetPath>{test::assetPath("Sheets/puppet.sprites.json")});
    CHECK(rig.images == std::vector<AssetPath>{test::assetPath("Images/arm.png")});
    CHECK(rig.findNode("torso") == std::optional<std::size_t>{2});
    CHECK(!rig.findNode("leg").has_value());
}

SCHUIMM_TEST(Rig_RejectsBadHierarchies)
{
    CHECK(failsWith(decodeRigText(R"({ "version": 1, "nodes": [] })"), "nodes: a rig needs at least one node"));
    CHECK(failsWith(decodeRigText(R"({ "version": 2, "nodes": [ { "name": "a" } ] })"), "version"));
    CHECK(failsWith(decodeRigText(R"({ "version": 1 })"), "nodes: missing required property"));
    CHECK(failsWith(decodeRigText(rigWith(R"({ "name": "a" }, { "name": "a" })")),
                    "nodes[1].name: duplicate node name 'a' (first declared by nodes[0])"));
    CHECK(failsWith(decodeRigText(rigWith(R"({ "name": "a", "parent": "x" })")), "nodes[0].parent: unknown node 'x'"));
    CHECK(failsWith(decodeRigText(rigWith(R"({ "name": "a", "parent": "a" })")),
                    "nodes[0].parent: node 'a' cannot be its own parent"));
    CHECK(failsWith(decodeRigText(rigWith(R"({ "name": "r" }, { "name": "a", "parent": "b" }, { "name": "b", "parent": "c" },
                                             { "name": "c", "parent": "a" })")),
                    "nodes[1].parent: the parents form a cycle (a -> b -> c -> a)"));
    // A node that only leads into a cycle: the cycle's own node is named.
    CHECK(failsWith(decodeRigText(rigWith(R"({ "name": "x", "parent": "a" }, { "name": "a", "parent": "b" },
                                             { "name": "b", "parent": "a" })")),
                    "nodes[1].parent: the parents form a cycle (a -> b -> a)"));
    CHECK(failsWith(decodeRigText(rigWith(R"({ "name": "1a" })")), "nodes[0].name"));
    CHECK(failsWith(decodeRigText(rigWith(R"({ "name": "a", "colour": 1 })")), "nodes[0].colour: unknown property"));
    // Depth: 64 levels are fine, 65 are not.
    const auto deep = [](std::size_t levels) {
        std::string nodes = R"({ "name": "n0" })";
        for (std::size_t i = 1; i < levels; ++i) nodes += concat(R"(, { "name": "n)", i, R"(", "parent": "n)", i - 1, R"(" })");
        return rigWith(nodes);
    };
    CHECK(decodeRigText(deep(maxRigDepth)).has_value());
    CHECK(failsWith(decodeRigText(deep(maxRigDepth + 1)), "nodes[64].parent: node 'n64' is 65 levels deep"));
    // Node count.
    std::string many = R"({ "name": "n0" })";
    for (std::size_t i = 1; i <= maxRigNodes; ++i) many += concat(R"(, { "name": "n)", i, R"(" })");
    CHECK(failsWith(decodeRigText(rigWith(many)), "nodes: a rig has at most 1024 nodes, found 1025"));
}

SCHUIMM_TEST(Rig_RejectsBadValuesAndArtwork)
{
    const auto node = [](std::string_view members) { return rigWith(concat(R"({ "name": "a", )", members, " }")); };
    CHECK(failsWith(decodeRigText(node(R"("opacity": 1.5)")), "nodes[0].opacity: must be from 0 to 1, found 1.5"));
    CHECK(failsWith(decodeRigText(node(R"("opacity": -0.1)")), "nodes[0].opacity: must be from 0 to 1"));
    CHECK(failsWith(decodeRigText(node(R"("tint": "#FF000080")")), "nodes[0].tint: '#FF000080' is not an opaque colour"));
    CHECK(failsWith(decodeRigText(node(R"("tint": "red")")), "nodes[0].tint: 'red' is not an opaque colour"));
    CHECK(failsWith(decodeRigText(node(R"("scale": 2)")), "nodes[0].scale: expected a scale [x, y]"));
    CHECK(failsWith(decodeRigText(node(R"("scale": [1, 1001])")), "nodes[0].scale[1]: must be from -1000 to 1000"));
    CHECK(failsWith(decodeRigText(node(R"("rotation": 1e7)")), "nodes[0].rotation: must be from"));
    CHECK(failsWith(decodeRigText(node(R"("position": [0, 2e6])")), "nodes[0].position[1]"));
    CHECK(failsWith(decodeRigText(node(R"("draw_order": 1.5)")), "nodes[0].draw_order"));
    CHECK(failsWith(decodeRigText(node(R"("draw_order": 2000000)")), "nodes[0].draw_order"));
    CHECK(failsWith(decodeRigText(node(R"("visible": 1)")), "nodes[0].visible"));
    // Zero and negative scales are allowed (a singular transform simply draws nothing).
    CHECK(decodeRigText(node(R"("scale": [0, -2])")).has_value());
    // Artwork.
    CHECK(failsWith(decodeRigText(node(R"("sprite": { "sheet": "q", "sprite": "torso" })")),
                    "nodes[0].sprite.sheet: unknown spritesheet 'q'"));
    CHECK(failsWith(decodeRigText(node(R"("sprite": { "sheet": "p", "sprite": "leg" })")),
                    "nodes[0].sprite.sprite: spritesheet 'p' (Sheets/puppet.sprites.json) has no sprite 'leg'"));
    CHECK(failsWith(decodeRigText(node(R"("sprite": { "image": "Images/missing.png" })")),
                    "nodes[0].sprite.image: asset 'Images/missing.png' does not exist", ErrorCode::NotFound));
    CHECK(failsWith(decodeRigText(node(R"("sprite": { "image": "Images/arm.png", "source": [0, 0, 9, 1] })")),
                    "nodes[0].sprite.source: rectangle [0, 0, 9, 1] is not inside the 8x30 image"));
    CHECK(failsWith(decodeRigText(node(R"("sprite": { "sheet": "p", "sprite": "torso", "pivot": [0, 0] })")), "not both"));
    CHECK(failsWith(decodeRigText(node(R"("sprite": { "hold": 2 })")), "nodes[0].sprite: a sprite needs either"));
    CHECK(failsWith(decodeRigText(R"({ "version": 1, "spritesheets": { "p": "Sheets/none.sprites.json" },
                                       "nodes": [ { "name": "a" } ] })"),
                    "spritesheets.p: asset 'Sheets/none.sprites.json' does not exist", ErrorCode::NotFound));
}

// --- Clip format ---

SCHUIMM_TEST(Clip_DecodesTracksKeyframesAndSprites)
{
    const auto clip = decodeClipText(clipWith(concat(
        trackOf("rotation", R"({ "frame": 0, "value": -5, "interpolation": "ease_in_out" }, { "frame": 10, "value": 5 })"),
        ", ",
        trackOf("sprite", R"({ "frame": 0, "value": { "sheet": "p", "sprite": "mouth_open" } },
                            { "frame": 4, "value": null }, { "frame": 6, "value": { "sheet": "p", "sprite": "mouth_open" } },
                            { "frame": 8, "value": { "image": "Images/face.png", "source": [0, 0, 4, 4] } })"),
        ", ", trackOf("position", R"({ "frame": 2, "value": [1, 2] })", "b"), ", ",
        trackOf("visible", R"({ "frame": 0, "value": true })"))));
    REQUIRE(clip.has_value());
    CHECK_EQ(clip->fps, std::uint32_t{10});
    CHECK_EQ(clip->length, std::uint32_t{10});
    CHECK(!clip->loop);
    REQUIRE(clip->tracks.size() == 4);
    const Track& rotation = clip->tracks[0];
    CHECK(rotation.property == NodeProperty::Rotation);
    CHECK(rotation.keyframes[0].interpolation == Interpolation::EaseInOut);
    CHECK(rotation.keyframes[1].interpolation == Interpolation::Linear); // Continuous default.
    CHECK_EQ(rotation.keyframes[1].value.scalar, 5.0f);
    const Track& sprite = clip->tracks[1];
    CHECK(sprite.keyframes[0].interpolation == Interpolation::Step); // Discrete default.
    // The same sprite twice is stored once; null is no sprite.
    CHECK_EQ(clip->sprites.size(), std::size_t{2});
    CHECK_EQ(sprite.keyframes[0].value.integer, 0);
    CHECK_EQ(sprite.keyframes[1].value.integer, -1);
    CHECK_EQ(sprite.keyframes[2].value.integer, 0);
    CHECK_EQ(sprite.keyframes[3].value.integer, 1);
    CHECK(clip->sprites[1].source == (RectI{0, 0, 4, 4}));
    CHECK_EQ(clip->tracks[2].node, std::string("b"));
    CHECK(clip->spriteSheets == std::vector<AssetPath>{test::assetPath("Sheets/puppet.sprites.json")});
    CHECK(clip->images == std::vector<AssetPath>{test::assetPath("Images/face.png")});
}

SCHUIMM_TEST(Clip_DecodesAndValidatesEvents)
{
    const auto withEvents = [](std::string_view events, std::string_view loop) {
        return decodeClipText(concat(R"({ "version": 1, "fps": 10, "length": 10, "loop": )", loop,
                                     R"(, "tracks": [ )", trackOf("opacity", R"({ "frame": 0, "value": 1 })"),
                                     R"( ], "events": [ )", events, " ] }"));
    };
    const auto clip = withEvents(R"({ "frame": 10, "event": "done" }, { "frame": 4, "event": "clap" }, { "frame": 4, "event": "clap" })",
                                 "false");
    REQUIRE(clip.has_value());
    const std::vector<ClipEvent> expected = {{4, "clap"}, {4, "clap"}, {10, "done"}};
    CHECK(clip->events == expected);
    CHECK(withEvents("", "true")->events.empty());
    // The same rules as sprite clips (one decoder): the path names the clip file's property.
    CHECK(failsWith(withEvents(R"({ "frame": 10, "event": "done" })", "true"),
                    "wave.clip.json: events[0].frame: frame 10 is the end of a looping clip"));
    CHECK(failsWith(withEvents(R"({ "frame": 11, "event": "late" })", "false"), "events[0].frame: must be an integer from 0 to 10"));
    CHECK(failsWith(withEvents(R"({ "frame": 1, "event": "no-dash" })", "false"), "events[0].event: invalid event name 'no-dash'"));
    CHECK(failsWith(withEvents(R"({ "frame": 1, "event": "e", "x": 1 })", "false"), "events[0].x: unknown property"));
    // Bound to a rig, a reference exposes them.
    const auto rig = decodeRigText(R"({ "version": 1, "nodes": [ { "name": "a" } ] })");
    REQUIRE(rig.has_value());
    auto bound = bindClip(*rig, std::make_shared<const KeyframeClip>(*clip), "puppet", "wave");
    REQUIRE(bound.has_value());
    const AnimationClipRef ref = AnimationClipRef::keyframes(std::make_shared<const BoundClip>(std::move(*bound)));
    const std::span<const ClipEvent> fromRef = ref.events();
    CHECK(std::vector<ClipEvent>(fromRef.begin(), fromRef.end()) == expected);
}

SCHUIMM_TEST(Clip_RejectsBadDocuments)
{
    const auto key = [](std::string_view property, std::string_view keys) { return decodeClipText(clipWith(trackOf(property, keys))); };
    CHECK(failsWith(decodeClipText(R"({ "version": 1, "length": 10, "loop": true, "tracks": [] })"), "fps: missing required property"));
    CHECK(failsWith(decodeClipText(R"({ "version": 1, "fps": 0, "length": 10, "loop": true, "tracks": [] })"),
                    "fps: must be an integer from 1 to 240"));
    CHECK(failsWith(decodeClipText(R"({ "version": 1, "fps": 10, "length": 0, "loop": true, "tracks": [] })"),
                    "length: must be an integer from 1 to 1048576"));
    CHECK(failsWith(decodeClipText(R"({ "version": 1, "fps": 10, "length": 2, "tracks": [] })"), "loop: missing required property"));
    CHECK(failsWith(decodeClipText(clipWith("")), "tracks: a clip needs at least one track"));
    CHECK(failsWith(decodeClipText(R"({ "version": 1, "fps": 10, "length": 2, "loop": true, "frames": [] })"),
                    "frames: unknown property"));
    CHECK(failsWith(key("size", R"({ "frame": 0, "value": 1 })"), "tracks[0].property: unknown property 'size'"));
    CHECK(failsWith(decodeClipText(clipWith(R"({ "node": "a", "property": "opacity", "keyframes": [] })")),
                    "tracks[0].keyframes: a track needs at least one keyframe"));
    CHECK(failsWith(decodeClipText(clipWith(concat(trackOf("opacity", R"({ "frame": 0, "value": 1 })"), ", ",
                                                   trackOf("opacity", R"({ "frame": 0, "value": 0 })")))),
                    "tracks[1]: node 'a' already has a track for opacity (tracks[0])"));
    // Keyframes: order, range, values, interpolation.
    CHECK(failsWith(key("opacity", R"({ "frame": 4, "value": 1 }, { "frame": 4, "value": 0 })"),
                    "tracks[0].keyframes[1].frame: keyframes must be in increasing frame order: frame 4 follows frame 4"));
    CHECK(failsWith(key("opacity", R"({ "frame": 4, "value": 1 }, { "frame": 2, "value": 0 })"),
                    "frame 2 follows frame 4"));
    CHECK(failsWith(key("opacity", R"({ "frame": 11, "value": 1 })"),
                    "tracks[0].keyframes[0].frame: must be an integer from 0 to 10, found 11"));
    CHECK(failsWith(key("opacity", R"({ "frame": -1, "value": 1 })"), "tracks[0].keyframes[0].frame"));
    CHECK(key("opacity", R"({ "frame": 10, "value": 1 })").has_value()); // On the clip's end.
    CHECK(failsWith(key("opacity", R"({ "frame": 0 })"), "tracks[0].keyframes[0].value: missing required property"));
    CHECK(failsWith(key("opacity", R"({ "frame": 0, "value": 2 })"), "tracks[0].keyframes[0].value: must be from 0 to 1"));
    CHECK(failsWith(key("position", R"({ "frame": 0, "value": null })"), "tracks[0].keyframes[0].value"));
    CHECK(failsWith(key("tint", R"({ "frame": 0, "value": "#12345" })"), "is not an opaque colour"));
    CHECK(failsWith(key("rotation", R"({ "frame": 0, "value": 1, "interpolation": "cubic" })"),
                    "tracks[0].keyframes[0].interpolation: unknown interpolation 'cubic'"));
    CHECK(failsWith(key("draw_order", R"({ "frame": 0, "value": 1, "interpolation": "linear" })"),
                    "tracks[0].keyframes[0].interpolation: draw_order only changes in steps: 'linear' is not possible"));
    CHECK(failsWith(key("sprite", R"({ "frame": 0, "value": null, "interpolation": "ease_in" })"),
                    "sprite only changes in steps"));
    CHECK(key("visible", R"({ "frame": 0, "value": true, "interpolation": "step" })").has_value());
    CHECK(failsWith(key("sprite", R"({ "frame": 0, "value": { "sheet": "p", "sprite": "nose" } })"),
                    "tracks[0].keyframes[0].value.sprite: spritesheet 'p' (Sheets/puppet.sprites.json) has no sprite 'nose'"));
    CHECK(failsWith(key("sprite", R"({ "frame": 0, "value": "mouth_open" })"), "tracks[0].keyframes[0].value"));
    CHECK(failsWith(key("opacity", R"({ "frame": 0, "value": 1, "hold": 1 })"), "tracks[0].keyframes[0].hold: unknown property"));
    // Limits: 4096 tracks of 17 keyframes pass 65 536 keyframes in tracks[3855] (short arrays keep
    // the document quick to parse).
    std::string keys;
    for (std::size_t i = 0; i < 17; ++i) keys += concat(i == 0 ? "" : ", ", R"({ "frame": )", i, R"(, "value": 1 })");
    std::string tracks;
    for (std::size_t i = 0; i < maxClipTracks; ++i) tracks += concat(i == 0 ? "" : ", ", trackOf("opacity", keys, concat("n", i)));
    const std::string longClip = concat(R"({ "version": 1, "fps": 10, "length": 100, "loop": true, "tracks": [ )", tracks, " ] }");
    CHECK(failsWith(decodeClipText(longClip), "tracks[3855].keyframes: a clip has at most 65536 keyframes in all its tracks"));
    CHECK(failsWith(decodeClipText(concat(R"({ "version": 1, "fps": 10, "length": 100, "loop": true, "tracks": [ )", tracks, ", ",
                                          trackOf("opacity", keys, "x"), " ] }")),
                    "tracks: a clip has at most 4096 tracks, found 4097"));
}

SCHUIMM_TEST(Clip_BindingResolvesNodesAndRejectsUnknownOnes)
{
    const Rig rig = rigOf(chain);
    const auto clip = clipOf(clipWith(concat(trackOf("opacity", R"({ "frame": 0, "value": 1 })", "c"), ", ",
                                             trackOf("rotation", R"({ "frame": 0, "value": 1 })", "a"))));
    const auto ok = bindClip(rig, clip, "puppet", "wave.clip.json");
    REQUIRE(ok.has_value());
    CHECK(ok->trackNodes == (std::vector<std::uint32_t>{2, 0}));
    CHECK(ok->clip == clip);
    const auto wrong = bindClip(rig, clipOf(clipWith(trackOf("opacity", R"({ "frame": 0, "value": 1 })", "head"))),
                                "puppet", "Actors/P/wave.clip.json");
    CHECK(failsWith(wrong, "Actors/P/wave.clip.json: tracks[0].node: rig 'puppet' has no node 'head' (the clip does not fit the rig)"));
}

// --- Sampling ---

SCHUIMM_TEST(Clip_SamplesHoldStepLinearAndEasings)
{
    const auto clip = clipOf(clipWith(concat(
        trackOf("rotation", R"({ "frame": 2, "value": 10 }, { "frame": 6, "value": 30, "interpolation": "step" },
                               { "frame": 8, "value": 50, "interpolation": "ease_in" }, { "frame": 10, "value": 70 })"),
        ", ", trackOf("position", R"({ "frame": 0, "value": [0, 0], "interpolation": "ease_out" }, { "frame": 4, "value": [8, -4],
                                      "interpolation": "ease_in_out" }, { "frame": 8, "value": [0, 0] })"),
        ", ", trackOf("draw_order", R"({ "frame": 0, "value": 3 }, { "frame": 5, "value": -2 })"))));
    const Track& rotation = clip->tracks[0];
    // Before the first keyframe: its value.
    CHECK_EQ(sampleTrack(rotation, 0).scalar, 10.0f);
    CHECK_EQ(sampleTrack(rotation, 2 * U - 1).scalar, 10.0f);
    // Linear between frames 2 and 6, driven by the exact fractional position.
    CHECK_EQ(sampleTrack(rotation, 2 * U).scalar, 10.0f);
    CHECK_NEAR(sampleTrack(rotation, 3 * U).scalar, 15.0f, 1e-5);
    CHECK_NEAR(sampleTrack(rotation, 3 * U + U / 2).scalar, 17.5f, 1e-5);
    CHECK_NEAR(sampleTrack(rotation, 6 * U - 1).scalar, 30.0f, 1e-4);
    // Step from frame 6: holds until frame 8 exactly.
    CHECK_EQ(sampleTrack(rotation, 6 * U).scalar, 30.0f);
    CHECK_EQ(sampleTrack(rotation, 8 * U - 1).scalar, 30.0f);
    CHECK_EQ(sampleTrack(rotation, 8 * U).scalar, 50.0f);
    // Ease in (t^2) from 50 to 70: halfway is a quarter.
    CHECK_NEAR(sampleTrack(rotation, 9 * U).scalar, 55.0f, 1e-5);
    // The keyframe on the clip's end, and after the last keyframe.
    CHECK_EQ(sampleTrack(rotation, 10 * U).scalar, 70.0f);
    CHECK_EQ(sampleTrack(rotation, 100 * U).scalar, 70.0f);
    // Ease out (1 - (1 - t)^2) and ease in-out on both axes.
    const Track& position = clip->tracks[1];
    CHECK(near(sampleTrack(position, 2 * U).vector, Vec2{6.0f, -3.0f}));
    CHECK(near(sampleTrack(position, 5 * U).vector, Vec2{8.0f - 8.0f * 0.125f, -4.0f + 4.0f * 0.125f}));
    CHECK(near(sampleTrack(position, 7 * U).vector, Vec2{8.0f * 0.125f, -4.0f * 0.125f}));
    // Discrete values step at their keyframe.
    const Track& order = clip->tracks[2];
    CHECK_EQ(sampleTrack(order, 5 * U - 1).integer, 3);
    CHECK_EQ(sampleTrack(order, 5 * U).integer, -2);
}

SCHUIMM_TEST(Clip_RotationIsNeverWrappedAndLoopsDoNotWrapAround)
{
    const auto clip = clipOf(clipWith(concat(trackOf("rotation", R"({ "frame": 0, "value": 0 }, { "frame": 8, "value": 720 })"),
                                             ", ", trackOf("tint", R"({ "frame": 0, "value": "#FF0000" }, { "frame": 8, "value": "#0000FF" })")),
                                      "true"));
    const Track& rotation = clip->tracks[0];
    // Two whole turns: halfway is 360 degrees, not 0 and not a shortest path.
    CHECK_NEAR(sampleTrack(rotation, 4 * U).scalar, 360.0f, 1e-4);
    CHECK_NEAR(sampleTrack(rotation, 6 * U).scalar, 540.0f, 1e-4);
    // After the last keyframe of a looping clip: the last value, no blend back to the first.
    CHECK_EQ(sampleTrack(rotation, 9 * U).scalar, 720.0f);
    CHECK_EQ(sampleTrack(rotation, 10 * U - 1).scalar, 720.0f);
    // Tints blend per channel.
    const KeyValue tint = sampleTrack(clip->tracks[1], 2 * U);
    CHECK_NEAR(tint.tint[0], 0.75f, 1e-6);
    CHECK_NEAR(tint.tint[1], 0.0f, 1e-6);
    CHECK_NEAR(tint.tint[2], 0.25f, 1e-6);
}

// --- Pose evaluation ---

SCHUIMM_TEST(Pose_RestPoseWithoutContributions)
{
    const Rig rig = rigOf(rigWith(R"({ "name": "a", "position": [3, 4], "rotation": 90, "sprite": { "sheet": "p", "sprite": "head" } },
                                    { "name": "b", "parent": "a", "position": [10, 0] })"));
    Pose pose;
    pose.evaluate(rig, {});
    REQUIRE(pose.nodes().size() == 2);
    CHECK(pose.nodes()[0].local.sprite == &*rig.nodes[0].restSprite);
    // b's origin: a rotated 90 degrees clockwise (y down) moves (10, 0) to (0, 10).
    CHECK(near(pose.nodes()[1].world.apply({0.0f, 0.0f}), Vec2{3.0f, 14.0f}));
    // Only a has a sprite: its pivot (8, 16) lands on its origin.
    REQUIRE(pose.drawOrder().size() == 1);
    CHECK(near(pose.spriteTransform(0).apply({8.0f, 16.0f}), Vec2{3.0f, 4.0f}));
    // The sprite's top-left corner (-8, -16 from the pivot) turned 90 degrees clockwise.
    CHECK(near(pose.spriteTransform(0).apply({0.0f, 0.0f}), Vec2{3.0f + 16.0f, 4.0f - 8.0f}));
}

SCHUIMM_TEST(Pose_HierarchyComposesTransformsInOrder)
{
    // Parent scaled (2, 1) then a child rotated 90 degrees with its own position: the child's
    // local x axis turns into the parent's y axis, which the parent's scale does not stretch.
    const Rig rig = rigOf(rigWith(R"({ "name": "a", "position": [100, 50], "scale": [2, 1] },
                                    { "name": "b", "parent": "a", "position": [5, 5], "rotation": 90 },
                                    { "name": "c", "parent": "b", "position": [10, 0] })"));
    Pose pose;
    pose.evaluate(rig, {});
    const auto nodes = pose.nodes();
    // b's origin: (5, 5) scaled by (2, 1) and moved: (110, 55).
    CHECK(near(nodes[1].world.apply({0.0f, 0.0f}), Vec2{110.0f, 55.0f}));
    // c is 10 along b's x axis = b's parent's +y: unscaled.
    CHECK(near(nodes[2].world.apply({0.0f, 0.0f}), Vec2{110.0f, 65.0f}));
    // A point along c's y axis = b's -x = a's -x direction: scaled by 2.
    CHECK(near(nodes[2].world.apply({0.0f, 1.0f}), Vec2{108.0f, 65.0f}));
    // The composed matrix equals the explicit product, in order.
    const Transform2D expected = nodeLocalTransform(nodes[0].local) * nodeLocalTransform(nodes[1].local) *
                                 nodeLocalTransform(nodes[2].local);
    CHECK(approxEqual(nodes[2].world, expected, 1e-4f));
}

SCHUIMM_TEST(Pose_NonUniformParentScaleShearsARotatedChild)
{
    // A child rotated 45 degrees inside a parent scaled (2, 1): the child's axes are no longer
    // perpendicular. Decomposing into position, rotation and scale would lose that.
    const Rig rig = rigOf(rigWith(R"({ "name": "a", "scale": [2, 1] },
                                    { "name": "b", "parent": "a", "rotation": 45, "sprite": { "image": "Images/arm.png" } })"));
    Pose pose;
    pose.evaluate(rig, {});
    const Transform2D world = pose.nodes()[1].world;
    const Vec2 xAxis = world.applyVector({1.0f, 0.0f});
    const Vec2 yAxis = world.applyVector({0.0f, 1.0f});
    const float h = std::sqrt(0.5f);
    CHECK(near(xAxis, Vec2{2.0f * h, h}));
    CHECK(near(yAxis, Vec2{-2.0f * h, h}));
    // Not perpendicular: sheared.
    CHECK(std::fabs(xAxis.x * yAxis.x + xAxis.y * yAxis.y) > 1.0f);
    // The sprite's quad corners follow the same matrix (pivot [0, 0] at the origin).
    CHECK(near(pose.spriteTransform(1).apply({8.0f, 30.0f}), world.apply({8.0f, 30.0f})));
    CHECK(near(pose.spriteTransform(1).apply({8.0f, 0.0f}), Vec2{16.0f * h, 8.0f * h}));
}

SCHUIMM_TEST(Pose_FlipsMirrorTheNodeAndItsChildren)
{
    const Rig rig = rigOf(rigWith(R"({ "name": "a", "flip_x": true, "sprite": { "sheet": "p", "sprite": "torso" } },
                                    { "name": "b", "parent": "a", "position": [6, -2], "flip_y": true })"));
    Pose pose;
    pose.evaluate(rig, {});
    // The torso's pivot (10, 40) stays on the origin; its left edge goes right.
    CHECK(near(pose.spriteTransform(0).apply({10.0f, 40.0f}), Vec2{0.0f, 0.0f}));
    CHECK(near(pose.spriteTransform(0).apply({0.0f, 40.0f}), Vec2{10.0f, 0.0f}));
    // The child is mirrored with its parent, then flips its own y.
    CHECK(near(pose.nodes()[1].world.apply({0.0f, 0.0f}), Vec2{-6.0f, -2.0f}));
    CHECK(near(pose.nodes()[1].world.apply({1.0f, 1.0f}), Vec2{-7.0f, -3.0f}));
}

SCHUIMM_TEST(Pose_VisibilityOpacityAndTintAreInherited)
{
    const Rig rig = rigOf(rigWith(R"({ "name": "a", "opacity": 0.5, "tint": "#FF8000", "sprite": { "sheet": "p", "sprite": "torso" } },
                                    { "name": "b", "parent": "a", "opacity": 0.5, "tint": "#8080FF", "sprite": { "sheet": "p", "sprite": "head" } },
                                    { "name": "c", "parent": "b", "visible": false },
                                    { "name": "d", "parent": "c", "sprite": { "sheet": "p", "sprite": "head" } },
                                    { "name": "e", "parent": "a", "opacity": 0, "sprite": { "sheet": "p", "sprite": "head" } })"));
    Pose pose;
    pose.evaluate(rig, {});
    const auto nodes = pose.nodes();
    CHECK_NEAR(nodes[1].opacity, 0.25f, 1e-6);
    CHECK_NEAR(nodes[1].tint[0], 128.0f / 255.0f, 1e-6);
    CHECK_NEAR(nodes[1].tint[1], (128.0f / 255.0f) * (128.0f / 255.0f), 1e-6);
    CHECK_NEAR(nodes[1].tint[2], 0.0f, 1e-6);
    // An invisible node hides its descendants, whatever their own visibility.
    CHECK(!nodes[2].visible);
    CHECK(nodes[3].local.visible && !nodes[3].visible);
    // Drawn: shown, with a sprite and some opacity.
    CHECK(std::vector<std::size_t>(pose.drawOrder().begin(), pose.drawOrder().end()) == (std::vector<std::size_t>{0, 1}));
}

SCHUIMM_TEST(Pose_DrawOrderIsIndependentOfTheHierarchy)
{
    const Rig rig = rigOf(rigWith(R"({ "name": "torso", "sprite": { "sheet": "p", "sprite": "torso" } },
                                    { "name": "arm_back", "parent": "torso", "draw_order": -1, "sprite": { "image": "Images/arm.png" } },
                                    { "name": "head", "parent": "torso", "draw_order": 1, "sprite": { "sheet": "p", "sprite": "head" } },
                                    { "name": "hand", "parent": "arm_back", "sprite": { "image": "Images/arm.png" } },
                                    { "name": "arm_front", "parent": "torso", "sprite": { "image": "Images/arm.png" } })"));
    Pose pose;
    pose.evaluate(rig, {});
    // By draw_order, ties in declaration order: a child may be behind its parent.
    CHECK(std::vector<std::size_t>(pose.drawOrder().begin(), pose.drawOrder().end()) ==
          (std::vector<std::size_t>{1, 0, 3, 4, 2}));
    // A clip swaps the back arm to the front.
    const BoundClip swap = bound(rig, clipWith(trackOf("draw_order", R"({ "frame": 0, "value": 2 })", "arm_back")));
    const PoseContribution contribution{&swap, 0};
    pose.evaluate(rig, std::span(&contribution, 1));
    CHECK(std::vector<std::size_t>(pose.drawOrder().begin(), pose.drawOrder().end()) ==
          (std::vector<std::size_t>{0, 3, 4, 2, 1}));
}

SCHUIMM_TEST(Pose_LatestStartedContributionWinsPerProperty)
{
    const Rig rig = rigOf(rigWith(R"({ "name": "a", "rotation": 7, "opacity": 0.9 }, { "name": "b", "parent": "a" })"));
    // An older clip animates rotation and position of a; a newer one only rotation of a and b.
    const BoundClip older = bound(rig, clipWith(concat(trackOf("rotation", R"({ "frame": 0, "value": 10 })"), ", ",
                                                       trackOf("position", R"({ "frame": 0, "value": [1, 2] })"))));
    const BoundClip newer = bound(rig, clipWith(concat(trackOf("rotation", R"({ "frame": 0, "value": 20 })"), ", ",
                                                       trackOf("rotation", R"({ "frame": 0, "value": 30 })", "b"))));
    Pose pose;
    const PoseContribution both[] = {{&older, 0}, {&newer, 0}};
    pose.evaluate(rig, both);
    CHECK_EQ(pose.nodes()[0].local.rotation, 20.0f);              // The newer one.
    CHECK(pose.nodes()[0].local.position == (Vec2{1.0f, 2.0f}));   // Only the older animates it.
    CHECK_EQ(pose.nodes()[0].local.opacity, 0.9f);                 // Nobody: the rest pose.
    CHECK_EQ(pose.nodes()[1].local.rotation, 30.0f);
    // The other way round, the older one's rotation is overridden by nothing: it wins.
    const PoseContribution reversed[] = {{&newer, 0}, {&older, 0}};
    pose.evaluate(rig, reversed);
    CHECK_EQ(pose.nodes()[0].local.rotation, 10.0f);
    // Every evaluation starts from the rest pose: without contributions, nothing is left over.
    pose.evaluate(rig, {});
    CHECK_EQ(pose.nodes()[0].local.rotation, 7.0f);
    CHECK(pose.nodes()[0].local.position == (Vec2{0.0f, 0.0f}));
    CHECK_EQ(pose.nodes()[1].local.rotation, 0.0f);
    // A null clip contributes nothing.
    const PoseContribution none[] = {{nullptr, 0}};
    pose.evaluate(rig, none);
    CHECK_EQ(pose.nodes()[0].local.rotation, 7.0f);
}

SCHUIMM_TEST(Pose_SpriteTracksSwitchArtworkAndCanHideIt)
{
    const Rig rig = rigOf(rigWith(R"({ "name": "a", "sprite": { "sheet": "p", "sprite": "mouth_shut" } })"));
    const BoundClip talk = bound(rig, clipWith(trackOf("sprite", R"({ "frame": 2, "value": { "sheet": "p", "sprite": "mouth_open" } },
                                                                    { "frame": 4, "value": null })")));
    Pose pose;
    const auto at = [&](std::uint64_t position) {
        const PoseContribution contribution{&talk, position};
        pose.evaluate(rig, std::span(&contribution, 1));
        return pose.nodes()[0].local.sprite;
    };
    // Before the first keyframe the first keyframe's sprite holds (the track controls it).
    REQUIRE(at(0) != nullptr);
    CHECK(at(0)->source == (RectI{0, 0, 8, 4}));
    CHECK(at(3 * U)->pivot == (Vec2{4.0f, 2.0f}));
    CHECK(at(4 * U) == nullptr);
    CHECK(pose.drawOrder().empty());
    CHECK(!pose.bounds().has_value());
    pose.evaluate(rig, {});
    CHECK(pose.nodes()[0].local.sprite->source == (RectI{8, 0, 8, 2}));
}

SCHUIMM_TEST(Pose_InterpolatesAtFractionalPositions)
{
    const Rig rig = rigOf(rigWith(R"({ "name": "a", "sprite": { "sheet": "p", "sprite": "head" } })"));
    const BoundClip slide = bound(rig, clipWith(concat(trackOf("position", R"({ "frame": 0, "value": [0, 0] }, { "frame": 10, "value": [100, 0] })"),
                                                       ", ", trackOf("scale", R"({ "frame": 0, "value": [1, 1] }, { "frame": 10, "value": [3, 0.5] })"))));
    Pose pose;
    // 0.6 of a timeline frame (0.025 s at 24 FPS): 6 pixels, not a whole-frame step.
    const PoseContribution contribution{&slide, 6 * U / 10};
    pose.evaluate(rig, std::span(&contribution, 1));
    CHECK(near(pose.nodes()[0].local.position, Vec2{6.0f, 0.0f}));
    CHECK(near(pose.nodes()[0].local.scale, Vec2{1.12f, 0.97f}));
    // The head's pivot (8, 16) stays on the node's origin; its corners scale about it.
    CHECK(near(pose.spriteTransform(0).apply({8.0f, 16.0f}), Vec2{6.0f, 0.0f}));
    CHECK(near(pose.spriteTransform(0).apply({0.0f, 0.0f}), Vec2{6.0f - 8.0f * 1.12f, -16.0f * 0.97f}));
    const auto box = pose.bounds();
    REQUIRE(box.has_value());
    CHECK_NEAR(box->x, 6.0 - 8.0 * 1.12, 1e-4);
    CHECK_NEAR(box->width, 16.0 * 1.12, 1e-4);
    CHECK_NEAR(box->height, 16.0 * 0.97, 1e-4);
    // Bounds through an outer transform (an actor's placement): translated and scaled.
    const auto outer = pose.bounds(Transform2D::translation({100.0f, 200.0f}) * Transform2D::scaling(2.0f, 2.0f));
    REQUIRE(outer.has_value());
    CHECK_NEAR(outer->x, 100.0 + 2.0 * (6.0 - 8.0 * 1.12), 1e-3);
    CHECK_NEAR(outer->y, 200.0 - 2.0 * 16.0 * 0.97, 1e-3);
}

SCHUIMM_TEST(Pose_EvaluationIsDeterministicAndReusesItsBuffers)
{
    const Rig rig = rigOf(rigWith(R"({ "name": "a", "sprite": { "sheet": "p", "sprite": "torso" } },
                                    { "name": "b", "parent": "a", "sprite": { "sheet": "p", "sprite": "head" } },
                                    { "name": "c", "parent": "b", "draw_order": -3, "sprite": { "image": "Images/arm.png" } })"));
    const BoundClip wobble = bound(rig, clipWith(concat(trackOf("rotation", R"({ "frame": 0, "value": -30, "interpolation": "ease_in_out" }, { "frame": 10, "value": 30 })", "b"),
                                                        ", ", trackOf("scale", R"({ "frame": 0, "value": [1, 1] }, { "frame": 10, "value": [2, 0.5] })"))));
    Pose pose;
    Pose other;
    PoseContribution contribution{&wobble, 0};
    pose.evaluate(rig, std::span(&contribution, 1));
    const auto* nodesBefore = pose.nodes().data();
    const auto* orderBefore = pose.drawOrder().data();
    for (std::uint64_t step = 0; step < 100; ++step) {
        contribution.position = step * U / 10;
        pose.evaluate(rig, std::span(&contribution, 1));
        other.evaluate(rig, std::span(&contribution, 1));
        CHECK(pose.nodes().data() == nodesBefore);
        CHECK(pose.drawOrder().data() == orderBefore);
        for (std::size_t i = 0; i < 3; ++i) CHECK(pose.nodes()[i].world == other.nodes()[i].world);
    }
}

SCHUIMM_TEST(Pose_SingularTransformsDrawNothingVisibleButStayFinite)
{
    const Rig rig = rigOf(rigWith(R"({ "name": "a", "scale": [0, 1], "sprite": { "sheet": "p", "sprite": "head" } })"));
    Pose pose;
    pose.evaluate(rig, {});
    CHECK(!pose.spriteTransform(0).inverse().has_value());
    const auto box = pose.bounds();
    REQUIRE(box.has_value());
    CHECK_EQ(box->width, 0.0f);
}

// --- Loading through shared caches ---

SCHUIMM_TEST(Rig_LoadsRigsAndClipsFromAssets)
{
    const std::string root = test::makeScratchDirectory("rigs");
    const auto png = test::testAssetLocator().readBytes(test::assetPath("Images/rgba_4x2.png"));
    REQUIRE(png.has_value());
    REQUIRE(fs::createDirectories(path::join(root, "Puppet")).has_value());
    REQUIRE(fs::writeFile(path::join(root, "Puppet/parts.png"), *png).has_value());
    REQUIRE(fs::writeFile(path::join(root, "Puppet/parts.sprites.json"), bytesOf(R"({ "version": 1,
        "pages": { "p": "Puppet/parts.png" },
        "grids": [ { "page": "p", "origin": [0, 0], "cell_size": [2, 2], "columns": 2, "rows": 1, "names": ["body", "head"] } ] })"))
                .has_value());
    REQUIRE(fs::writeFile(path::join(root, "Puppet/puppet.rig.json"), bytesOf(R"({ "version": 1,
        "spritesheets": { "parts": "Puppet/parts.sprites.json" },
        "nodes": [ { "name": "body", "sprite": { "sheet": "parts", "sprite": "body" } },
                   { "name": "head", "parent": "body", "position": [0, -2], "sprite": { "sheet": "parts", "sprite": "head" } } ] })"))
                .has_value());
    REQUIRE(fs::writeFile(path::join(root, "Puppet/nod.clip.json"), bytesOf(R"({ "version": 1, "fps": 12, "length": 12, "loop": true,
        "spritesheets": { "parts": "Puppet/parts.sprites.json" },
        "tracks": [ { "node": "head", "property": "rotation", "keyframes": [ { "frame": 0, "value": 0 }, { "frame": 6, "value": 15 },
                                                                            { "frame": 12, "value": 0 } ] },
                    { "node": "head", "property": "sprite", "keyframes": [ { "frame": 0, "value": { "sheet": "parts", "sprite": "body" } },
                                                                          { "frame": 6, "value": { "image": "Puppet/parts.png" } } ] } ] })"))
                .has_value());

    const AssetLocator locator = AssetLocator::create(root).value();
    ResourceCache<ImageInfo> images(locator, loadImageInfo);
    ResourceCache<SpriteSheet> sheets(locator, [&images](const AssetLocator& l, const AssetPath& p) {
        return loadSpriteSheet(l, p, images);
    });
    const SpriteSheetFunction sheetOf = [&sheets](const AssetPath& p) { return sheets.load(ResourceId<SpriteSheet>(p)); };
    const auto rig = loadRig(locator, test::assetPath("Puppet/puppet.rig.json"), images, sheetOf);
    REQUIRE(rig.has_value());
    const auto clip = loadKeyframeClip(locator, test::assetPath("Puppet/nod.clip.json"), images, sheetOf);
    REQUIRE(clip.has_value());
    // One sheet and one image header, shared.
    CHECK_EQ(sheets.size(), std::size_t{1});
    CHECK_EQ(images.size(), std::size_t{1});
    CHECK(clip->images == std::vector<AssetPath>{test::assetPath("Puppet/parts.png")});
    const auto boundClip = bindClip(*rig, std::make_shared<const KeyframeClip>(*clip), "puppet", "nod");
    REQUIRE(boundClip.has_value());
    Pose pose;
    const PoseContribution contribution{&*boundClip, 3 * U};
    pose.evaluate(*rig, std::span(&contribution, 1));
    CHECK_NEAR(pose.nodes()[1].local.rotation, 7.5f, 1e-5);
    CHECK(pose.nodes()[1].local.sprite->source == (RectI{0, 0, 2, 2}));
    const auto missing = loadRig(locator, test::assetPath("Puppet/none.rig.json"), images, sheetOf);
    CHECK(!missing.has_value());
}

// Whole quarter turns are exact (no sin(pi) residue), in either direction and over many turns.
SCHUIMM_TEST(Pose_QuarterTurnsAreExact)
{
    for (const float degrees : {90.0f, 180.0f, 270.0f, -90.0f, -180.0f, 720.0f, 3690.0f}) {
        NodeValues values;
        values.rotation = degrees;
        const Transform2D local = nodeLocalTransform(values);
        const Vec2 p = local.apply({1.0f, 0.0f});
        const double radians = static_cast<double>(degrees) * std::numbers::pi / 180.0;
        CHECK_EQ(p.x, static_cast<float>(std::lround(std::cos(radians))));
        CHECK_EQ(p.y, static_cast<float>(std::lround(std::sin(radians))));
    }
    NodeValues turned;
    turned.rotation = 45.0f;
    CHECK(near(nodeLocalTransform(turned).apply({1.0f, 0.0f}), {std::sqrt(0.5f), std::sqrt(0.5f)}));
}

// --- Numerical limits of evaluated geometry (Pose.h, "Numerical limits") ---

namespace {

// `levels` nodes n0 -> n1 -> ..., each scaled by `scale` and offset by `step` in its parent, the
// last one with the head sprite (16 x 16, pivot (8, 16)).
std::string chainOf(int levels, double scale, double step = 0.0)
{
    std::string nodes;
    for (int i = 0; i < levels; ++i) {
        if (i > 0) nodes += ", ";
        nodes += concat(R"({ "name": "n)", i, R"(", "scale": [)", scale, ", ", scale, R"(], "position": [)", step, R"(, 0])");
        if (i > 0) nodes += concat(R"(, "parent": "n)", i - 1, R"(")");
        if (i == levels - 1) nodes += R"(, "sprite": { "sheet": "p", "sprite": "head" })";
        nodes += " }";
    }
    return rigWith(nodes);
}

bool drawn(const Pose& pose, std::size_t node)
{
    return std::ranges::find(pose.drawOrder(), node) != pose.drawOrder().end();
}

} // namespace

SCHUIMM_TEST(Pose_DeepHierarchiesWithOrdinaryScalesStayValid)
{
    const Rig rig = rigOf(chainOf(64, 1.05, 3.0));
    Pose pose;
    pose.evaluate(rig, {});
    for (const EvaluatedNode& node : pose.nodes()) CHECK(node.valid);
    CHECK(drawn(pose, 63));
    const float expected = static_cast<float>(std::pow(1.05, 64));
    CHECK(std::fabs(pose.nodes()[63].world.a / expected - 1.0f) < 1e-4f);
    const auto box = pose.bounds();
    REQUIRE(box.has_value());
    CHECK(std::isfinite(box->width) && std::isfinite(box->x));
}

// Each scale is allowed (1000), but they multiply: 32 x 1000^3 would be 32 billion pixels, 1000^13
// beyond any float. Such nodes have no geometry; nothing non-finite reaches drawing or bounds.
SCHUIMM_TEST(Pose_ComposedScalesBeyondTheLimitsHaveNoGeometry)
{
    for (const int levels : {3, 13, 64}) {
        const Rig rig = rigOf(chainOf(levels, 1000.0));
        Pose pose;
        pose.evaluate(rig, {});
        CHECK(pose.nodes()[0].valid);  // 1000: fine.
        CHECK(!pose.nodes()[1].valid); // 10^6: beyond maxRigLinearFactor.
        for (std::size_t i = 1; i < pose.nodes().size(); ++i) {
            CHECK(!pose.nodes()[i].valid); // Invalid parents make every descendant invalid.
            CHECK(pose.nodes()[i].world.isFinite());
        }
        CHECK(pose.drawOrder().empty());
        CHECK(!pose.bounds().has_value());
    }
    // An origin beyond maxRigExtent: invalid, though each offset is an allowed coordinate.
    const Rig far = rigOf(rigWith(R"({ "name": "a", "position": [1000000, 0] },
        { "name": "b", "parent": "a", "position": [100000, 0], "sprite": { "sheet": "p", "sprite": "head" } })"));
    Pose pose;
    pose.evaluate(far, {});
    CHECK(pose.nodes()[0].valid);
    CHECK(!pose.nodes()[1].valid);
    CHECK(pose.drawOrder().empty());
}

// A valid node whose sprite would reach beyond maxRigExtent is not drawn, but still places its
// children; an artwork-free node does too.
SCHUIMM_TEST(Pose_OversizedSpritesAreNotDrawnButTheirNodesStillPlaceChildren)
{
    // "big" sits 1000000 pixels out (a valid origin) with a scale of 10000 x 1000: its 20-pixel
    // torso would reach 1100000, beyond maxRigExtent. "small" is placed back near the origin.
    const Rig rig = rigOf(rigWith(R"({ "name": "frame", "scale": [1000, 1000] },
        { "name": "big", "parent": "frame", "position": [1000, 0], "scale": [10, 1], "sprite": { "sheet": "p", "sprite": "torso" } },
        { "name": "small", "parent": "big", "position": [-100, 0], "scale": [0.001, 0.001], "sprite": { "sheet": "p", "sprite": "head" } })"));
    Pose pose;
    pose.evaluate(rig, {});
    CHECK(pose.nodes()[0].valid); // Artwork-free.
    CHECK(pose.nodes()[1].valid);
    CHECK(!drawn(pose, 1));
    CHECK(pose.nodes()[2].valid);
    CHECK(drawn(pose, 2));
    CHECK(near(pose.nodes()[2].world.apply({0, 0}), {0, 0}, 1e-2f));
    const auto box = pose.bounds();
    REQUIRE(box.has_value());
    CHECK(box->width <= 200.0f && box->height <= 200.0f);
}

// Two channels scaling different levels: each alone is fine, together they exceed the limits;
// and an animation that passes through unsupported geometry recovers when it comes back.
SCHUIMM_TEST(Pose_ChannelsAndInterpolationCanLeaveAndReenterTheLimits)
{
    const Rig rig = rigOf(rigWith(R"({ "name": "a" }, { "name": "b", "parent": "a", "sprite": { "sheet": "p", "sprite": "head" } })"));
    const BoundClip outer = bound(rig, clipWith(trackOf("scale", R"({ "frame": 0, "value": [300, 300] })")));
    const BoundClip inner = bound(rig, clipWith(trackOf("scale", R"({ "frame": 0, "value": [300, 300] })", "b")));
    Pose pose;
    const PoseContribution one[] = {{&outer, 0}};
    pose.evaluate(rig, one);
    CHECK(pose.nodes()[1].valid);
    CHECK(drawn(pose, 1));
    const PoseContribution both[] = {{&outer, 0}, {&inner, 0}};
    pose.evaluate(rig, both); // 90000.
    CHECK(!pose.nodes()[1].valid);
    CHECK(!drawn(pose, 1));
    const BoundClip grow = bound(rig, clipWith(trackOf("scale", R"({ "frame": 0, "value": [1, 1] }, { "frame": 5, "value": [1000, 1000] },
                                                                      { "frame": 10, "value": [1, 1] })")));
    const BoundClip child = bound(rig, clipWith(trackOf("scale", R"({ "frame": 0, "value": [200, 200] })", "b")));
    for (const auto& [frame, valid] : {std::pair{0u, true}, std::pair{5u, false}, std::pair{10u, true}, std::pair{1u, true}}) {
        const PoseContribution moment[] = {{&grow, std::uint64_t{frame} * U}, {&child, 0}};
        pose.evaluate(rig, moment);
        CHECK_EQ(pose.nodes()[1].valid, valid);
        CHECK_EQ(drawn(pose, 1), valid);
    }
}

// Zero and negative scales are valid: a zero scale is singular (drawn as nothing, never picked),
// a negative one mirrors.
SCHUIMM_TEST(Pose_ZeroAndNegativeScalesAreValid)
{
    const Rig rig = rigOf(rigWith(R"({ "name": "a", "scale": [0, 1], "sprite": { "sheet": "p", "sprite": "head" } },
        { "name": "b", "scale": [-2, 3], "sprite": { "sheet": "p", "sprite": "head" } },
        { "name": "c", "parent": "a", "position": [5, 0], "sprite": { "sheet": "p", "sprite": "head" } })"));
    Pose pose;
    pose.evaluate(rig, {});
    for (const EvaluatedNode& node : pose.nodes()) CHECK(node.valid);
    CHECK(drawn(pose, 0));
    CHECK(!pose.spriteTransform(0).inverse().has_value());
    CHECK(pose.spriteTransform(1).inverse().has_value());
    CHECK(near(pose.spriteTransform(1).apply({0, 0}), {16, -48}));
    CHECK(!pose.spriteTransform(2).inverse().has_value()); // Under a singular parent.
}

// Compiled spritesheets, rigs and animation resources (AnimationRecords.h): every authored one
// decodes from its record to the resource the JSON loader returns (resolved sprites, derived
// depths, evaluation orders, lengths and frame starts included), writing is deterministic, and
// damaged, foreign or invalid records are rejected with the field.

#include "TestFramework.h"

#include "Animation/AnimationRecords.h"
#include "Animation/AnimationResourceLoader.h"
#include "Animation/RigLoader.h"
#include "Animation/SpriteSheetLoader.h"
#include "Core/Common/Crc32.h"
#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/AssetLocator.h"
#include "Resource/CompiledResource.h"
#include "Resource/Image/ImageLoader.h"
#include "Resource/ResourceCache.h"

#include <cstdio>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

using namespace schuimm;
using namespace schuimm::animation;

namespace {

// The ActorDemo assets through the JSON loaders, with real image headers.
struct DemoAssets {
    AssetLocator locator = AssetLocator::create(SCHUIMM_ACTOR_DEMO_ASSET_DIR).value();
    ResourceCache<ImageInfo> images{locator, loadImageInfo};
    ResourceCache<SpriteSheet> sheets{locator, [this](const AssetLocator& l, const AssetPath& p) {
                                          return loadSpriteSheet(l, p, images);
                                      }};
    SpriteSheetFunction sheetOf = [this](const AssetPath& p) { return sheets.load(ResourceId<SpriteSheet>(p)); };

    static AssetPath pathOf(std::string_view text) { return AssetPath::parse(text).value(); }
    SpriteSheet sheet(std::string_view path)
    {
        auto loaded = sheetOf(pathOf(path));
        if (!loaded) std::printf("    %s\n", loaded.error().message.c_str());
        REQUIRE(loaded.has_value());
        return **loaded;
    }
    Rig rig(std::string_view path)
    {
        auto loaded = loadRig(locator, pathOf(path), images, sheetOf);
        if (!loaded) std::printf("    %s\n", loaded.error().message.c_str());
        REQUIRE(loaded.has_value());
        return std::move(*loaded);
    }
    AnimationResource animation(std::string_view path)
    {
        auto loaded = loadAnimationResource(locator, pathOf(path), images, sheetOf);
        if (!loaded) std::printf("    %s\n", loaded.error().message.c_str());
        REQUIRE(loaded.has_value());
        return std::move(*loaded);
    }
};

// The files below `root` whose names end in `suffix`, as paths relative to `root`.
void findFiles(const std::string& root, const std::string& relative, std::string_view suffix, std::vector<std::string>& out)
{
    const auto entries = fs::listDirectory(relative.empty() ? root : path::join(root, relative));
    REQUIRE(entries.has_value());
    for (const auto& entry : *entries) {
        const std::string name = relative.empty() ? entry.name : concat(relative, "/", entry.name);
        if (entry.type == fs::FileType::Directory) findFiles(root, name, suffix, out);
        else if (entry.name.ends_with(suffix)) out.push_back(name);
    }
}

// The record round trip: equal resource, equal bytes when written again.
template <class T, class Encode, class Decode>
void checkRoundTrip(const T& value, std::string_view name, Encode encode, Decode decode)
{
    const std::vector<std::byte> bytes = encode(value);
    auto decoded = decode(bytes, name);
    if (!decoded) std::printf("    %s\n", decoded.error().message.c_str());
    REQUIRE(decoded.has_value());
    CHECK(*decoded == value);
    CHECK(encode(*decoded) == bytes);
}

// The size and checksum of a record whose body a test changed.
void reseal(std::vector<std::byte>& bytes)
{
    for (std::size_t i = 0; i < 4; ++i) bytes[12 + i] = static_cast<std::byte>((bytes.size() >> (8 * i)) & 0xFFu);
    const std::uint32_t crc = crc32(std::span<const std::byte>(bytes).subspan(compiledResourceHeaderSize));
    for (std::size_t i = 0; i < 4; ++i) bytes[16 + i] = static_cast<std::byte>((crc >> (8 * i)) & 0xFFu);
}

// An invalid resource the writer still writes (it trusts its input): the reader must reject it
// with `expected` in the message.
template <class T, class Encode, class Decode>
void checkRejected(T value, const std::type_identity_t<std::function<void(T&)>>& change, std::string_view expected, Encode encode, Decode decode)
{
    change(value);
    auto decoded = decode(encode(value), "Test/resource.json");
    REQUIRE(!decoded.has_value());
    CHECK(decoded.error().code == ErrorCode::InvalidData);
    if (decoded.error().message.find(expected) == std::string::npos) {
        std::printf("    expected '%.*s' in: %s\n", static_cast<int>(expected.size()), expected.data(),
                    decoded.error().message.c_str());
        CHECK(false);
    }
}

// Every truncation (resealed, so the body is read), a flipped byte, a trailing byte and a newer
// minor version.
template <class Decode>
void checkDamageRejected(const std::vector<std::byte>& good, std::string_view what, Decode decode)
{
    for (std::size_t size = compiledResourceHeaderSize; size < good.size(); ++size) {
        std::vector<std::byte> cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(size));
        reseal(cut);
        auto decoded = decode(cut, "Test/resource.json");
        REQUIRE(!decoded.has_value());
        CHECK(decoded.error().code == ErrorCode::InvalidData);
    }
    std::vector<std::byte> flipped = good;
    flipped[flipped.size() / 2] ^= std::byte{0x40};
    auto damaged = decode(flipped, "Test/resource.json");
    REQUIRE(!damaged.has_value());
    CHECK(damaged.error().message.find(concat("Test/resource.json: ", what, ": checksum mismatch")) != std::string::npos);

    std::vector<std::byte> longer = good;
    longer.push_back(std::byte{0});
    reseal(longer);
    auto trailing = decode(longer, "Test/resource.json");
    REQUIRE(!trailing.has_value());
    CHECK(trailing.error().message.find("1 unexpected bytes") != std::string::npos);

    std::vector<std::byte> future = good;
    future[6] = std::byte{1};
    auto unsupported = decode(future, "Test/resource.json");
    REQUIRE(!unsupported.has_value());
    CHECK(unsupported.error().code == ErrorCode::Unsupported);
    CHECK(unsupported.error().message.find("format 1.1 is not supported") != std::string::npos);
}

const auto sheetEncoder = [](const SpriteSheet& s) { return encodeSpriteSheetRecord(s); };
const auto sheetDecoder = [](std::span<const std::byte> b, std::string_view n) { return decodeSpriteSheetRecord(b, n); };
const auto rigEncoder = [](const Rig& r) { return encodeRigRecord(r); };
const auto rigDecoder = [](std::span<const std::byte> b, std::string_view n) { return decodeRigRecord(b, n); };
const auto animationEncoder = [](const AnimationResource& a) { return encodeAnimationRecord(a); };
const auto animationDecoder = [](std::span<const std::byte> b, std::string_view n) { return decodeAnimationRecord(b, n); };

} // namespace

SCHUIMM_TEST(AnimationRecords_EveryAuthoredResourceRoundTrips)
{
    DemoAssets demo;
    std::vector<std::string> sheets;
    std::vector<std::string> rigs;
    std::vector<std::string> animations;
    findFiles(SCHUIMM_ACTOR_DEMO_ASSET_DIR, {}, ".sprites.json", sheets);
    findFiles(SCHUIMM_ACTOR_DEMO_ASSET_DIR, {}, ".rig.json", rigs);
    findFiles(SCHUIMM_ACTOR_DEMO_ASSET_DIR, {}, ".anim.json", animations);
    for (const std::string& file : sheets) checkRoundTrip(demo.sheet(file), file, sheetEncoder, sheetDecoder);
    for (const std::string& file : rigs) checkRoundTrip(demo.rig(file), file, rigEncoder, rigDecoder);
    for (const std::string& file : animations) checkRoundTrip(demo.animation(file), file, animationEncoder, animationDecoder);
    std::printf("    %zu spritesheets, %zu rigs, %zu animation resources\n", sheets.size(), rigs.size(), animations.size());
    CHECK(sheets.size() >= 5);
    CHECK(rigs.size() >= 1);
    CHECK(animations.size() >= 12);
}

// What the reader rebuilds instead of storing: a rig's depths and evaluation order (a child
// declared before its parent comes after it), a clip's length and frame starts; and the sprites
// stay resolved, so nothing needs the sheet or the image header to load.
SCHUIMM_TEST(AnimationRecords_RebuildDerivedFieldsAndKeepResolvedSprites)
{
    const ImageSizeFunction size = [](const AssetPath&) -> Result<Extent2D> { return Extent2D{64, 64}; };
    const SpriteSheetFunction noSheets = [](const AssetPath&) -> Result<std::shared_ptr<const SpriteSheet>> {
        return makeError(ErrorCode::NotFound, "no sheets");
    };
    const std::string_view rigText = R"({ "version": 1, "nodes": [
        { "name": "hand", "parent": "arm", "sprite": { "image": "a.png", "source": [1, 2, 3, 4], "pivot": [0.5, 9] } },
        { "name": "arm", "parent": "root", "rotation": 30, "tint": "#80FF00", "visible": false, "draw_order": -4 },
        { "name": "root", "scale": [2, -1], "opacity": 0.25, "flip_x": true } ] })";
    auto rig = animation::decodeRig(std::as_bytes(std::span(rigText)), "Test/a.rig.json", size, noSheets);
    REQUIRE(rig.has_value());
    const auto decodedRig = decodeRigRecord(encodeRigRecord(*rig), "Test/a.rig.json");
    REQUIRE(decodedRig.has_value());
    CHECK(*decodedRig == *rig);
    CHECK(decodedRig->evaluationOrder == std::vector<std::size_t>({2, 1, 0}));
    CHECK_EQ(decodedRig->nodes[0].depth, std::size_t{3});
    CHECK(decodedRig->images == std::vector<AssetPath>{AssetPath::parse("a.png").value()});

    const std::string_view animationText = R"({ "version": 1, "clips": {
        "wave": { "fps": 12, "loop": false, "frames": [ { "image": "a.png", "hold": 3 }, { "image": "b.png", "source": [0, 0, 8, 8] } ],
                  "events": [ { "frame": 0, "event": "start" }, { "frame": 4, "event": "end" } ] },
        "idle": { "fps": 1, "loop": true, "frames": [ { "image": "a.png", "pivot": [3, 4] } ] } } })";
    auto resource = animation::decodeAnimationResource(std::as_bytes(std::span(animationText)), "Test/a.anim.json", size, noSheets);
    REQUIRE(resource.has_value());
    const auto decoded = decodeAnimationRecord(encodeAnimationRecord(*resource), "Test/a.anim.json");
    REQUIRE(decoded.has_value());
    CHECK(*decoded == *resource);
    const AnimationClip& wave = decoded->clips[*decoded->findClip("wave")];
    CHECK_EQ(wave.length, 4u);
    CHECK(wave.frameStarts == std::vector<std::uint32_t>({0, 3}));
    CHECK((wave.frames[0].sprite.source == RectI{0, 0, 64, 64})); // Resolved from the image header.
    CHECK_EQ(decoded->images.size(), std::size_t{2});
}

SCHUIMM_TEST(AnimationRecords_WritingIsDeterministicAndKindsDiffer)
{
    DemoAssets demo;
    const SpriteSheet sheet = demo.sheet("Actors/Puppet/puppet.sprites.json");
    const Rig rig = demo.rig("Actors/Puppet/puppet.rig.json");
    const AnimationResource animation = demo.animation("Actors/Cook/cook.anim.json");
    CHECK(encodeSpriteSheetRecord(sheet) == encodeSpriteSheetRecord(sheet));
    CHECK(encodeRigRecord(rig) == encodeRigRecord(rig));
    CHECK(encodeAnimationRecord(animation) == encodeAnimationRecord(animation));

    auto wrong = decodeRigRecord(encodeSpriteSheetRecord(sheet), "Actors/Puppet/puppet.rig.json");
    REQUIRE(!wrong.has_value());
    CHECK(wrong.error().message.find("not a compiled rig (wrong magic)") != std::string::npos);
    auto other = decodeAnimationRecord(encodeRigRecord(rig), "Actors/Cook/cook.anim.json");
    REQUIRE(!other.has_value());
    CHECK(other.error().message.find("not a compiled animation resource") != std::string::npos);

    CHECK(compiledSpriteSheetPath(DemoAssets::pathOf("A/b.sprites.json"))->view() == "A/b.spritesb");
    CHECK(!compiledSpriteSheetPath(DemoAssets::pathOf("A/b.json")).has_value());
    CHECK(compiledRigPath(DemoAssets::pathOf("A/b.rig.json"))->view() == "A/b.rigb");
    CHECK(!compiledRigPath(DemoAssets::pathOf("A/b.json")).has_value());
    CHECK(!compiledAnimationPath(DemoAssets::pathOf("A/b.json")));
    CHECK(compiledAnimationPath(DemoAssets::pathOf("A/b.anim.json"))->view() == "A/b.animb");
}

SCHUIMM_TEST(AnimationRecords_RejectDamagedAndForeignFiles)
{
    DemoAssets demo;
    checkDamageRejected(encodeSpriteSheetRecord(demo.sheet("Actors/Puppet/puppet.sprites.json")), "compiled spritesheet",
                        sheetDecoder);
    checkDamageRejected(encodeRigRecord(demo.rig("Actors/Puppet/puppet.rig.json")), "compiled rig", rigDecoder);
    checkDamageRejected(encodeAnimationRecord(demo.animation("Actors/Cook/cook.anim.json")), "compiled animation resource",
                        animationDecoder);
}

// Values the JSON loaders never return: each is rejected with the field it is in.
SCHUIMM_TEST(AnimationRecords_RejectInvalidContent)
{
    DemoAssets demo;
    const SpriteSheet sheet = demo.sheet("Actors/Puppet/puppet.sprites.json");
    REQUIRE(sheet.pages.size() >= 2);
    REQUIRE(sheet.sprites.size() >= 2);
    const auto sheetRejected = [&](const std::function<void(SpriteSheet&)>& change, std::string_view expected) {
        checkRejected(sheet, change, expected, sheetEncoder, sheetDecoder);
    };
    sheetRejected([](SpriteSheet& s) { s.pages.clear(); }, "pages: a spritesheet needs at least one page");
    sheetRejected([](SpriteSheet& s) { s.sprites.clear(); }, "sprites: a spritesheet needs at least one sprite");
    sheetRejected([](SpriteSheet& s) { std::swap(s.pages[0], s.pages[1]); }, "pages[1].name: the pages are not sorted");
    sheetRejected([](SpriteSheet& s) { s.sprites[1].name = s.sprites[0].name; }, "sprites[1].name: the sprites are not sorted");
    sheetRejected([](SpriteSheet& s) { s.sprites[0].page = s.pages.size(); }, "sprites[0].page");
    sheetRejected([](SpriteSheet& s) { s.sprites[0].sprite.image = AssetPath::parse("other.png").value(); },
                  "sprites[0].image: 'other.png' is not the image of page");
    sheetRejected([](SpriteSheet& s) { s.sprites[0].sprite.source.x = s.pages[s.sprites[0].page].size.width; },
                  "sprites[0].source: the rectangle is not inside page");
    sheetRejected([](SpriteSheet& s) { s.sprites[0].sprite.source.width = 0; }, "sprites[0].source.width: 0 is outside 1 to");
    sheetRejected([](SpriteSheet& s) { s.pages[0].size.height = 0; }, "pages[0].size.height");
    sheetRejected([](SpriteSheet& s) { s.pages[0].name = "1st"; }, "pages[0].name: '1st' is not an identifier");

    const Rig rig = demo.rig("Actors/Puppet/puppet.rig.json");
    REQUIRE(rig.nodes.size() >= 3);
    const auto rigRejected = [&](const std::function<void(Rig&)>& change, std::string_view expected) {
        checkRejected(rig, change, expected, rigEncoder, rigDecoder);
    };
    const float nan = std::numeric_limits<float>::quiet_NaN();
    rigRejected([](Rig& r) { r.nodes.clear(); }, "nodes: a rig needs at least one node");
    rigRejected([](Rig& r) { r.nodes[2].name = r.nodes[1].name; }, "nodes[2].name: duplicate node name");
    rigRejected([](Rig& r) { r.nodes[1].parent = r.nodes.size(); }, "nodes[1].parent: node");
    rigRejected([](Rig& r) { r.nodes[0].parent = 1; r.nodes[1].parent = 0; }, "the parents form a cycle");
    rigRejected([](Rig& r) { r.nodes[1].rest.opacity = 2.0f; }, "nodes[1].rest.opacity");
    rigRejected([](Rig& r) { r.nodes[1].rest.scale.x = 2000.0f; }, "nodes[1].rest.scale: a scale factor is outside");
    rigRejected([nan](Rig& r) { r.nodes[1].rest.rotation = nan; }, "nodes[1].rest.rotation");
    rigRejected([](Rig& r) { r.nodes[1].rest.tint[2] = -0.5f; }, "nodes[1].rest.tint.b");
    rigRejected([](Rig& r) { r.nodes[1].rest.drawOrder = maxDrawOrder + 1; }, "nodes[1].rest.draw_order");
    rigRejected([](Rig& r) { r.images = {AssetPath::parse("b.png").value(), AssetPath::parse("a.png").value()}; },
                "images[1]: the paths are not sorted and unique");
    {
        Rig chain;
        for (std::size_t i = 0; i <= maxRigDepth; ++i) {
            RigNode node;
            node.name = concat("n", i);
            if (i > 0) node.parent = i - 1;
            chain.nodes.push_back(std::move(node));
        }
        checkRejected(chain, [](Rig&) {}, "a chain deeper than 64 levels", rigEncoder, rigDecoder);
    }

    const AnimationResource animation = demo.animation("Actors/Cook/cook.anim.json");
    REQUIRE(animation.clips.size() >= 2);
    const auto animationRejected = [&](const std::function<void(AnimationResource&)>& change, std::string_view expected) {
        checkRejected(animation, change, expected, animationEncoder, animationDecoder);
    };
    animationRejected([](AnimationResource& a) { a.clips.clear(); }, "clips: an animation resource needs at least one clip");
    animationRejected([](AnimationResource& a) { std::swap(a.clips[0], a.clips[1]); }, "clips[1].name: the clips are not sorted");
    animationRejected([](AnimationResource& a) { a.clips[0].frames.clear(); }, "clips[0].frames: a clip needs at least one frame");
    animationRejected([](AnimationResource& a) { a.clips[0].fps = 0; }, "clips[0].fps: 0 is outside 1 to 240");
    animationRejected([](AnimationResource& a) { a.clips[0].frames[0].hold = 0; }, "clips[0].frames[0].hold");
    animationRejected(
        [](AnimationResource& a) {
            const AnimationFrame first = a.clips[0].frames[0];
            a.clips[0].frames.assign(2, first);
            a.clips[0].frames[0].hold = maxClipLength;
            a.clips[0].frames[1].hold = 1;
        },
        "clips[0].frames: the clip is longer than");
    animationRejected(
        [](AnimationResource& a) {
            a.clips[0].loop = true;
            a.clips[0].events = {{a.clips[0].length, "end"}};
        },
        "clips[0].events[0].frame: frame");
    animationRejected(
        [](AnimationResource& a) {
            a.clips[0].frames.erase(a.clips[0].frames.begin() + 1, a.clips[0].frames.end());
            a.clips[0].frames[0].hold = 4;
            a.clips[0].events = {{1, "b"}, {0, "a"}};
        },
        "clips[0].events[1].frame: the events are not in frame order");
    animationRejected([](AnimationResource& a) { a.clips[0].events = {{0, "not an id"}}; }, "clips[0].events[0].event");
    animationRejected([](AnimationResource& a) { a.clips[0].frames[0].sprite.source.y = -1; }, "clips[0].frames[0].source.y");
}

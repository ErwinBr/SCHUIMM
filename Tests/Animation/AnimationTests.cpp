#include "TestFramework.h"

#include "Animation/AnimationPlayer.h"
#include "Animation/AnimationResourceLoader.h"
#include "Animation/AnimationTime.h"
#include "Animation/SpriteSheetLoader.h"
#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/Image/ImageLoader.h"
#include "TestAssets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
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

// Image sizes for the fake: everything under "Images/" exists.
Result<Extent2D> fakeImageSize(const AssetPath& image)
{
    static const std::map<std::string, Extent2D, std::less<>> sizes = {
        {"Images/hero.png", {256, 128}}, {"Images/hero_2.png", {128, 64}}, {"Images/wave.png", {64, 64}},
        {"Images/single.png", {30, 40}},
    };
    const auto found = sizes.find(image.view());
    if (found == sizes.end()) return makeError(ErrorCode::NotFound, concat("asset '", image.view(), "' does not exist"));
    return found->second;
}

// Two fake spritesheets: "Sheets/hero.sprites.json" on two pages and "Sheets/extra.sprites.json".
Result<std::shared_ptr<const SpriteSheet>> fakeSpriteSheet(const AssetPath& path)
{
    std::string_view text;
    if (path.view() == "Sheets/hero.sprites.json") {
        text = R"({ "version": 1, "pages": { "front": "Images/hero.png", "back": "Images/hero_2.png" },
            "grids": [ { "page": "front", "origin": [0, 0], "cell_size": [32, 64], "columns": 2, "rows": 1,
                         "pivot": [16, 64], "names": ["walk_1", "walk_2"] } ],
            "sprites": { "walk_3": { "page": "back", "source": [0, 0, 40, 60], "pivot": [20, 60] } } })";
    } else if (path.view() == "Sheets/extra.sprites.json") {
        text = R"({ "version": 1, "pages": { "main": "Images/wave.png" },
            "sprites": { "blink": { "page": "main", "source": [0, 0, 16, 16], "pivot": [8, 40] } } })";
    } else {
        return makeError(ErrorCode::NotFound, concat("asset '", path.view(), "' does not exist"));
    }
    auto sheet = decodeSpriteSheet(bytesOf(text), path.view(), fakeImageSize);
    if (!sheet) return std::unexpected(sheet.error());
    return std::make_shared<const SpriteSheet>(std::move(*sheet));
}

Result<AnimationResource> decode(std::string_view text, const ImageSizeFunction& sizes = fakeImageSize,
                                 const SpriteSheetFunction& sheets = fakeSpriteSheet)
{
    return decodeAnimationResource(bytesOf(text), "Hero.anim.json", sizes, sheets);
}

constexpr std::string_view heroAnimation = R"({
  "version": 1,
  "spritesheets": { "hero": "Sheets/hero.sprites.json", "extra": "Sheets/extra.sprites.json",
                    "same": "Sheets/hero.sprites.json" },
  "clips": {
    "idle": { "fps": 24, "loop": true, "frames": [
      { "image": "Images/hero.png", "source": [0, 0, 32, 64], "pivot": [16, 60], "hold": 10 },
      { "image": "Images/hero.png", "source": [32, 0, 40, 70], "pivot": [20, 66], "hold": 5 },
      { "image": "Images/hero.png", "source": [72, 0, 32, 64], "pivot": [16, 60], "hold": 15 } ] },
    "wave": { "fps": 12, "loop": false, "frames": [
      { "image": "Images/wave.png", "hold": 4 },
      { "image": "Images/wave.png", "source": [0, 0, 32, 32], "hold": 6 } ] },
    "single": { "fps": 60, "loop": true, "frames": [ { "image": "Images/single.png" } ] },
    "walk": { "fps": 24, "loop": true, "frames": [
      { "sheet": "hero", "sprite": "walk_1", "hold": 2 },
      { "sheet": "hero", "sprite": "walk_3", "hold": 2 },
      { "sheet": "same", "sprite": "walk_2" },
      { "sheet": "extra", "sprite": "blink", "hold": 3 },
      { "image": "Images/single.png", "pivot": [15, 40] } ] }
  }
})";

std::shared_ptr<const AnimationResource> heroResource()
{
    auto resource = decode(heroAnimation);
    if (!resource) std::fprintf(stderr, "%s\n", resource.error().message.c_str());
    return std::make_shared<const AnimationResource>(std::move(resource).value());
}

AnimationClipRef clipOf(const std::shared_ptr<const AnimationResource>& resource, std::string_view name)
{
    return AnimationClipRef::find(resource, name).value();
}

// A one-clip resource "c" of `frames` whole-image frames held `hold` frames each, at `fps`.
std::shared_ptr<const AnimationResource> uniformClip(int fps, int frames, int hold, bool loop = true)
{
    std::string list;
    for (int i = 0; i < frames; ++i) {
        list += concat(i == 0 ? "" : ", ", R"({ "image": "Images/hero.png", "source": [)", i, R"(, 0, 1, 1], "hold": )",
                       hold, " }");
    }
    auto resource = decode(concat(R"({ "version": 1, "clips": { "c": { "fps": )", fps, R"(, "loop": )",
                                  loop ? "true" : "false", R"(, "frames": [ )", list, " ] } } }"));
    if (!resource) std::fprintf(stderr, "%s\n", resource.error().message.c_str());
    return std::make_shared<const AnimationResource>(std::move(resource).value());
}

// Flicks for `frames` timeline frames at `fps` (exact for every FPS used here).
constexpr std::uint64_t flicksFor(std::uint64_t frames, std::uint64_t fps)
{
    return frames * flicksPerSecond / fps;
}

bool contains(std::string_view text, std::string_view part)
{
    if (text.find(part) != std::string_view::npos) return true;
    std::fprintf(stderr, "    message: %.*s\n    expected to contain: %.*s\n", static_cast<int>(text.size()),
                 text.data(), static_cast<int>(part.size()), part.data());
    return false;
}

#define CHECK_ERROR(text, expected)                                                                \
    do {                                                                                           \
        const auto result_ = decode(text);                                                         \
        CHECK(!result_.has_value());                                                               \
        if (!result_.has_value()) {                                                                \
            CHECK(result_.error().code == ErrorCode::InvalidData);                                 \
            CHECK(contains(result_.error().message, expected));                                    \
        }                                                                                          \
    } while (false)

// A one-clip resource (24 FPS, spritesheets "hero" and "extra") whose frames are `frames`.
std::string withFrame(std::string_view frames, std::string_view loop = "true")
{
    return concat(R"({ "version": 1, "spritesheets": { "hero": "Sheets/hero.sprites.json", "extra": "Sheets/extra.sprites.json" },
                       "clips": { "c": { "fps": 24, "loop": )",
                  loop, R"(, "frames": [ )", frames, " ] } } }");
}

// A clip "c" with the given clip members besides frames (one whole-image frame).
std::string withClip(std::string_view members)
{
    return concat(R"({ "version": 1, "clips": { "c": { )", members,
                  R"(, "frames": [ { "image": "Images/single.png" } ] } } })");
}

} // namespace

// --- Resource format ---

SCHUIMM_TEST(Animation_DecodesClipsFramesAndDefaults)
{
    const auto resource = heroResource();
    REQUIRE(resource->clips.size() == 4);
    // Sorted by name.
    CHECK(resource->clips[0].name == "idle");
    CHECK(resource->clips[1].name == "single");
    CHECK(resource->clips[2].name == "walk");
    CHECK(resource->clips[3].name == "wave");
    CHECK(resource->findClip("wave") == std::optional<std::size_t>(3));
    CHECK(!resource->findClip("run").has_value());

    const AnimationClip& idle = resource->clips[0];
    CHECK(idle.loop);
    CHECK_EQ(idle.fps, std::uint32_t{24});
    CHECK_EQ(idle.frames.size(), std::size_t{3});
    CHECK_EQ(idle.length, std::uint32_t{30});
    CHECK(idle.frameStarts == (std::vector<std::uint32_t>{0, 10, 15}));
    CHECK(idle.frames[1].sprite.source == (RectI{32, 0, 40, 70}));
    CHECK(idle.frames[1].sprite.pivot == (Vec2{20, 66}));
    CHECK_EQ(idle.frames[1].hold, std::uint32_t{5});

    const AnimationClip& wave = resource->clips[3];
    CHECK(!wave.loop);
    CHECK_EQ(wave.fps, std::uint32_t{12});
    // An omitted source is the whole image, an omitted pivot [0, 0].
    CHECK(wave.frames[0].sprite.source == (RectI{0, 0, 64, 64}));
    CHECK(wave.frames[0].sprite.pivot == (Vec2{0, 0}));
    CHECK(wave.frames[1].sprite.source == (RectI{0, 0, 32, 32}));

    // An omitted hold is one timeline frame.
    const AnimationClip& single = resource->clips[1];
    CHECK_EQ(single.frames[0].hold, std::uint32_t{1});
    CHECK_EQ(single.length, std::uint32_t{1});
}

SCHUIMM_TEST(Animation_ResolvesSpritesheetSpritesAcrossPagesAndSheets)
{
    const auto resource = heroResource();
    const AnimationClip& walk = resource->clips[2];
    REQUIRE(walk.frames.size() == 5);
    // Page "front" (grid), page "back" (manual), the same sheet under another alias, another
    // sheet, and a standalone image: one clip, one representation.
    CHECK(walk.frames[0].sprite == (SpriteDefinition{test::assetPath("Images/hero.png"), RectI{0, 0, 32, 64}, Vec2{16, 64}}));
    CHECK(walk.frames[1].sprite == (SpriteDefinition{test::assetPath("Images/hero_2.png"), RectI{0, 0, 40, 60}, Vec2{20, 60}}));
    CHECK(walk.frames[2].sprite == (SpriteDefinition{test::assetPath("Images/hero.png"), RectI{32, 0, 32, 64}, Vec2{16, 64}}));
    CHECK(walk.frames[3].sprite == (SpriteDefinition{test::assetPath("Images/wave.png"), RectI{0, 0, 16, 16}, Vec2{8, 40}}));
    CHECK(walk.frames[4].sprite == (SpriteDefinition{test::assetPath("Images/single.png"), RectI{0, 0, 30, 40}, Vec2{15, 40}}));
    CHECK(walk.frameStarts == (std::vector<std::uint32_t>{0, 2, 4, 5, 8}));
    CHECK_EQ(walk.length, std::uint32_t{9});
    // The referenced sheets, for the compatibility fingerprint: sorted, each once.
    CHECK(resource->spriteSheets == (std::vector<AssetPath>{test::assetPath("Sheets/extra.sprites.json"),
                                                            test::assetPath("Sheets/hero.sprites.json")}));
}

SCHUIMM_TEST(Animation_ImagesAndSheetsAreAskedOnce)
{
    int images = 0;
    int sheets = 0;
    const ImageSizeFunction countingImages = [&images](const AssetPath& image) {
        ++images;
        return fakeImageSize(image);
    };
    const SpriteSheetFunction countingSheets = [&sheets](const AssetPath& sheet) {
        ++sheets;
        return fakeSpriteSheet(sheet);
    };
    REQUIRE(decode(heroAnimation, countingImages, countingSheets).has_value());
    // Directly named images: hero, wave, single. Sheets: once per alias (the cache shares them).
    CHECK_EQ(images, 3);
    CHECK_EQ(sheets, 3);
}

SCHUIMM_TEST(Animation_InvalidJsonVersionAndStructure)
{
    CHECK_ERROR("{ \"version\": 1, \"clips\": ", "Hero.anim.json: invalid JSON at line 1");
    CHECK_ERROR("[]", "an animation resource must be a JSON object");
    CHECK_ERROR(R"({ "clips": {} })", "version: missing required property");
    CHECK_ERROR(R"({ "version": 2, "clips": {} })",
                "version: unsupported animation resource version 2 (this engine reads version 1)");
    CHECK_ERROR(R"({ "version": 1 })", "clips: missing required property");
    CHECK_ERROR(R"({ "version": 1, "clips": [] })", "clips: expected an object, found an array");
    CHECK_ERROR(R"({ "version": 1, "clips": {} })", "clips: an animation resource needs at least one clip");
    CHECK_ERROR(R"({ "version": 1, "clips": {}, "fps": 12 })", "fps: unknown property");
    CHECK_ERROR(R"({ "version": 1, "clips": { "2fast": { "fps": 1, "loop": true, "frames": [] } } })",
                "clips.2fast: invalid clip name '2fast'");
    // Duplicate clip names and duplicate frame properties.
    CHECK_ERROR(R"({ "version": 1, "clips": { "c": { "loop": true, "frames": [] }, "c": { "loop": true, "frames": [] } } })",
                "clips.c: duplicate property 'c'");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "hold": 1, "hold": 2 })"),
                "clips.c.frames[0].hold: duplicate property 'hold'");
}

SCHUIMM_TEST(Animation_InvalidSpritesheetReferences)
{
    CHECK_ERROR(R"({ "version": 1, "spritesheets": [], "clips": {} })", "spritesheets: expected an object");
    CHECK_ERROR(R"({ "version": 1, "spritesheets": { "my-sheet": "Sheets/hero.sprites.json" }, "clips": {} })",
                "spritesheets.my-sheet: invalid spritesheet alias 'my-sheet'");
    CHECK_ERROR(R"({ "version": 1, "spritesheets": { "a": 5 }, "clips": {} })", "spritesheets.a:");
    // A missing sheet keeps its own code, with the alias's path.
    const auto missing = decode(R"({ "version": 1, "spritesheets": { "a": "Sheets/missing.sprites.json" }, "clips": {} })");
    REQUIRE(!missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);
    CHECK(contains(missing.error().message, "Hero.anim.json: spritesheets.a: asset 'Sheets/missing.sprites.json'"));
    // Unknown aliases and sprites are found when loading, before any playback.
    CHECK_ERROR(withFrame(R"({ "sheet": "heroes", "sprite": "walk_1" })"),
                "clips.c.frames[0].sheet: unknown spritesheet 'heroes'");
    CHECK_ERROR(withFrame(R"({ "sheet": "hero", "sprite": "walk_9" })"),
                "clips.c.frames[0].sprite: spritesheet 'hero' (Sheets/hero.sprites.json) has no sprite 'walk_9'");
    CHECK_ERROR(withFrame(R"({ "sheet": "hero" })"), "clips.c.frames[0].sprite: missing required property");
    CHECK_ERROR(withFrame(R"({ "sprite": "walk_1" })"), "clips.c.frames[0].sheet: missing required property");
    // Sprites do not name pages: page names are not sprite names.
    CHECK_ERROR(withFrame(R"({ "sheet": "hero", "sprite": "front" })"), "has no sprite 'front'");
}

SCHUIMM_TEST(Animation_FramesUseExactlyOneArtworkSource)
{
    CHECK_ERROR(withFrame(R"({ "hold": 2 })"), "clips.c.frames[0]: a frame needs either sheet and sprite, or image");
    CHECK_ERROR(withFrame(R"({ "sheet": "hero", "sprite": "walk_1", "image": "Images/single.png" })"),
                "clips.c.frames[0]: a frame uses either a spritesheet sprite (sheet, sprite) or an image");
    CHECK_ERROR(withFrame(R"({ "sheet": "hero", "sprite": "walk_1", "pivot": [0, 0] })"), "not both");
    CHECK_ERROR(withFrame(R"({ "sheet": "hero", "sprite": "walk_1", "source": [0, 0, 1, 1] })"), "not both");
    CHECK_ERROR(withFrame(R"({ "source": [0, 0, 1, 1] })"), "clips.c.frames[0].image: missing required property");
}

SCHUIMM_TEST(Animation_InvalidClips)
{
    CHECK_ERROR(withClip(R"("loop": true)"), "clips.c.fps: missing required property");
    CHECK_ERROR(withClip(R"("fps": 0, "loop": true)"), "clips.c.fps: must be an integer from 1 to 240, found 0");
    CHECK_ERROR(withClip(R"("fps": 241, "loop": true)"), "clips.c.fps: must be an integer from 1 to 240, found 241");
    CHECK_ERROR(withClip(R"("fps": -24, "loop": true)"), "found -24");
    CHECK_ERROR(withClip(R"("fps": 23.976, "loop": true)"), "clips.c.fps: expected an integer");
    CHECK_ERROR(withClip(R"("fps": "24", "loop": true)"), "clips.c.fps: expected an integer");
    CHECK_ERROR(withClip(R"("fps": 24)"), "clips.c.loop: missing required property");
    CHECK_ERROR(withClip(R"("fps": 24, "loop": 1)"), "clips.c.loop: expected true or false, found the number 1");
    CHECK_ERROR(withClip(R"("fps": 24, "loop": true, "speed": 2)"), "clips.c.speed: unknown property");
    CHECK_ERROR(withClip(R"("fps": 24, "loop": true, "length": 48)"), "clips.c.length: unknown property");
    // Empty clips.
    CHECK_ERROR(R"({ "version": 1, "clips": { "c": { "fps": 24, "loop": true, "frames": [] } } })",
                "clips.c.frames: a clip needs at least one frame");
    std::string many = R"({ "version": 1, "clips": { "c": { "fps": 24, "loop": true, "frames": [ )";
    for (std::size_t i = 0; i <= maxFramesPerClip; ++i) many += concat(i == 0 ? "" : ", ", R"({ "image": "Images/single.png" })");
    many += " ] } } }";
    CHECK_ERROR(many, "clips.c.frames: a clip has at most 1024 frames, found 1025");
    // Every supported FPS is accepted.
    for (const int fps : {1, 7, 12, 24, 25, 30, 60, 144, 240}) {
        const auto resource = decode(withClip(concat(R"("fps": )", fps, R"(, "loop": true)")));
        REQUIRE(resource.has_value());
        CHECK_EQ(resource->clips[0].fps, static_cast<std::uint32_t>(fps));
    }
}

// A clip "c" ten timeline frames long (one frame held ten), looping or not, with `events`.
std::string withEvents(std::string_view events, bool loop = false)
{
    return concat(R"({ "version": 1, "clips": { "c": { "fps": 10, "loop": )", loop ? "true" : "false",
                  R"(, "frames": [ { "image": "Images/single.png", "hold": 10 } ], "events": [ )", events, " ] } } }");
}

SCHUIMM_TEST(Animation_DecodesClipEventsInTimelineOrder)
{
    const auto resource = decode(withEvents(R"({ "frame": 7, "event": "late" }, { "frame": 0, "event": "start" },
        { "frame": 7, "event": "late_too" }, { "frame": 10, "event": "done" }, { "frame": 3, "event": "step" },
        { "frame": 7, "event": "late" })"));
    REQUIRE(resource.has_value());
    const std::vector<ClipEvent> expected = {{0, "start"}, {3, "step"}, {7, "late"}, {7, "late_too"}, {7, "late"}, {10, "done"}};
    CHECK(resource->clips[0].events == expected); // Same frames keep the file order; repeats are kept.
    const auto ref = AnimationClipRef::find(std::make_shared<const AnimationResource>(*resource), "c");
    REQUIRE(ref.has_value());
    CHECK_EQ(ref->events().size(), expected.size());
    CHECK(AnimationClipRef().events().empty());
    // Without events, or with none.
    CHECK(decode(withClip(R"("fps": 24, "loop": true)"))->clips[0].events.empty());
    CHECK(decode(withEvents(""))->clips[0].events.empty());
    // The longest name, and the most events.
    const std::string longest(maxClipEventNameBytes, 'e');
    CHECK(decode(withEvents(concat(R"({ "frame": 1, "event": ")", longest, R"(" })"))).has_value());
    std::string most;
    for (std::size_t i = 0; i < maxClipEvents; ++i) most += concat(i == 0 ? "" : ", ", R"({ "frame": 2, "event": "e" })");
    CHECK_EQ(decode(withEvents(most))->clips[0].events.size(), maxClipEvents);
}

SCHUIMM_TEST(Animation_InvalidClipEvents)
{
    CHECK_ERROR(withEvents(R"({ "frame": 11, "event": "e" })"), "clips.c.events[0].frame: must be an integer from 0 to 10, found 11");
    CHECK_ERROR(withEvents(R"({ "frame": -1, "event": "e" })"), "clips.c.events[0].frame: must be an integer from 0 to 10");
    CHECK_ERROR(withEvents(R"({ "frame": 1.5, "event": "e" })"), "clips.c.events[0].frame: expected an integer");
    CHECK_ERROR(withEvents(R"({ "frame": 10, "event": "e" })", true),
                "clips.c.events[0].frame: frame 10 is the end of a looping clip, the same moment as frame 0");
    CHECK(decode(withEvents(R"({ "frame": 9, "event": "e" }, { "frame": 0, "event": "e" })", true)).has_value());
    CHECK_ERROR(withEvents(R"({ "event": "e" })"), "clips.c.events[0].frame: missing required property");
    CHECK_ERROR(withEvents(R"({ "frame": 1 })"), "clips.c.events[0].event: missing required property");
    CHECK_ERROR(withEvents(R"({ "frame": 1, "event": "e", "sound": "x" })"), "clips.c.events[0].sound: unknown property");
    CHECK_ERROR(withEvents(R"({ "frame": 1, "event": "" })"), "clips.c.events[0].event: invalid event name ''");
    CHECK_ERROR(withEvents(R"({ "frame": 1, "event": "foot step" })"), "invalid event name 'foot step'");
    CHECK_ERROR(withEvents(R"({ "frame": 1, "event": "2nd" })"), "invalid event name '2nd'");
    CHECK_ERROR(withEvents(R"({ "frame": 1, "event": 3 })"), "clips.c.events[0].event: expected a string");
    CHECK_ERROR(withEvents(concat(R"({ "frame": 1, "event": ")", std::string(maxClipEventNameBytes + 1, 'e'), R"(" })")),
                "clips.c.events[0].event: an event name has at most 64 characters");
    CHECK_ERROR(withEvents(R"({ "frame": 1, "event": "a" }, "b")"), "clips.c.events[1]: expected an object");
    CHECK_ERROR(R"({ "version": 1, "clips": { "c": { "fps": 10, "loop": true, "frames": [ { "image": "Images/single.png" } ],
                     "events": {} } } })", "clips.c.events: expected an array");
    std::string many;
    for (std::size_t i = 0; i <= maxClipEvents; ++i) many += concat(i == 0 ? "" : ", ", R"({ "frame": 2, "event": "e" })");
    CHECK_ERROR(withEvents(many), "clips.c.events: a clip has at most 1024 events, found 1025");
}

SCHUIMM_TEST(Animation_InvalidHolds)
{
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "hold": 0 })"),
                "clips.c.frames[0].hold: must be an integer from 1 to 1048576, found 0");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "hold": -3 })"), "found -3");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "hold": 1.5 })"), "expected an integer");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "hold": 1048577 })"), "found 1048577");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "hold": 99999999999999999999 })"),
                "clips.c.frames[0].hold:");
    // The old tick duration is not part of the format.
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "duration": 8 })"), "clips.c.frames[0].duration: unknown property");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "flip": true })"), "clips.c.frames[0].flip: unknown property");

    // A clip's length is limited, and computed without overflow.
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "hold": 1048576 },
                             { "image": "Images/single.png", "hold": 1048576 })"),
                "clips.c.frames[1]: the clip is longer than 1048576 timeline frames");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "hold": 1048575 },
                             { "image": "Images/single.png", "hold": 2 })"),
                "clips.c.frames[1]: the clip is longer than 1048576 timeline frames");
    // Just at the limit is fine; one long hold is one frame, not a million.
    const auto atLimit = decode(withFrame(R"({ "image": "Images/single.png", "hold": 1048575 },
                                              { "image": "Images/single.png" })"));
    REQUIRE(atLimit.has_value());
    CHECK_EQ(atLimit->clips[0].length, maxClipLength);
    CHECK_EQ(atLimit->clips[0].frames.size(), std::size_t{2});
}

SCHUIMM_TEST(Animation_ImageFramesValidateTheirArtwork)
{
    CHECK_ERROR(withFrame(R"({ "image": "../x.png" })"), "clips.c.frames[0].image: ");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "pivot": [1] })"),
                "clips.c.frames[0].pivot: expected a point [x, y]");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "pivot": [1, 1e300] })"),
                "clips.c.frames[0].pivot[1]: coordinate 1e+300 is out of range");
    // single.png is 30 x 40.
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "source": [0, 0, 30] })"),
                "clips.c.frames[0].source: expected a rectangle [x, y, width, height]");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "source": [-1, 0, 4, 4] })"),
                "clips.c.frames[0].source[0]: must be an integer from 0 to 16384, found -1");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "source": [0, 0, 0, 4] })"),
                "clips.c.frames[0].source[2]: must be an integer from 1 to 16384, found 0");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "source": [0, 0, 4, 2.5] })"),
                "clips.c.frames[0].source[3]: expected an integer");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "source": [20, 0, 11, 40] })"),
                "clips.c.frames[0].source: rectangle [20, 0, 11, 40] is not inside the 30x40 image");
    CHECK_ERROR(withFrame(R"({ "image": "Images/single.png", "source": [0, 1, 30, 40] })"),
                "is not inside the 30x40 image");
    CHECK(decode(withFrame(R"({ "image": "Images/single.png", "source": [29, 39, 1, 1] })")).has_value());
    // Pivots may lie outside the frame (trimmed artwork).
    const auto resource = decode(withFrame(R"({ "image": "Images/single.png", "pivot": [-10, 500] })"));
    REQUIRE(resource.has_value());
    CHECK(resource->clips[0].frames[0].sprite.pivot == (Vec2{-10, 500}));
    // A missing image keeps its own code.
    const auto missing = decode(withFrame(R"({ "image": "Images/missing.png" })"));
    REQUIRE(!missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);
    CHECK(contains(missing.error().message, "Hero.anim.json: clips.c.frames[0].image: asset 'Images/missing.png'"));
}

SCHUIMM_TEST(Animation_LoadsFromAssetsThroughSharedCaches)
{
    const std::string root = test::makeScratchDirectory("animation");
    const auto png = test::testAssetLocator().readBytes(test::assetPath("Images/rgba_4x2.png"));
    REQUIRE(png.has_value());
    REQUIRE(fs::createDirectories(path::join(root, "Anim")).has_value());
    REQUIRE(fs::writeFile(path::join(root, "Anim/sheet.png"), *png).has_value());
    REQUIRE(fs::writeFile(path::join(root, "Anim/sheet.sprites.json"), bytesOf(R"({ "version": 1,
        "pages": { "p": "Anim/sheet.png" },
        "grids": [ { "page": "p", "origin": [0, 0], "cell_size": [2, 2], "columns": 2, "rows": 1, "names": ["a", "b"] } ] })"))
                .has_value());
    const std::string spin = R"({ "version": 1, "spritesheets": { "s": "Anim/sheet.sprites.json" },
        "clips": { "spin": { "fps": 12, "loop": true, "frames": [
            { "sheet": "s", "sprite": "a", "hold": 3 }, { "sheet": "s", "sprite": "b" },
            { "image": "Anim/sheet.png", "hold": 2 } ] } } })";
    REQUIRE(fs::writeFile(path::join(root, "Anim/spin.anim.json"), bytesOf(spin)).has_value());
    REQUIRE(fs::writeFile(path::join(root, "Anim/spin2.anim.json"), bytesOf(spin)).has_value());
    REQUIRE(fs::writeFile(path::join(root, "Anim/bad.anim.json"),
                          bytesOf(R"({ "version": 1, "clips": { "x": { "fps": 12, "loop": true, "frames": [
        { "image": "Anim/sheet.png", "source": [3, 0, 2, 2] } ] } } })"))
                .has_value());

    const AssetLocator locator = AssetLocator::create(root).value();
    ResourceCache<ImageInfo> images(locator, loadImageInfo);
    ResourceCache<SpriteSheet> sheets(locator, [&images](const AssetLocator& l, const AssetPath& p) {
        return loadSpriteSheet(l, p, images);
    });
    const SpriteSheetFunction sheetOf = [&sheets](const AssetPath& p) { return sheets.load(ResourceId<SpriteSheet>(p)); };
    ResourceCache<AnimationResource> animations(locator, [&](const AssetLocator& l, const AssetPath& p) {
        return loadAnimationResource(l, p, images, sheetOf);
    });

    const auto first = animations.load(ResourceId<AnimationResource>(test::assetPath("Anim/spin.anim.json")));
    REQUIRE(first.has_value());
    const AnimationClip& clip = (*first)->clips[0];
    CHECK(clip.frames[1].sprite.source == (RectI{2, 0, 2, 2}));
    CHECK(clip.frames[2].sprite.source == (RectI{0, 0, 4, 2}));
    const auto second = animations.load(ResourceId<AnimationResource>(test::assetPath("Anim/spin2.anim.json")));
    REQUIRE(second.has_value());
    // Two animation resources, one sheet, one image header.
    CHECK_EQ(sheets.size(), std::size_t{1});
    CHECK_EQ(images.size(), std::size_t{1});

    const auto bad = animations.load(ResourceId<AnimationResource>(test::assetPath("Anim/bad.anim.json")));
    REQUIRE(!bad.has_value());
    CHECK(contains(bad.error().message, "Anim/bad.anim.json: clips.x.frames[0].source: rectangle [3, 0, 2, 2] is not inside the 4x2 image"));
    // A failed load is not cached; the good ones are reused.
    CHECK_EQ(animations.size(), std::size_t{2});
}

// --- Animation time ---

SCHUIMM_TEST(AnimationTime_ConvertsSecondsToFlicks)
{
    CHECK_EQ(flicksPerSecond, std::uint64_t{705'600'000});
    CHECK_EQ(animationFlicks(1.0), flicksPerSecond);
    CHECK_EQ(animationFlicks(0.025), std::uint64_t{17'640'000});
    // Every common update rate is a whole number of flicks, exactly.
    for (const int rate : {24, 25, 30, 48, 50, 60, 72, 75, 90, 100, 120, 144, 165, 240}) {
        if (flicksPerSecond % static_cast<std::uint64_t>(rate) != 0) continue; // 165 Hz is not.
        CHECK_EQ(animationFlicks(1.0 / rate), flicksPerSecond / static_cast<std::uint64_t>(rate));
    }
    // Rounded to the nearest flick, once.
    CHECK_EQ(animationFlicks(1.4 / static_cast<double>(flicksPerSecond)), std::uint64_t{1});
    CHECK_EQ(animationFlicks(0.4 / static_cast<double>(flicksPerSecond)), std::uint64_t{0});
}

SCHUIMM_TEST(AnimationTime_IgnoresInvalidAndClampsHugeIntervals)
{
    CHECK_EQ(animationFlicks(0.0), std::uint64_t{0});
    CHECK_EQ(animationFlicks(-1.0), std::uint64_t{0});
    CHECK_EQ(animationFlicks(-0.0), std::uint64_t{0});
    CHECK_EQ(animationFlicks(std::nan("")), std::uint64_t{0});
    CHECK_EQ(animationFlicks(std::numeric_limits<double>::infinity()), std::uint64_t{0});
    CHECK_EQ(animationFlicks(-std::numeric_limits<double>::infinity()), std::uint64_t{0});
    CHECK_EQ(animationFlicks(1e300), maxAdvanceFlicks);
    CHECK_EQ(animationFlicks(maxAdvanceSeconds), maxAdvanceFlicks);
    CHECK_EQ(animationFlicks(std::numeric_limits<double>::denorm_min()), std::uint64_t{0});
}

// --- Playback ---

SCHUIMM_TEST(AnimationPlayer_StartsStoppedWithoutClip)
{
    AnimationPlayer player;
    CHECK(!player.hasClip());
    CHECK(player.status() == PlaybackStatus::Stopped);
    CHECK(!player.advance(flicksPerSecond).finished);
    player.restart();
    CHECK(player.status() == PlaybackStatus::Stopped);
    CHECK_EQ(player.position(), std::uint64_t{0});
}

SCHUIMM_TEST(AnimationPlayer_FractionalTimelinePositionsAt24Fps)
{
    // The 24 FPS table: 0.025 s steps are 0.6 timeline frames, exactly.
    const auto resource = uniformClip(24, 1, 100);
    AnimationPlayer player;
    player.play(clipOf(resource, "c"));
    CHECK_EQ(player.timelinePosition(), 0.0);
    const double expected[] = {0.6, 1.2, 1.8, 2.4};
    for (int i = 0; i < 4; ++i) {
        player.advance(animationFlicks(0.025));
        CHECK_EQ(player.position(), static_cast<std::uint64_t>(i + 1) * 6 * U / 10);
        CHECK_NEAR(player.timelinePosition(), expected[i], 1e-12);
    }
    CHECK_EQ(player.timelineFrame(), std::uint64_t{2});
}

SCHUIMM_TEST(AnimationPlayer_SpritesChangeOnlyAtExposureBoundaries)
{
    const auto resource = heroResource();
    AnimationPlayer player;
    player.play(clipOf(resource, "idle")); // 24 FPS, holds 10, 5 and 15.
    CHECK_EQ(player.frameIndex(), std::size_t{0});
    // One flick before the boundary of timeline frame 10: still the first sprite.
    player.advance(flicksFor(10, 24) - 1);
    CHECK_EQ(player.frameIndex(), std::size_t{0});
    CHECK_EQ(player.timelineFrame(), std::uint64_t{9});
    player.advance(1); // Exactly on the boundary.
    CHECK_EQ(player.position(), 10 * U);
    CHECK_EQ(player.frameIndex(), std::size_t{1});
    player.advance(flicksFor(5, 24) - 1);
    CHECK_EQ(player.frameIndex(), std::size_t{1});
    player.advance(1);
    CHECK_EQ(player.frameIndex(), std::size_t{2});
    CHECK(player.currentSprite().source == (RectI{72, 0, 32, 64}));
}

SCHUIMM_TEST(AnimationPlayer_OnesTwosAndThrees)
{
    for (const int hold : {1, 2, 3}) {
        for (const int fps : {12, 24}) {
            const auto resource = uniformClip(fps, 4, hold);
            AnimationPlayer player;
            player.play(clipOf(resource, "c"));
            // Step one timeline frame at a time through two loops.
            for (int frame = 0; frame < 8 * hold; ++frame) {
                const auto expected = static_cast<std::size_t>((frame / hold) % 4);
                if (player.frameIndex() != expected) {
                    SCHUIMM_TEST_FAIL_(concat("hold ", hold, " at ", fps, " FPS, timeline frame ", frame, ": sprite ",
                                              player.frameIndex(), ", expected ", expected),
                                       false);
                }
                player.advance(flicksFor(1, static_cast<std::uint64_t>(fps)));
            }
            CHECK_EQ(player.position(), std::uint64_t{0}); // Two whole loops.
        }
    }
}

SCHUIMM_TEST(AnimationPlayer_MixedExposureLengths)
{
    // Twelve frames for the first drawing, one for the second, three for the third.
    const auto resource = std::make_shared<const AnimationResource>(decode(R"({ "version": 1, "clips": { "c": {
        "fps": 24, "loop": false, "frames": [
        { "image": "Images/hero.png", "hold": 12 }, { "image": "Images/wave.png" },
        { "image": "Images/single.png", "hold": 3 } ] } } })")
                                                                        .value());
    AnimationPlayer player;
    player.play(clipOf(resource, "c"));
    const std::size_t expected[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 2, 2};
    for (std::size_t frame = 0; frame < 16; ++frame) {
        CHECK_EQ(player.frameIndex(), expected[frame]);
        const bool finished = player.advance(flicksFor(1, 24)).finished;
        CHECK_EQ(finished, frame == 15);
    }
    // 16 timeline frames at 24 FPS: two thirds of a second.
    CHECK_EQ(clipOf(resource, "c").clip().length, std::uint32_t{16});
    CHECK(player.status() == PlaybackStatus::Finished);
    CHECK(player.currentSprite().image.view() == "Images/single.png");
}

SCHUIMM_TEST(AnimationPlayer_DifferentFpsPlayAtTheirOwnRate)
{
    for (const int fps : {1, 7, 12, 24, 25, 30, 60, 144, 240}) {
        const auto resource = uniformClip(fps, 1, 100'000);
        AnimationPlayer player;
        player.play(clipOf(resource, "c"));
        player.advance(flicksPerSecond); // One second.
        CHECK_EQ(player.timelineFrame(), static_cast<std::uint64_t>(fps));
        CHECK_EQ(player.position(), static_cast<std::uint64_t>(fps) * U);
        player.advance(flicksPerSecond / 2);
        CHECK_NEAR(player.timelinePosition(), fps * 1.5, 1e-9);
    }
}

SCHUIMM_TEST(AnimationPlayer_ThirteenFpsDoesNotDivideTheFlickRateButStaysExact)
{
    // 13 does not divide 705 600 000: a timeline frame lasts 54 276 923 1/13 flicks.
    static_assert(flicksPerSecond % 13 != 0);
    const auto resource = uniformClip(13, 4, 13'000);
    // One second is exactly 13 timeline frames, in one update or in 60 Hz updates.
    AnimationPlayer once;
    once.play(clipOf(resource, "c"));
    once.advance(flicksPerSecond);
    CHECK_EQ(once.position(), 13 * U);
    AnimationPlayer sixty;
    sixty.play(clipOf(resource, "c"));
    for (int i = 0; i < 60; ++i) sixty.advance(animationFlicks(1.0 / 60.0));
    CHECK_EQ(sixty.position(), 13 * U);
    // The boundary of timeline frame 1 lies between two flicks: 54 276 923 flicks fall short of
    // it by 1/13 flick, one more crosses it. The position arithmetic decides, not rounded time.
    AnimationPlayer player;
    player.play(clipOf(resource, "c"));
    player.advance(flicksPerSecond / 13);
    CHECK_EQ(player.position(), U - 1);
    CHECK_EQ(player.timelineFrame(), std::uint64_t{0});
    player.advance(1);
    CHECK_EQ(player.position(), U + 12);
    CHECK_EQ(player.timelineFrame(), std::uint64_t{1});
    // Exposures still change exactly at their boundaries (hold 13 000: frame 13 000).
    AnimationPlayer exposures;
    exposures.play(clipOf(resource, "c"));
    exposures.advance(1000 * flicksPerSecond - 1); // 13 000 frames minus 13 units.
    CHECK_EQ(exposures.frameIndex(), std::size_t{0});
    exposures.advance(1);
    CHECK_EQ(exposures.position(), 13'000 * U);
    CHECK_EQ(exposures.frameIndex(), std::size_t{1});
    // Ten seconds of irregular 1000 Hz-ish updates stay within half a flick per update.
    AnimationPlayer irregular;
    irregular.play(clipOf(resource, "c"));
    double seconds = 0.0;
    std::uint64_t updates = 0;
    for (int i = 0; seconds < 10.0; ++i, ++updates) {
        const double delta = 0.0007 + 0.0006 * ((i * 7919) % 101) / 100.0;
        irregular.advance(animationFlicks(delta));
        seconds += delta;
    }
    const double expected = seconds * 13.0 * static_cast<double>(U);
    const double error = std::fabs(static_cast<double>(irregular.position()) - expected);
    CHECK(error <= static_cast<double>(updates) * 0.5 * 13.0 + 1e3);
}

SCHUIMM_TEST(AnimationPlayer_UpdateRateDoesNotChangeSpeed)
{
    // Ten seconds of updates at common rates: exactly 240 timeline frames at 24 FPS.
    for (const int rate : {30, 60, 120, 144, 240, 25, 50}) {
        const auto resource = uniformClip(24, 1, 100'000);
        AnimationPlayer player;
        player.play(clipOf(resource, "c"));
        for (int i = 0; i < rate * 10; ++i) player.advance(animationFlicks(1.0 / rate));
        CHECK_EQ(player.position(), 240 * U);
    }
    // Rates that are not a whole number of flicks per update stay within half a flick per update
    // (24 position units per flick at 24 FPS).
    for (const int rate : {59, 165, 1000}) {
        const auto resource = uniformClip(24, 1, 100'000);
        AnimationPlayer player;
        player.play(clipOf(resource, "c"));
        const int updates = rate * 10;
        for (int i = 0; i < updates; ++i) player.advance(animationFlicks(1.0 / rate));
        const double error = std::fabs(static_cast<double>(player.position()) - static_cast<double>(240 * U));
        if (error > updates * 0.5 * 24) {
            SCHUIMM_TEST_FAIL_(concat(rate, " Hz: ", error, " units off after 10 s"), false);
        }
        CHECK(player.timelineFrame() + 1 >= 240 && player.timelineFrame() <= 240);
    }
}

SCHUIMM_TEST(AnimationPlayer_IrregularUpdatesMatchOneInterval)
{
    const auto resource = heroResource();
    AnimationPlayer once;
    AnimationPlayer split;
    once.play(clipOf(resource, "idle"));
    split.play(clipOf(resource, "idle"));
    once.advance(animationFlicks(1.25));
    for (const double seconds : {0.1, 0.4, 0.0, 0.35, 0.4}) split.advance(animationFlicks(seconds));
    CHECK_EQ(split.position(), once.position());
    // In flicks the split is exact for any parts.
    AnimationPlayer a;
    AnimationPlayer b;
    a.play(clipOf(resource, "idle"));
    b.play(clipOf(resource, "idle"));
    a.advance(123'456'789'012);
    for (const std::uint64_t part : {std::uint64_t{1}, std::uint64_t{456'789'011}, std::uint64_t{0},
                                     std::uint64_t{123'000'000'000}}) {
        b.advance(part);
    }
    CHECK_EQ(a.position(), b.position());
    CHECK(a.status() == b.status());
}

SCHUIMM_TEST(AnimationPlayer_AdvancesAcrossSeveralFramesAndLoops)
{
    const auto resource = heroResource();
    AnimationPlayer player;
    player.play(clipOf(resource, "idle")); // 30 timeline frames per loop at 24 FPS.
    player.advance(flicksFor(16, 24));
    CHECK_EQ(player.frameIndex(), std::size_t{2}); // Skipped frame 1 entirely.
    player.advance(flicksFor(14, 24));
    CHECK_EQ(player.position(), std::uint64_t{0}); // Wrapped to the start.
    CHECK_EQ(player.frameIndex(), std::size_t{0});
    player.advance(flicksFor(30 * 7 + 12, 24)); // Seven whole loops and a bit, in one update.
    CHECK_EQ(player.position(), 12 * U);
    CHECK_EQ(player.frameIndex(), std::size_t{1});
    CHECK(player.status() == PlaybackStatus::Playing);
}

SCHUIMM_TEST(AnimationPlayer_VeryLargeUpdates)
{
    const auto resource = heroResource();
    AnimationPlayer looping;
    looping.play(clipOf(resource, "idle"));
    // 10^6 s in one update: 24 * 10^6 timeline frames, a whole number of 30-frame loops.
    looping.advance(maxAdvanceFlicks);
    CHECK_EQ(looping.position(), std::uint64_t{0});
    looping.advance(flicksFor(3, 24));
    // Anything longer counts as 10^6 s, without overflow.
    looping.advance(std::numeric_limits<std::uint64_t>::max());
    CHECK_EQ(looping.position(), 3 * U);
    CHECK(looping.status() == PlaybackStatus::Playing);

    AnimationPlayer once;
    once.play(clipOf(resource, "wave"));
    CHECK(once.advance(std::numeric_limits<std::uint64_t>::max()).finished);
    CHECK(once.status() == PlaybackStatus::Finished);
    CHECK_EQ(once.frameIndex(), std::size_t{1});

    // The longest clip at the highest FPS.
    const auto longest = uniformClip(240, 1, static_cast<int>(maxClipLength));
    AnimationPlayer far;
    far.play(clipOf(longest, "c"));
    far.advance(maxAdvanceFlicks);
    CHECK_EQ(far.position(), (std::uint64_t{240'000'000} % maxClipLength) * U);
}

SCHUIMM_TEST(AnimationPlayer_NoDriftOverManyLoops)
{
    // 1000 loops of a 1.25 s clip (30 frames at 24 FPS) at 60 updates per second: playback is
    // exactly back at the start, as many times as asked.
    const auto resource = heroResource();
    AnimationPlayer player;
    player.play(clipOf(resource, "idle"));
    const std::uint64_t step = animationFlicks(1.0 / 60.0);
    for (int loop = 0; loop < 1000; ++loop) {
        for (int i = 0; i < 75; ++i) player.advance(step);
        if (player.position() != 0) {
            SCHUIMM_TEST_FAIL_(concat("loop ", loop, " ended at ", player.position()), true);
        }
    }
    // A 7 FPS clip (100 800 000 flicks per timeline frame, not a multiple of a 60 Hz update).
    const auto seven = uniformClip(7, 3, 1);
    AnimationPlayer odd;
    odd.play(clipOf(seven, "c"));
    for (int i = 0; i < 60 * 300; ++i) odd.advance(step); // 300 s: 2100 frames, 700 loops.
    CHECK_EQ(odd.position(), std::uint64_t{0});
}

SCHUIMM_TEST(AnimationPlayer_NonLoopingCompletesOnceAndKeepsTheLastSprite)
{
    const auto resource = heroResource();
    AnimationPlayer player;
    player.play(clipOf(resource, "wave")); // 12 FPS, holds 4 and 6.
    CHECK(!player.advance(flicksFor(10, 12) - 1).finished);
    CHECK(player.status() == PlaybackStatus::Playing);
    CHECK_EQ(player.frameIndex(), std::size_t{1});
    CHECK(player.advance(1).finished);
    CHECK(player.status() == PlaybackStatus::Finished);
    CHECK_EQ(player.frameIndex(), std::size_t{1});
    CHECK_EQ(player.position(), 10 * U);
    CHECK_EQ(player.timelinePosition(), 10.0);
    CHECK(player.currentSprite().source == (RectI{0, 0, 32, 32}));
    // No further notifications.
    for (int i = 0; i < 3; ++i) CHECK(!player.advance(flicksPerSecond).finished);
    CHECK_EQ(player.frameIndex(), std::size_t{1});
    CHECK(player.status() == PlaybackStatus::Finished);
}

SCHUIMM_TEST(AnimationPlayer_PauseAndResumeKeepTheFraction)
{
    const auto resource = heroResource();
    AnimationPlayer player;
    player.play(clipOf(resource, "idle"));
    player.advance(animationFlicks(0.025)); // 0.6 timeline frames.
    player.pause();
    CHECK(player.status() == PlaybackStatus::Paused);
    player.advance(flicksPerSecond * 100);
    CHECK_EQ(player.position(), 6 * U / 10);
    player.resume();
    CHECK(player.status() == PlaybackStatus::Playing);
    player.advance(animationFlicks(0.025));
    CHECK_EQ(player.position(), 12 * U / 10);
    // Pausing a stopped player does nothing.
    player.stop();
    player.pause();
    CHECK(player.status() == PlaybackStatus::Stopped);
}

SCHUIMM_TEST(AnimationPlayer_StopAndRestart)
{
    const auto resource = heroResource();
    AnimationPlayer player;
    player.play(clipOf(resource, "idle"));
    player.advance(flicksFor(17, 24));
    player.stop();
    CHECK(player.status() == PlaybackStatus::Stopped);
    CHECK_EQ(player.frameIndex(), std::size_t{0});
    player.advance(flicksFor(5, 24));
    CHECK_EQ(player.position(), std::uint64_t{0});
    player.restart();
    CHECK(player.status() == PlaybackStatus::Playing);
    player.advance(flicksFor(5, 24));
    CHECK_EQ(player.position(), 5 * U);
    player.restart(); // Restarting a playing clip goes back to the start.
    CHECK_EQ(player.position(), std::uint64_t{0});
}

SCHUIMM_TEST(AnimationPlayer_SelectingTheActiveClipDoesNotRestartIt)
{
    const auto resource = heroResource();
    AnimationPlayer player;
    CHECK(player.play(clipOf(resource, "idle")));
    player.advance(flicksFor(7, 24) + 3);
    const std::uint64_t position = player.position();
    const std::uint64_t generation = player.playbackGeneration();
    CHECK(!player.play(clipOf(resource, "idle")));
    CHECK_EQ(player.position(), position);
    player.pause();
    CHECK(!player.play(clipOf(resource, "idle")));
    CHECK(player.status() == PlaybackStatus::Paused); // Still paused.
    CHECK_EQ(player.position(), position);
    CHECK_EQ(player.playbackGeneration(), generation);
}

SCHUIMM_TEST(AnimationPlayer_SelectingAStoppedOrFinishedClipStartsItAgain)
{
    const auto resource = heroResource();
    AnimationPlayer player;
    player.play(clipOf(resource, "wave"));
    player.advance(flicksPerSecond * 5);
    REQUIRE(player.status() == PlaybackStatus::Finished);
    CHECK(player.play(clipOf(resource, "wave")));
    CHECK(player.status() == PlaybackStatus::Playing);
    CHECK_EQ(player.position(), std::uint64_t{0});
    player.advance(flicksFor(3, 12));
    player.stop();
    CHECK(player.play(clipOf(resource, "wave")));
    CHECK(player.status() == PlaybackStatus::Playing);
}

SCHUIMM_TEST(AnimationPlayer_SwitchingClips)
{
    const auto resource = heroResource();
    AnimationPlayer player;
    player.play(clipOf(resource, "idle"));
    player.advance(flicksFor(12, 24));
    CHECK(player.play(clipOf(resource, "wave")));
    CHECK(player.clip() == clipOf(resource, "wave"));
    CHECK_EQ(player.position(), std::uint64_t{0});
    CHECK(player.play(clipOf(resource, "idle")));
    CHECK_EQ(player.frameIndex(), std::size_t{0});
    // An invalid reference clears the clip.
    CHECK(!player.play(AnimationClipRef()));
    CHECK(!player.hasClip());
    CHECK(player.status() == PlaybackStatus::Stopped);
}

SCHUIMM_TEST(AnimationPlayer_TexturePagesDoNotAffectPlayback)
{
    // The walk clip changes image (texture page) on almost every sprite; playback neither
    // restarts nor changes identity, and its timing is that of the holds alone.
    const auto resource = heroResource();
    AnimationPlayer player;
    player.play(clipOf(resource, "walk"));
    const std::uint64_t generation = player.playbackGeneration();
    const char* const images[] = {"Images/hero.png", "Images/hero.png", "Images/hero_2.png", "Images/hero_2.png",
                                  "Images/hero.png", "Images/wave.png", "Images/wave.png", "Images/wave.png",
                                  "Images/single.png"};
    for (int loop = 0; loop < 3; ++loop) {
        for (std::uint64_t frame = 0; frame < 9; ++frame) {
            CHECK(player.currentSprite().image.view() == images[frame]);
            CHECK_EQ(player.timelineFrame(), frame);
            player.advance(flicksFor(1, 24));
        }
    }
    CHECK_EQ(player.position(), std::uint64_t{0});
    CHECK_EQ(player.playbackGeneration(), generation);
    CHECK(player.status() == PlaybackStatus::Playing);
}

SCHUIMM_TEST(AnimationPlayer_PlayersSharingAResourceAreIndependent)
{
    const auto resource = heroResource();
    AnimationPlayer a;
    AnimationPlayer b;
    a.play(clipOf(resource, "idle"));
    b.play(clipOf(resource, "idle"));
    a.advance(flicksFor(11, 24));
    b.advance(flicksFor(3, 24));
    b.pause();
    CHECK_EQ(a.frameIndex(), std::size_t{1});
    CHECK_EQ(b.frameIndex(), std::size_t{0});
    CHECK(a.status() == PlaybackStatus::Playing);
    CHECK(b.status() == PlaybackStatus::Paused);
}

SCHUIMM_TEST(AnimationPlayer_KeepsItsClipAliveAfterTheResourceIsReleased)
{
    AnimationPlayer player;
    std::weak_ptr<const AnimationResource> watch;
    {
        auto resource = heroResource();
        watch = resource;
        player.play(clipOf(resource, "idle"));
    } // The cache's (here: the test's) reference is gone.
    CHECK(!watch.expired());
    player.advance(flicksFor(11, 24));
    CHECK(player.currentSprite().source == (RectI{32, 0, 40, 70}));
    player.play(AnimationClipRef());
    CHECK(watch.expired()); // Released with the last player.
}

SCHUIMM_TEST(AnimationPlayer_RestoresOnlyStatesThatFitTheClip)
{
    const auto resource = heroResource();
    const AnimationClipRef idle = clipOf(resource, "idle"); // Looping, 30 frames.
    const AnimationClipRef wave = clipOf(resource, "wave"); // Not looping, 10 frames.
    using S = AnimationPlayer::State;
    CHECK(AnimationPlayer::fits(idle, S{true, PlaybackStatus::Playing, 30 * U - 1, 4}));
    CHECK(AnimationPlayer::fits(idle, S{true, PlaybackStatus::Paused, 17 * U / 3, 4}));
    CHECK(!AnimationPlayer::fits(idle, S{true, PlaybackStatus::Playing, 30 * U, 4}));
    CHECK(!AnimationPlayer::fits(idle, S{true, PlaybackStatus::Finished, 30 * U, 4})); // Loops never finish.
    CHECK(AnimationPlayer::fits(wave, S{true, PlaybackStatus::Finished, 10 * U, 4}));
    CHECK(!AnimationPlayer::fits(wave, S{true, PlaybackStatus::Finished, 10 * U - 1, 4}));
    CHECK(!AnimationPlayer::fits(wave, S{true, PlaybackStatus::Stopped, 1, 4}));
    CHECK(AnimationPlayer::fits(wave, S{true, PlaybackStatus::Stopped, 0, 4}));
    CHECK(!AnimationPlayer::fits(wave, S{false, PlaybackStatus::Stopped, 0, 4}));
    CHECK(!AnimationPlayer::fits(wave, S{true, static_cast<PlaybackStatus>(7), 0, 4}));
    CHECK(!AnimationPlayer::fits(wave, S{true, PlaybackStatus::Playing, std::numeric_limits<std::uint64_t>::max(), 4}));
    CHECK(AnimationPlayer::fits(AnimationClipRef(), S{false, PlaybackStatus::Stopped, 0, 9}));
    CHECK(!AnimationPlayer::fits(AnimationClipRef(), S{false, PlaybackStatus::Stopped, 1, 9}));

    // A restored player continues exactly where the captured one was.
    AnimationPlayer original;
    original.play(idle);
    original.advance(animationFlicks(0.3337));
    AnimationPlayer restored;
    REQUIRE(restored.restoreState(idle, original.state()));
    CHECK(restored.state() == original.state());
    for (const double seconds : {0.016, 0.5, 2.25}) {
        original.advance(animationFlicks(seconds));
        restored.advance(animationFlicks(seconds));
        CHECK(restored.state() == original.state());
    }
    // A state that does not fit changes nothing.
    const S before = restored.state();
    CHECK(!restored.restoreState(wave, S{true, PlaybackStatus::Playing, 10 * U, 99}));
    CHECK(restored.state() == before);
}

// --- Playback speed (Milestone 4.10 Part III) ---

SCHUIMM_TEST(AnimationTime_PlaybackSpeedsAreFixedPointInARange)
{
    CHECK_EQ(playbackSpeedUnits(1.0).value_or(0), playbackSpeedOne);
    CHECK_EQ(playbackSpeedUnits(0.5).value_or(0), playbackSpeedOne / 2);
    CHECK_EQ(playbackSpeedUnits(minPlaybackSpeed).value_or(0), minPlaybackSpeedUnits);
    CHECK_EQ(playbackSpeedUnits(maxPlaybackSpeed).value_or(0), maxPlaybackSpeedUnits);
    CHECK_EQ(playbackSpeedUnits(1.0 / 3.0).value_or(0), std::uint32_t{349525}); // Nearest 1/2^20.
    CHECK(playbackSpeedValue(playbackSpeedOne / 4) == 0.25);
    for (const double bad : {0.0, -1.0, 0.000999, 1000.001, std::numeric_limits<double>::quiet_NaN(),
                             std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()}) {
        CHECK(!playbackSpeedUnits(bad).has_value());
    }
    CHECK(!isPlaybackSpeed(0));
    CHECK(!isPlaybackSpeed(maxPlaybackSpeedUnits + 1));
}

SCHUIMM_TEST(AnimationPlayer_SpeedScalesTheAuthoredRate)
{
    const auto resource = uniformClip(24, 1, 100'000);
    const auto speeded = [&](double speed, double seconds) {
        AnimationPlayer player;
        player.setSpeed(*playbackSpeedUnits(speed));
        player.play(clipOf(resource, "c"));
        player.advance(animationFlicks(seconds));
        return player.position();
    };
    CHECK_EQ(speeded(1.0, 1.0), 24 * U);
    CHECK_EQ(speeded(2.0, 1.0), 48 * U); // 24 FPS at speed 2: 48 timeline frames a second.
    CHECK_EQ(speeded(0.5, 1.0), 12 * U);
    CHECK_EQ(speeded(0.25, 2.0), 12 * U);
    CHECK_EQ(speeded(1000.0, 0.5), 12'000 * U);
    // The slowest speed: a thousandth (2^-20 exact) of the rate.
    const std::uint64_t slow = speeded(minPlaybackSpeed, 1000.0);
    CHECK_EQ(slow, ((1000 * flicksPerSecond * minPlaybackSpeedUnits) >> playbackSpeedFractionBits) * 24);
}

SCHUIMM_TEST(AnimationPlayer_SpeedOneIsExactlyTheUnscaledPlayback)
{
    const auto resource = heroResource();
    AnimationPlayer plain;
    AnimationPlayer one;
    plain.play(clipOf(resource, "idle"));
    one.play(clipOf(resource, "idle"));
    one.setSpeed(playbackSpeedOne);
    for (const std::uint64_t flicks : {std::uint64_t{1}, std::uint64_t{7}, std::uint64_t{123'456'789}, maxAdvanceFlicks,
                                       std::numeric_limits<std::uint64_t>::max()}) {
        plain.advance(flicks);
        one.advance(flicks);
        CHECK(plain.state() == one.state());
        CHECK_EQ(one.remainder(), std::uint32_t{0});
    }
}

SCHUIMM_TEST(AnimationPlayer_FractionalSpeedsCarryTheirRemainder)
{
    // A minute at speed 1/3 in one update and in 3600 irregular ones (any split of the same flicks)
    // ends on exactly the same position and remainder.
    const auto resource = uniformClip(24, 1, 1'000'000);
    const std::uint32_t third = *playbackSpeedUnits(1.0 / 3.0);
    AnimationPlayer once;
    AnimationPlayer split;
    for (AnimationPlayer* player : {&once, &split}) {
        player->setSpeed(third);
        player->play(clipOf(resource, "c"));
    }
    const std::uint64_t minute = 60 * flicksPerSecond;
    once.advance(minute);
    std::uint64_t left = minute;
    std::uint64_t step = 7;
    for (int i = 0; left > 0; ++i) {
        const std::uint64_t part = std::min(left, (step * 2654435761u) % 23'000'000 + 1);
        split.advance(part);
        left -= part;
        step += static_cast<std::uint64_t>(i);
    }
    CHECK(split.state() == once.state());
    // The exact clip time: floor(minute * third / 2^20) flicks.
    const std::uint64_t clipFlicks = (minute * third) >> playbackSpeedFractionBits;
    CHECK_EQ(once.position(), clipFlicks * 24);
    CHECK_EQ(once.remainder(), static_cast<std::uint32_t>((minute * third) & (playbackSpeedOne - 1)));
}

SCHUIMM_TEST(AnimationPlayer_SpeedChangesKeepThePlayback)
{
    const auto resource = heroResource();
    AnimationPlayer player;
    player.play(clipOf(resource, "wave")); // 10 frames at 12 FPS, not looping.
    player.setSpeed(*playbackSpeedUnits(0.3));
    player.advance(animationFlicks(0.1));
    const AnimationPlayer::State before = player.state();
    // Changing the speed, also while paused, moves nothing and keeps the playback.
    player.pause();
    player.setSpeed(*playbackSpeedUnits(4.0));
    player.advance(animationFlicks(1.0));
    CHECK_EQ(player.position(), before.position);
    CHECK_EQ(player.remainder(), before.remainder);
    CHECK_EQ(player.playbackGeneration(), before.generation);
    player.resume();
    // The rest of the wave at speed 4: it finishes when the timeline reaches its end.
    const std::uint64_t rest = 10 * U - before.position;
    const std::uint64_t clipNeeded = (rest + 11) / 12;     // Clip flicks (12 units each), rounded up.
    const std::uint64_t needed = (clipNeeded + 3) / 4;     // Engine flicks at 4x, rounded up.
    CHECK(!player.advance(needed - 2).finished);
    CHECK(player.advance(2).finished);
    CHECK(player.status() == PlaybackStatus::Finished);
    CHECK_EQ(player.remainder(), std::uint32_t{0});
    // The speed stays with the player: across stop, restart and another clip.
    player.stop();
    player.play(clipOf(resource, "idle"));
    CHECK_EQ(player.speed(), playbackSpeedUnits(4.0).value_or(0));
    player.advance(animationFlicks(0.25));
    CHECK_EQ(player.position(), 24 * U); // 0.25 s at 4x: one second of 24 FPS.
}

SCHUIMM_TEST(AnimationPlayer_HugeUpdatesAtHighSpeedStayBounded)
{
    const auto longest = uniformClip(240, 1, static_cast<int>(maxClipLength));
    AnimationPlayer far;
    far.setSpeed(maxPlaybackSpeedUnits);
    far.play(clipOf(longest, "c"));
    // 10^6 s at 1000x would be 10^9 s of clip time: clip time per update is capped at 10^6 s.
    far.advance(std::numeric_limits<std::uint64_t>::max());
    CHECK_EQ(far.position(), (std::uint64_t{240'000'000} % maxClipLength) * U);
    const auto resource = heroResource();
    AnimationPlayer once;
    once.setSpeed(maxPlaybackSpeedUnits);
    once.play(clipOf(resource, "wave"));
    CHECK(once.advance(maxAdvanceFlicks).finished);
}

SCHUIMM_TEST(AnimationPlayer_RestoresSpeedAndRemainder)
{
    const auto resource = heroResource();
    const AnimationClipRef idle = clipOf(resource, "idle");
    using S = AnimationPlayer::State;
    CHECK(AnimationPlayer::fits(idle, S{true, PlaybackStatus::Playing, U, 4, minPlaybackSpeedUnits, playbackSpeedOne - 1}));
    CHECK(!AnimationPlayer::fits(idle, S{true, PlaybackStatus::Playing, U, 4, 0, 0}));
    CHECK(!AnimationPlayer::fits(idle, S{true, PlaybackStatus::Playing, U, 4, maxPlaybackSpeedUnits + 1, 0}));
    CHECK(!AnimationPlayer::fits(idle, S{true, PlaybackStatus::Playing, U, 4, playbackSpeedOne, playbackSpeedOne}));
    CHECK(!AnimationPlayer::fits(idle, S{true, PlaybackStatus::Stopped, 0, 4, playbackSpeedOne, 1}));
    AnimationPlayer original;
    original.setSpeed(*playbackSpeedUnits(0.7));
    original.play(idle);
    original.advance(animationFlicks(0.3337));
    REQUIRE(original.remainder() != 0);
    AnimationPlayer restored;
    REQUIRE(restored.restoreState(idle, original.state()));
    for (const double seconds : {0.016, 0.5, 2.25}) {
        original.advance(animationFlicks(seconds));
        restored.advance(animationFlicks(seconds));
        CHECK(restored.state() == original.state());
    }
}

// --- Animation events (Milestone 4.10 Part III) ---

namespace {

// A clip "c" of `length` timeline frames at `fps` with `events` ("frame:name" pairs).
AnimationClipRef eventClip(int fps, int length, bool loop, std::initializer_list<std::pair<int, const char*>> events)
{
    std::string list;
    for (const auto& [frame, name] : events) {
        list += concat(list.empty() ? "" : ", ", R"({ "frame": )", frame, R"(, "event": ")", name, R"(" })");
    }
    auto resource = decode(concat(R"({ "version": 1, "clips": { "c": { "fps": )", fps, R"(, "loop": )", loop ? "true" : "false",
                                  R"(, "frames": [ { "image": "Images/single.png", "hold": )", length, R"( } ], "events": [ )",
                                  list, " ] } } }"));
    REQUIRE(resource.has_value());
    return *AnimationClipRef::find(std::make_shared<const AnimationResource>(std::move(*resource)), "c");
}

// The events an advance of `player` passes, space-separated ("" for none), then "|finished".
std::string crossed(AnimationPlayer& player, std::uint64_t flicks, std::uint64_t* dropped = nullptr)
{
    const AdvanceResult result = player.advance(flicks);
    std::string names;
    const EventTraversal traversal = forEachCrossedEvent(player.clip(), result, maxEventsPerAdvance, [&](const ClipEvent& e) {
        names += concat(names.empty() ? "" : " ", e.name);
    });
    CHECK_EQ(traversal.visited, static_cast<std::size_t>(std::ranges::count(names, ' ') + (names.empty() ? 0 : 1)));
    if (dropped != nullptr) *dropped = traversal.dropped;
    if (result.finished) names += "|finished";
    return names;
}

} // namespace

SCHUIMM_TEST(AnimationEvents_ReachedEventsComeInTimelineOrderOnce)
{
    // 10 FPS, ten frames: frame f is reached at f / 10 s.
    const AnimationClipRef clip = eventClip(10, 10, false, {{0, "start"}, {3, "three"}, {7, "seven"}, {7, "also_seven"},
                                                            {10, "end"}});
    AnimationPlayer player;
    player.play(clip);
    CHECK(player.startPending());
    CHECK_EQ(crossed(player, animationFlicks(0.25)), std::string("start"));   // 0 .. 2.5
    CHECK(!player.startPending());
    CHECK_EQ(crossed(player, animationFlicks(0.05)), std::string("three"));   // .. exactly 3: reached
    CHECK_EQ(crossed(player, animationFlicks(0.01)), std::string(""));        // Not again.
    CHECK_EQ(crossed(player, animationFlicks(0.5)), std::string("seven also_seven")); // Skipping frames 4 to 6.
    CHECK_EQ(crossed(player, animationFlicks(5.0)), std::string("end|finished")); // The end before the finish.
    CHECK_EQ(crossed(player, animationFlicks(5.0)), std::string(""));         // Finished: nothing more.
    // Everything in one advance.
    player.play(clip);
    CHECK_EQ(crossed(player, animationFlicks(100.0)), std::string("start three seven also_seven end|finished"));
}

SCHUIMM_TEST(AnimationEvents_LoopsReachFrameZeroAtEveryWrap)
{
    const AnimationClipRef clip = eventClip(10, 10, true, {{0, "zero"}, {5, "five"}});
    AnimationPlayer player;
    player.play(clip);
    CHECK_EQ(crossed(player, animationFlicks(2.5)), std::string("zero five zero five zero five")); // 0 .. 25 frames
    CHECK_EQ(crossed(player, animationFlicks(0.5)), std::string("zero"));  // .. 30: the wrap is frame 0
    CHECK_EQ(crossed(player, animationFlicks(0.49)), std::string(""));
    CHECK_EQ(crossed(player, animationFlicks(0.01)), std::string("five"));
    // Any split of the same time reaches the same events in the same order.
    AnimationPlayer whole;
    AnimationPlayer split;
    whole.setSpeed(*playbackSpeedUnits(1.37));
    split.setSpeed(*playbackSpeedUnits(1.37));
    whole.play(clip);
    split.play(clip);
    const std::string all = crossed(whole, animationFlicks(7.0));
    std::string parts;
    std::uint64_t left = animationFlicks(7.0);
    for (std::uint64_t i = 1; left > 0; ++i) {
        const std::uint64_t step = std::min(left, (i * 7919u % 40) * flicksPerSecond / 97 + 1);
        const std::string names = crossed(split, step);
        if (!names.empty()) parts += concat(parts.empty() ? "" : " ", names);
        left -= step;
    }
    CHECK_EQ(parts, all);
    CHECK(split.state() == whole.state());
}

SCHUIMM_TEST(AnimationEvents_StartsArePendingUntilTimePasses)
{
    const AnimationClipRef clip = eventClip(10, 10, true, {{0, "zero"}});
    const AnimationClipRef other = eventClip(10, 10, true, {{0, "other_zero"}});
    AnimationPlayer player;
    player.play(clip);
    CHECK_EQ(crossed(player, 0), std::string("")); // No time: still pending.
    CHECK(player.startPending());
    player.pause();
    CHECK_EQ(crossed(player, animationFlicks(1.0)), std::string("")); // Paused: still pending.
    player.resume();
    CHECK_EQ(crossed(player, 1), std::string("zero")); // One flick: the start, though the clip barely moves.
    CHECK(!player.play(clip));                          // Redundant: no new start.
    CHECK(!player.startPending());
    CHECK_EQ(crossed(player, animationFlicks(0.5)), std::string(""));
    player.restart();
    CHECK_EQ(crossed(player, animationFlicks(0.5)), std::string("zero"));
    player.play(clip);
    player.stop(); // Stopping drops the start.
    CHECK(!player.startPending());
    CHECK_EQ(crossed(player, animationFlicks(0.5)), std::string(""));
    player.play(other); // Another clip: its start.
    CHECK_EQ(crossed(player, animationFlicks(0.5)), std::string("other_zero"));
    // Restoring keeps whether the start was still pending, and only a playback that has not moved
    // can have one.
    using S = AnimationPlayer::State;
    CHECK(AnimationPlayer::fits(clip, S{true, PlaybackStatus::Playing, 0, 3, playbackSpeedOne, 0, true}));
    CHECK(AnimationPlayer::fits(clip, S{true, PlaybackStatus::Paused, 0, 3, playbackSpeedOne, 0, true}));
    CHECK(!AnimationPlayer::fits(clip, S{true, PlaybackStatus::Playing, 1, 3, playbackSpeedOne, 0, true}));
    CHECK(!AnimationPlayer::fits(clip, S{true, PlaybackStatus::Playing, 0, 3, playbackSpeedOne, 1, true}));
    CHECK(!AnimationPlayer::fits(clip, S{true, PlaybackStatus::Stopped, 0, 3, playbackSpeedOne, 0, true}));
    AnimationPlayer restored;
    REQUIRE(restored.restoreState(clip, S{true, PlaybackStatus::Playing, 0, 3, playbackSpeedOne, 0, true}));
    CHECK_EQ(crossed(restored, 1), std::string("zero"));
    REQUIRE(restored.restoreState(clip, S{true, PlaybackStatus::Playing, 0, 3, playbackSpeedOne, 0, false}));
    CHECK_EQ(crossed(restored, 1), std::string(""));
}

SCHUIMM_TEST(AnimationEvents_SpeedChangesWhenEventsAreReached)
{
    const AnimationClipRef clip = eventClip(10, 10, false, {{4, "four"}, {8, "eight"}});
    AnimationPlayer player;
    player.setSpeed(*playbackSpeedUnits(2.0));
    player.play(clip);
    CHECK_EQ(crossed(player, animationFlicks(0.2)), std::string("four")); // Frame 4 at 0.2 s.
    player.setSpeed(*playbackSpeedUnits(0.5));
    CHECK_EQ(crossed(player, animationFlicks(0.79)), std::string(""));
    CHECK_EQ(crossed(player, animationFlicks(0.01)), std::string("eight")); // 0.8 s more at half speed.
}

SCHUIMM_TEST(AnimationEvents_HugeAdvancesReportABoundedNumber)
{
    // One timeline frame at 240 FPS and 1000x: a second passes frame 0 240 000 times.
    const AnimationClipRef clip = eventClip(240, 1, true, {{0, "tick"}});
    AnimationPlayer player;
    player.setSpeed(maxPlaybackSpeedUnits);
    player.play(clip);
    std::uint64_t dropped = 0;
    const std::string names = crossed(player, flicksPerSecond, &dropped);
    CHECK_EQ(static_cast<std::size_t>(std::ranges::count(names, ' ') + 1), maxEventsPerAdvance);
    CHECK_EQ(dropped, std::uint64_t{240'001} - maxEventsPerAdvance); // Its start and 240 000 wraps.
    CHECK_EQ(player.position(), std::uint64_t{0});                    // The timeline advanced fully.
    // The longest update at the highest speed stays fast and exact.
    const auto many = eventClip(240, 1, true, {{0, "a"}, {0, "b"}});
    AnimationPlayer far;
    far.setSpeed(maxPlaybackSpeedUnits);
    far.play(many);
    (void)crossed(far, std::numeric_limits<std::uint64_t>::max(), &dropped);
    // 10^6 s of clip time (the cap) at 240 FPS: 2.4e8 wraps plus the start, two events each.
    CHECK_EQ(dropped, std::uint64_t{2} * 240'000'001 - maxEventsPerAdvance);
}

SCHUIMM_TEST(AnimationPlayer_StatusNames)
{
    CHECK(std::string_view(playbackStatusName(PlaybackStatus::Finished)) == "finished");
    CHECK(std::string_view(playbackStatusName(PlaybackStatus::Paused)) == "paused");
}

#include "TestFramework.h"

#include "Animation/SpriteSheetLoader.h"
#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/Image/ImageLoader.h"
#include "TestAssets.h"

#include <cstdio>
#include <map>
#include <string>
#include <string_view>

using namespace schuimm;
using namespace schuimm::animation;

namespace {

std::span<const std::byte> bytesOf(std::string_view text)
{
    return std::as_bytes(std::span(text.data(), text.size()));
}

Result<Extent2D> fakeImageSize(const AssetPath& image)
{
    static const std::map<std::string, Extent2D, std::less<>> sizes = {
        {"Images/hero_1.png", {256, 128}},
        {"Images/hero_2.png", {128, 64}},
        {"Images/small.png", {30, 40}},
    };
    const auto found = sizes.find(image.view());
    if (found == sizes.end()) return makeError(ErrorCode::NotFound, concat("asset '", image.view(), "' does not exist"));
    return found->second;
}

Result<SpriteSheet> decode(std::string_view text, const ImageSizeFunction& sizes = fakeImageSize)
{
    return decodeSpriteSheet(bytesOf(text), "Hero.sprites.json", sizes);
}

bool contains(std::string_view text, std::string_view part)
{
    if (text.find(part) != std::string_view::npos) return true;
    std::fprintf(stderr, "    message: %.*s\n    expected to contain: %.*s\n", static_cast<int>(text.size()),
                 text.data(), static_cast<int>(part.size()), part.data());
    return false;
}

#define CHECK_SHEET_ERROR(text, expectedCode, expected)                                            \
    do {                                                                                           \
        const auto result_ = decode(text);                                                         \
        CHECK(!result_.has_value());                                                               \
        if (!result_.has_value()) {                                                                \
            CHECK(result_.error().code == (expectedCode));                                         \
            CHECK(contains(result_.error().message, expected));                                    \
        }                                                                                          \
    } while (false)

#define CHECK_INVALID(text, expected) CHECK_SHEET_ERROR(text, ErrorCode::InvalidData, expected)

// A sheet with the pages hero_1 ("a") and hero_2 ("b") and the given extra root members.
std::string sheetWith(std::string_view members)
{
    return concat(R"({ "version": 1, "pages": { "a": "Images/hero_1.png", "b": "Images/hero_2.png" }, )", members, " }");
}

// A sheet with one grid on page "a" made of the given grid members.
std::string gridWith(std::string_view gridMembers)
{
    return sheetWith(concat(R"("grids": [ { "page": "a", )", gridMembers, " } ]"));
}

const NamedSprite& spriteOf(const SpriteSheet& sheet, std::string_view name)
{
    const NamedSprite* sprite = sheet.find(name);
    if (!sprite) {
        std::fprintf(stderr, "    no sprite '%.*s'\n", static_cast<int>(name.size()), name.data());
        std::abort();
    }
    return *sprite;
}

} // namespace

// --- Pages and manual sprites ---

SCHUIMM_TEST(SpriteSheet_SinglePageManualSprites)
{
    const auto sheet = decode(R"({ "version": 1, "pages": { "main": "Images/small.png" },
        "sprites": {
            "whole": { "page": "main", "source": [0, 0, 30, 40], "pivot": [15, 40] },
            "corner": { "page": "main", "source": [20, 30, 10, 10] } } })");
    REQUIRE(sheet.has_value());
    REQUIRE(sheet->pages.size() == 1);
    CHECK(sheet->pages[0].name == "main");
    CHECK(sheet->pages[0].image.view() == "Images/small.png");
    CHECK(sheet->pages[0].size == (Extent2D{30, 40}));
    REQUIRE(sheet->sprites.size() == 2);
    // Sorted by name.
    CHECK(sheet->sprites[0].name == "corner");
    CHECK(sheet->sprites[1].name == "whole");
    const NamedSprite& whole = spriteOf(*sheet, "whole");
    CHECK(whole.sprite.image.view() == "Images/small.png");
    CHECK(whole.sprite.source == (RectI{0, 0, 30, 40}));
    CHECK(whole.sprite.pivot == (Vec2{15, 40}));
    // The pivot defaults to [0, 0].
    CHECK(spriteOf(*sheet, "corner").sprite.pivot == (Vec2{0, 0}));
    CHECK(sheet->find("missing") == nullptr);
}

SCHUIMM_TEST(SpriteSheet_MultiplePagesResolveNamedSprites)
{
    const auto sheet = decode(sheetWith(R"("sprites": {
        "walk_01": { "page": "a", "source": [0, 0, 64, 128], "pivot": [32, 128] },
        "walk_02": { "page": "a", "source": [64, 0, 64, 128], "pivot": [32, 128] },
        "walk_03": { "page": "b", "source": [0, 0, 64, 64], "pivot": [32, 64] } })"));
    REQUIRE(sheet.has_value());
    REQUIRE(sheet->pages.size() == 2);
    CHECK(sheet->findPage("b") == std::optional<std::size_t>(1));
    CHECK(!sheet->findPage("c").has_value());
    const NamedSprite& third = spriteOf(*sheet, "walk_03");
    CHECK_EQ(third.page, std::size_t{1});
    CHECK(third.sprite.image.view() == "Images/hero_2.png");
    CHECK(third.sprite.source == (RectI{0, 0, 64, 64}));
    CHECK(spriteOf(*sheet, "walk_02").sprite.image.view() == "Images/hero_1.png");
}

SCHUIMM_TEST(SpriteSheet_PackedSpritesOfDifferentSizesAndTrimmedPivots)
{
    // Packed, trimmed artwork: different sizes, pivots outside their rectangles, and two
    // sprites sharing the same pixels with different pivots (overlap is allowed).
    const auto sheet = decode(sheetWith(R"("sprites": {
        "head": { "page": "a", "source": [10, 4, 20, 24], "pivot": [10, 90] },
        "hand": { "page": "a", "source": [40, 50, 7, 9], "pivot": [-12.5, 3] },
        "head_tilted": { "page": "a", "source": [10, 4, 20, 24], "pivot": [12, 88] } })"));
    REQUIRE(sheet.has_value());
    CHECK(spriteOf(*sheet, "head").sprite.pivot == (Vec2{10, 90}));
    CHECK(spriteOf(*sheet, "hand").sprite.source == (RectI{40, 50, 7, 9}));
    CHECK(spriteOf(*sheet, "hand").sprite.pivot == (Vec2{-12.5f, 3}));
    CHECK(spriteOf(*sheet, "head_tilted").sprite.source == spriteOf(*sheet, "head").sprite.source);
}

SCHUIMM_TEST(SpriteSheet_PageImagesAreAskedOnceEvenWhenShared)
{
    int calls = 0;
    const ImageSizeFunction counting = [&calls](const AssetPath& image) {
        ++calls;
        return fakeImageSize(image);
    };
    // Two pages naming one image.
    const auto sheet = decode(R"({ "version": 1,
        "pages": { "one": "Images/hero_1.png", "two": "Images/hero_1.png", "three": "Images/small.png" },
        "sprites": { "x": { "page": "two", "source": [0, 0, 1, 1] } } })",
                              counting);
    REQUIRE(sheet.has_value());
    CHECK_EQ(calls, 2);
    // Pages are sorted by name: one, three, two.
    CHECK(sheet->pages[*sheet->findPage("one")].image == sheet->pages[*sheet->findPage("two")].image);
}

// --- Grids ---

SCHUIMM_TEST(SpriteSheet_GridCellsAreRowMajorWithOriginAndSpacing)
{
    const auto sheet = decode(gridWith(R"("origin": [4, 2], "cell_size": [30, 20], "columns": 3, "rows": 2,
        "spacing": [2, 6], "pivot": [15, 20],
        "names": ["c0r0", "c1r0", "c2r0", "c0r1", "c1r1", "c2r1"])"));
    REQUIRE(sheet.has_value());
    CHECK_EQ(sheet->sprites.size(), std::size_t{6});
    CHECK(spriteOf(*sheet, "c0r0").sprite.source == (RectI{4, 2, 30, 20}));
    CHECK(spriteOf(*sheet, "c1r0").sprite.source == (RectI{36, 2, 30, 20}));
    CHECK(spriteOf(*sheet, "c2r0").sprite.source == (RectI{68, 2, 30, 20}));
    CHECK(spriteOf(*sheet, "c0r1").sprite.source == (RectI{4, 28, 30, 20}));
    CHECK(spriteOf(*sheet, "c2r1").sprite.source == (RectI{68, 28, 30, 20}));
    // Every cell shares the grid's pivot and page.
    CHECK(spriteOf(*sheet, "c2r1").sprite.pivot == (Vec2{15, 20}));
    CHECK(spriteOf(*sheet, "c2r1").sprite.image.view() == "Images/hero_1.png");
}

SCHUIMM_TEST(SpriteSheet_GridDefaultsAndUnusedCells)
{
    const auto sheet = decode(gridWith(R"("origin": [0, 0], "cell_size": [64, 64], "columns": 4, "rows": 2,
        "names": ["a0", null, "a2", null, null, "b1", null, "b3"])"));
    REQUIRE(sheet.has_value());
    CHECK_EQ(sheet->sprites.size(), std::size_t{4});
    // No spacing, pivot [0, 0].
    CHECK(spriteOf(*sheet, "a2").sprite.source == (RectI{128, 0, 64, 64}));
    CHECK(spriteOf(*sheet, "b1").sprite.source == (RectI{64, 64, 64, 64}));
    CHECK(spriteOf(*sheet, "b3").sprite.source == (RectI{192, 64, 64, 64}));
    CHECK(spriteOf(*sheet, "b3").sprite.pivot == (Vec2{0, 0}));
}

SCHUIMM_TEST(SpriteSheet_GridCellsMayHaveTheirOwnPivot)
{
    constexpr std::string_view cells = R"("origin": [0, 0], "cell_size": [64, 128], "columns": 4, "rows": 1,
        "names": ["walk_01", "walk_02", null, "walk_04"])";
    const auto shared = decode(gridWith(concat(R"("pivot": [32, 128], )", cells)));
    const auto empty = decode(gridWith(concat(R"("pivot": [32, 128], "pivots": {}, )", cells)));
    REQUIRE(shared.has_value() && empty.has_value());
    CHECK(*shared == *empty);

    const auto sheet = decode(gridWith(concat(
        R"("pivot": [32, 128], "pivots": { "walk_02": [30.5, 128], "walk_04": [-12, 400] }, )", cells)));
    REQUIRE(sheet.has_value());
    CHECK(spriteOf(*sheet, "walk_01").sprite.pivot == (Vec2{32, 128}));
    CHECK(spriteOf(*sheet, "walk_02").sprite.pivot == (Vec2{30.5f, 128}));
    // Outside the cell on both axes: not clamped.
    CHECK(spriteOf(*sheet, "walk_04").sprite.pivot == (Vec2{-12, 400}));
    CHECK(spriteOf(*sheet, "walk_04").sprite.source == (RectI{192, 0, 64, 128}));

    // Without a shared pivot the other cells keep [0, 0].
    const auto bare = decode(gridWith(concat(R"("pivots": { "walk_02": [1, 2] }, )", cells)));
    REQUIRE(bare.has_value());
    CHECK(spriteOf(*bare, "walk_01").sprite.pivot == (Vec2{0, 0}));
    CHECK(spriteOf(*bare, "walk_02").sprite.pivot == (Vec2{1, 2}));
}

SCHUIMM_TEST(SpriteSheet_RejectsBadGridPivots)
{
    const auto grid = [](std::string_view pivots) {
        return gridWith(concat(R"("origin": [0, 0], "cell_size": [8, 8], "columns": 2, "rows": 1,
            "names": ["one", null], "pivots": )", pivots));
    };
    CHECK_INVALID(grid("[]"), "grids[0].pivots:");
    CHECK_INVALID(grid(R"({ "one": [1] })"), "grids[0].pivots.one:");
    CHECK_INVALID(grid(R"({ "one": null })"), "grids[0].pivots.one:");
    CHECK_INVALID(grid(R"({ "one": ["x", 0] })"), "grids[0].pivots.one[0]:");
    CHECK_INVALID(grid(R"({ "one": [0, 2000000] })"), "grids[0].pivots.one[1]:");
    CHECK_INVALID(grid(R"({ "one": [1e999, 0] })"), "Hero.sprites.json");
    CHECK_INVALID(grid(R"({ "1one": [0, 0] })"), "invalid sprite name '1one'");
    CHECK_INVALID(grid(R"({ "two": [0, 0] })"), "no cell of this grid is named 'two'");
    CHECK_INVALID(grid(R"({ "one": [0, 0], "one": [1, 1] })"), "one");

    // A sprite of another grid, or a manual sprite, is not a cell of this grid.
    const auto other = [](std::string_view name) {
        return sheetWith(concat(R"("grids": [
            { "page": "a", "origin": [0, 0], "cell_size": [8, 8], "columns": 1, "rows": 1, "names": ["one"] },
            { "page": "b", "origin": [0, 0], "cell_size": [8, 8], "columns": 1, "rows": 1, "names": ["two"],
              "pivots": { ")", name, R"(": [0, 0] } } ],
            "sprites": { "head": { "page": "b", "source": [8, 0, 8, 8] } })"));
    };
    CHECK(decode(other("two")).has_value());
    CHECK_INVALID(other("one"), "grids[1].pivots.one: no cell of this grid is named 'one'");
    CHECK_INVALID(other("head"), "grids[1].pivots.head: no cell of this grid is named 'head'");
}

SCHUIMM_TEST(SpriteSheet_MixedGridsAndManualSpritesAcrossPages)
{
    // Two grids on page a (a walk row and a smaller row below it), one on page b, and manual
    // sprites on both pages, one of them inside a grid region.
    const auto sheet = decode(sheetWith(R"(
        "grids": [
            { "page": "a", "origin": [0, 0], "cell_size": [64, 64], "columns": 4, "rows": 1, "pivot": [32, 64],
              "names": ["walk_1", "walk_2", "walk_3", "walk_4"] },
            { "page": "a", "origin": [0, 64], "cell_size": [32, 32], "columns": 2, "rows": 1,
              "names": ["blink_1", "blink_2"] },
            { "page": "b", "origin": [0, 0], "cell_size": [64, 64], "columns": 2, "rows": 1, "pivot": [32, 64],
              "names": ["walk_5", "walk_6"] } ],
        "sprites": {
            "head": { "page": "a", "source": [0, 0, 64, 20], "pivot": [32, 90] },
            "hand": { "page": "b", "source": [100, 40, 8, 8], "pivot": [4, 4] } })"));
    REQUIRE(sheet.has_value());
    CHECK_EQ(sheet->sprites.size(), std::size_t{10});
    CHECK(spriteOf(*sheet, "walk_4").sprite.source == (RectI{192, 0, 64, 64}));
    CHECK(spriteOf(*sheet, "blink_2").sprite.source == (RectI{32, 64, 32, 32}));
    CHECK_EQ(spriteOf(*sheet, "walk_5").page, std::size_t{1});
    CHECK(spriteOf(*sheet, "walk_6").sprite.source == (RectI{64, 0, 64, 64}));
    CHECK(spriteOf(*sheet, "head").sprite.image.view() == "Images/hero_1.png");
    CHECK(spriteOf(*sheet, "hand").sprite.image.view() == "Images/hero_2.png");
}

// --- Validation ---

SCHUIMM_TEST(SpriteSheet_RejectsDuplicateSpriteNames)
{
    // Across pages (manual sprites cannot repeat a key: that is a duplicate JSON key).
    CHECK_INVALID(sheetWith(R"("sprites": { "x": { "page": "a", "source": [0, 0, 1, 1] },
                                            "x": { "page": "b", "source": [0, 0, 1, 1] } })"),
                  "duplicate property 'x'");
    // A grid and a manual sprite.
    CHECK_INVALID(sheetWith(R"("grids": [ { "page": "a", "origin": [0, 0], "cell_size": [8, 8], "columns": 2, "rows": 1,
                                            "names": ["x", "y"] } ],
                               "sprites": { "y": { "page": "b", "source": [0, 0, 1, 1] } })"),
                  "Hero.sprites.json: sprites.y: duplicate sprite 'y' (first defined by grids[0].names[1])");
    // Two grids on different pages.
    CHECK_INVALID(sheetWith(R"("grids": [
        { "page": "a", "origin": [0, 0], "cell_size": [8, 8], "columns": 1, "rows": 1, "names": ["x"] },
        { "page": "b", "origin": [0, 0], "cell_size": [8, 8], "columns": 1, "rows": 1, "names": ["x"] } ])"),
                  "grids[1].names[0]: duplicate sprite 'x' (first defined by grids[0].names[0])");
    // Within one grid.
    CHECK_INVALID(gridWith(R"("origin": [0, 0], "cell_size": [8, 8], "columns": 2, "rows": 1, "names": ["x", "x"])"),
                  "grids[0].names[1]: duplicate sprite 'x'");
}

SCHUIMM_TEST(SpriteSheet_RejectsBadPages)
{
    CHECK_INVALID(R"({ "version": 1, "pages": {}, "sprites": {} })", "pages: a spritesheet needs at least one page");
    CHECK_INVALID(R"({ "version": 1, "sprites": {} })", "pages: missing required property");
    CHECK_INVALID(R"({ "version": 1, "pages": { "1st": "Images/small.png" } })", "pages.1st: invalid page name '1st'");
    CHECK_INVALID(R"({ "version": 1, "pages": { "a": 3 } })", "pages.a:");
    CHECK_INVALID(R"({ "version": 1, "pages": { "a": "../outside.png" } })", "pages.a:");
    // A missing page image keeps its own code, with the page's path.
    CHECK_SHEET_ERROR(R"({ "version": 1, "pages": { "a": "Images/missing.png" },
                          "sprites": { "x": { "page": "a", "source": [0, 0, 1, 1] } } })",
                      ErrorCode::NotFound, "Hero.sprites.json: pages.a: asset 'Images/missing.png' does not exist");
    // Unknown page references.
    CHECK_INVALID(sheetWith(R"("sprites": { "x": { "page": "c", "source": [0, 0, 1, 1] } })"),
                  "sprites.x.page: unknown page 'c'");
    CHECK_INVALID(sheetWith(R"("grids": [ { "page": "c", "origin": [0, 0], "cell_size": [8, 8], "columns": 1, "rows": 1,
                                            "names": ["x"] } ])"),
                  "grids[0].page: unknown page 'c'");
    // Too many pages.
    std::string pages;
    for (std::size_t i = 0; i <= maxSpriteSheetPages; ++i) pages += concat(i == 0 ? "" : ", ", "\"p", i, "\": \"Images/small.png\"");
    CHECK_INVALID(concat(R"({ "version": 1, "pages": { )", pages, " } }"), "a spritesheet has at most 64 pages, found 65");
}

SCHUIMM_TEST(SpriteSheet_RejectsBadSources)
{
    CHECK_INVALID(sheetWith(R"("sprites": { "walk_03": { "page": "b", "source": [100, 0, 29, 64] } })"),
                  "Hero.sprites.json: sprites.walk_03.source: rectangle [100, 0, 29, 64] is not inside page 'b' (128x64)");
    CHECK_INVALID(sheetWith(R"("sprites": { "x": { "page": "b", "source": [0, 1, 128, 64] } })"),
                  "is not inside page 'b'");
    CHECK_INVALID(sheetWith(R"("sprites": { "x": { "page": "a", "source": [0, 0, 0, 10] } })"),
                  "sprites.x.source[2]: must be an integer from 1 to 16384");
    CHECK_INVALID(sheetWith(R"("sprites": { "x": { "page": "a", "source": [-1, 0, 4, 4] } })"),
                  "sprites.x.source[0]: must be an integer from 0 to 16384");
    CHECK_INVALID(sheetWith(R"("sprites": { "x": { "page": "a", "source": [0, 0, 4] } })"),
                  "sprites.x.source: expected a rectangle [x, y, width, height]");
    CHECK_INVALID(sheetWith(R"("sprites": { "x": { "page": "a", "source": [0, 0, 4, 1e30] } })"),
                  "sprites.x.source[3]:");
    CHECK_INVALID(sheetWith(R"("sprites": { "x": { "page": "a" } })"), "sprites.x.source: missing required property");
    CHECK_INVALID(sheetWith(R"("sprites": { "bad-name": { "page": "a", "source": [0, 0, 1, 1] } })"),
                  "sprites.bad-name: invalid sprite name 'bad-name'");
}

SCHUIMM_TEST(SpriteSheet_RejectsBadPivots)
{
    CHECK_INVALID(sheetWith(R"("sprites": { "x": { "page": "a", "source": [0, 0, 1, 1], "pivot": [0, 2000000] } })"),
                  "sprites.x.pivot[1]:");
    CHECK_INVALID(sheetWith(R"("sprites": { "x": { "page": "a", "source": [0, 0, 1, 1], "pivot": [0] } })"),
                  "sprites.x.pivot:");
    CHECK_INVALID(gridWith(R"("origin": [0, 0], "cell_size": [8, 8], "columns": 1, "rows": 1, "pivot": ["x", 0],
                              "names": ["x"])"),
                  "grids[0].pivot[0]:");
}

SCHUIMM_TEST(SpriteSheet_RejectsBadGrids)
{
    CHECK_INVALID(gridWith(R"("origin": [0, 0], "cell_size": [0, 8], "columns": 1, "rows": 1, "names": ["x"])"),
                  "grids[0].cell_size[0]: must be an integer from 1 to 16384");
    CHECK_INVALID(gridWith(R"("origin": [0, 0], "cell_size": [8, 8], "columns": 0, "rows": 1, "names": [])"),
                  "grids[0].columns: must be an integer from 1 to 16384");
    CHECK_INVALID(gridWith(R"("origin": [-1, 0], "cell_size": [8, 8], "columns": 1, "rows": 1, "names": ["x"])"),
                  "grids[0].origin[0]: must be an integer from 0 to 16384");
    CHECK_INVALID(gridWith(R"("origin": [0, 0], "cell_size": [8, 8], "columns": 1, "rows": 1, "spacing": [0, -2],
                              "names": ["x"])"),
                  "grids[0].spacing[1]: must be an integer from 0 to 16384");
    CHECK_INVALID(gridWith(R"("origin": [0, 0], "cell_size": [8, 8], "columns": 1, "rows": 1, "names": ["x"],
                              "colums": 2)"),
                  "grids[0].colums: unknown property");
    CHECK_INVALID(gridWith(R"("origin": [0, 0], "cell_size": [8, 8], "columns": 1, "rows": 1)"),
                  "grids[0].names: missing required property");
    // The names must match the cells exactly.
    CHECK_INVALID(gridWith(R"("origin": [0, 0], "cell_size": [8, 8], "columns": 3, "rows": 2, "names": ["a", "b", "c", "d", "e"])"),
                  "grids[0].names: expected 6 names (3 columns x 2 rows; null for an unused cell), found 5");
    CHECK_INVALID(gridWith(R"("origin": [0, 0], "cell_size": [8, 8], "columns": 1, "rows": 1, "names": [7])"),
                  "grids[0].names[0]: expected a string");
    // Cells must lie inside the page (256 x 128): the last column, then the last row with spacing.
    CHECK_INVALID(gridWith(R"("origin": [1, 0], "cell_size": [64, 64], "columns": 4, "rows": 1, "names": ["a", "b", "c", "d"])"),
                  "grids[0]: the grid's cells reach [257, 64], outside page 'a' (256x128)");
    CHECK_INVALID(gridWith(R"("origin": [0, 0], "cell_size": [64, 64], "columns": 1, "rows": 2, "spacing": [0, 1],
                              "names": ["a", "b"])"),
                  "the grid's cells reach [64, 129]");
    CHECK_INVALID(sheetWith(R"("grids": {})"), "grids: expected an array");
}

SCHUIMM_TEST(SpriteSheet_RejectsOverflowAndExcessiveCounts)
{
    // Grid extents that would overflow 32-bit arithmetic are rejected, not wrapped.
    CHECK_INVALID(gridWith(R"("origin": [16384, 16384], "cell_size": [16384, 16384], "columns": 16384, "rows": 1,
                              "spacing": [16384, 16384], "names": [])"),
                  "the grid's cells reach [");
    // Too many cells, checked before the names are read.
    CHECK_INVALID(gridWith(R"("origin": [0, 0], "cell_size": [1, 1], "columns": 16384, "rows": 16384, "names": [])"),
                  "grids[0]: a grid has at most 16384 cells, found 16384 x 16384");
    CHECK_INVALID(gridWith(R"("origin": [0, 0], "cell_size": [1, 1], "columns": 99999999999, "rows": 1, "names": [])"),
                  "grids[0].columns: must be an integer from 1 to 16384");
    // Too many grids.
    std::string grids;
    for (std::size_t i = 0; i <= maxSpriteSheetGrids; ++i) {
        grids += concat(i == 0 ? "" : ", ", R"({ "page": "a", "origin": [0, 0], "cell_size": [1, 1], "columns": 1, "rows": 1, "names": [null] })");
    }
    CHECK_INVALID(sheetWith(concat(R"("grids": [ )", grids, " ]")), "grids: a spritesheet has at most 256 grids, found 257");
    // Too many sprites in all: two full grids of 128 x 128 one-pixel cells on the 256 x 128 page.
    const auto names = [](char prefix) {
        std::string list;
        for (int i = 0; i < 128 * 128; ++i) list += concat(i == 0 ? "\"" : ", \"", prefix, i, "\"");
        return list;
    };
    CHECK_INVALID(sheetWith(concat(R"("grids": [
        { "page": "a", "origin": [0, 0], "cell_size": [1, 1], "columns": 128, "rows": 128, "names": [ )", names('p'), R"( ] },
        { "page": "a", "origin": [128, 0], "cell_size": [1, 1], "columns": 128, "rows": 128, "names": [ )", names('q'), " ] } ]")),
                  "grids[1].names[0]: a spritesheet has at most 16384 sprites");
}

SCHUIMM_TEST(SpriteSheet_RejectsBadDocuments)
{
    CHECK_INVALID(R"({ "version": 2, "pages": { "a": "Images/small.png" } })",
                  "version: unsupported spritesheet version 2 (this engine reads version 1)");
    CHECK_INVALID(R"({ "pages": { "a": "Images/small.png" } })", "version: missing required property");
    CHECK_INVALID(sheetWith(R"("sprite": {})"), "Hero.sprites.json: sprite: unknown property");
    CHECK_INVALID(sheetWith(R"("sprites": { "x": { "page": "a", "page": "b", "source": [0, 0, 1, 1] } })"),
                  "duplicate property 'page'");
    CHECK_INVALID(sheetWith(R"("sprites": { "x": { "page": "a", "source": [0, 0, 1, 1], "hold": 2 } })"),
                  "sprites.x.hold: unknown property");
    CHECK_INVALID(sheetWith(R"("sprites": {})"), "a spritesheet needs at least one sprite");
    CHECK_INVALID(gridWith(R"("origin": [0, 0], "cell_size": [8, 8], "columns": 1, "rows": 1, "names": [null])"),
                  "a spritesheet needs at least one sprite");
    CHECK_INVALID("[1, 2]", "a spritesheet must be a JSON object");
    CHECK_INVALID("{ \"version\": 1, ", "invalid JSON at line 1");
}

// --- Loading through the caches ---

SCHUIMM_TEST(SpriteSheet_LoadsFromAssetsAndSharesPageImages)
{
    const std::string root = test::makeScratchDirectory("spritesheet");
    const auto png = test::testAssetLocator().readBytes(test::assetPath("Images/rgba_4x2.png"));
    REQUIRE(png.has_value());
    REQUIRE(fs::createDirectories(path::join(root, "Sheets")).has_value());
    REQUIRE(fs::writeFile(path::join(root, "Sheets/page.png"), *png).has_value());
    // Two sheets sharing one page image, one of them naming it twice.
    REQUIRE(fs::writeFile(path::join(root, "Sheets/one.sprites.json"), bytesOf(R"({ "version": 1,
        "pages": { "p": "Sheets/page.png", "q": "Sheets/page.png" },
        "grids": [ { "page": "p", "origin": [0, 0], "cell_size": [2, 2], "columns": 2, "rows": 1, "names": ["l", "r"] } ],
        "sprites": { "dot": { "page": "q", "source": [3, 1, 1, 1], "pivot": [0.5, 1] } } })"))
                .has_value());
    REQUIRE(fs::writeFile(path::join(root, "Sheets/two.sprites.json"), bytesOf(R"({ "version": 1,
        "pages": { "main": "Sheets/page.png" }, "sprites": { "all": { "page": "main", "source": [0, 0, 4, 2] } } })"))
                .has_value());
    REQUIRE(fs::writeFile(path::join(root, "Sheets/bad.sprites.json"), bytesOf(R"({ "version": 1,
        "pages": { "main": "Sheets/page.png" }, "sprites": { "all": { "page": "main", "source": [0, 0, 5, 2] } } })"))
                .has_value());

    const AssetLocator locator = AssetLocator::create(root).value();
    ResourceCache<ImageInfo> images(locator, loadImageInfo);
    ResourceCache<SpriteSheet> sheets(locator, [&images](const AssetLocator& l, const AssetPath& p) {
        return loadSpriteSheet(l, p, images);
    });
    const auto one = sheets.load(ResourceId<SpriteSheet>(test::assetPath("Sheets/one.sprites.json")));
    REQUIRE(one.has_value());
    CHECK((*one)->find("r")->sprite.source == (RectI{2, 0, 2, 2}));
    CHECK((*one)->find("dot")->sprite.pivot == (Vec2{0.5f, 1}));
    const auto two = sheets.load(ResourceId<SpriteSheet>(test::assetPath("Sheets/two.sprites.json")));
    REQUIRE(two.has_value());
    // One image header for both sheets and all three pages.
    CHECK_EQ(images.size(), std::size_t{1});
    // A second request is served from the cache.
    const auto again = sheets.load(ResourceId<SpriteSheet>(test::assetPath("Sheets/one.sprites.json")));
    REQUIRE(again.has_value());
    CHECK(again->get() == one->get());

    const auto bad = sheets.load(ResourceId<SpriteSheet>(test::assetPath("Sheets/bad.sprites.json")));
    REQUIRE(!bad.has_value());
    CHECK(contains(bad.error().message,
                   "Sheets/bad.sprites.json: sprites.all.source: rectangle [0, 0, 5, 2] is not inside page 'main' (4x2)"));
    CHECK_EQ(sheets.size(), std::size_t{2});
}

// Text block layout (Core/Text/TextBlock.h) with fake metrics, the glyph metrics cache and the
// outlined drawing of a laid-out block with a real font on a fake renderer. Headless.

#include "Core/Text/ColorCode.h"
#include "Core/Text/TextBlock.h"
#include "FakeRenderer.h"
#include "GraphicsResources/GlyphMetricsCache.h"
#include "GraphicsResources/TextDrawing.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "TestFramework.h"

#include <algorithm>
#include <string>

using namespace schuimm;
using namespace schuimm::test;

namespace {

// Glyph index = code point. Every glyph advances 10, a space 5, 'W' 20; "AV" kerns by -3.
// Ascender 8, line height 12.
class FakeMetrics final : public GlyphMetrics {
public:
    std::uint32_t glyphIndex(char32_t codepoint) override { return static_cast<std::uint32_t>(codepoint); }
    float advance(std::uint32_t glyph) override
    {
        ++advances;
        return glyph == U' ' ? 5.0f : glyph == U'W' ? 20.0f : 10.0f;
    }
    float kerning(std::uint32_t left, std::uint32_t right) override { return left == U'A' && right == U'V' ? -3.0f : 0.0f; }
    float ascender() const override { return 8.0f; }
    float lineHeight() const override { return 12.0f; }
    int advances = 0;
};

TextBlock layout(std::string_view text, TextBlockSettings settings = {})
{
    FakeMetrics metrics;
    return layoutTextBlock(metrics, text, settings);
}

// The text of each line, from the glyphs' baselines.
std::vector<std::string> lines(const TextBlock& block)
{
    std::vector<std::string> out;
    float baseline = -1.0f;
    for (const TextBlockGlyph& glyph : block.glyphs) {
        if (glyph.pen.y != baseline) {
            out.emplace_back();
            baseline = glyph.pen.y;
        }
        out.back() += static_cast<char>(glyph.glyph);
    }
    return out;
}

std::shared_ptr<const FontFace> notoSans()
{
    const std::string path = path::join(SCHUIMM_DEMO_ASSET_DIR, "Fonts/NotoSans-Regular.ttf");
    auto bytes = fs::readFile(path);
    REQUIRE(bytes.has_value());
    auto face = FontFace::load(std::move(*bytes), "NotoSans");
    REQUIRE(face.has_value());
    return std::make_shared<const FontFace>(std::move(*face));
}

} // namespace

SCHUIMM_TEST(TextBlock_EmptyTextHasNoSizeAndNoLines)
{
    const TextBlock block = layout("");
    CHECK(block.glyphs.empty());
    CHECK(block.size == (Vec2{0, 0}));
    CHECK_EQ(block.lineCount, std::size_t{0});
    // Even with an outline: nothing to pad.
    CHECK(layout("", {.outlineWidth = 2}).size == (Vec2{0, 0}));
}

SCHUIMM_TEST(TextBlock_LineBreaksKerningAndSize)
{
    const TextBlock block = layout("AV\nW\r\nab");
    CHECK(lines(block) == std::vector<std::string>({"AV", "W", "ab"}));
    CHECK_EQ(block.lineCount, std::size_t{3});
    CHECK(block.size == (Vec2{20, 36})); // Widest line 20 ("AV" 10 + 10 - 3 = 17, "W" 20, "ab" 20); 3 x 12.
    CHECK(block.glyphs[0].pen == (Vec2{0, 8}));
    CHECK(block.glyphs[1].pen == (Vec2{7, 8})); // Kerned.
    CHECK(block.glyphs[2].pen == (Vec2{0, 20}));
    // An empty line between two lines counts.
    CHECK(layout("a\n\nb").size == (Vec2{10, 36}));
}

SCHUIMM_TEST(TextBlock_WrapsAtSpacesAndDropsSpacesAtTheBreak)
{
    // Words of 20 at a width of 45: "ab cd" is 45 wide, "ab cd ef" 70.
    const TextBlock block = layout("ab cd ef gh", {.maxWidth = 45});
    CHECK(lines(block) == std::vector<std::string>({"ab cd", "ef gh"}));
    CHECK(block.size == (Vec2{45, 24}));
    // A line never ends or starts with the space it was broken at.
    const TextBlock spaced = layout("ab    cd", {.maxWidth = 30});
    CHECK(lines(spaced) == std::vector<std::string>({"ab", "cd"}));
    CHECK(spaced.size.x == 20.0f);
    // Spaces the author put at the start of a paragraph stay.
    CHECK(layout("  ab").glyphs[2].pen.x == 10.0f);
    // Without a maximum width nothing wraps.
    CHECK_EQ(layout("ab cd ef gh").lineCount, std::size_t{1});
}

SCHUIMM_TEST(TextBlock_LongWordsBreakBetweenCodePointsAndAlwaysProgress)
{
    const TextBlock block = layout("abcdefg", {.maxWidth = 30});
    CHECK(lines(block) == std::vector<std::string>({"abc", "def", "g"}));
    // Narrower than one glyph: one code point per line, and the layout still ends.
    const TextBlock narrow = layout("abcd", {.maxWidth = 1});
    CHECK(lines(narrow) == std::vector<std::string>({"a", "b", "c", "d"}));
    // A long word after a short one starts on its own line.
    const TextBlock mixed = layout("hi abcdefgh", {.maxWidth = 40});
    CHECK(lines(mixed) == std::vector<std::string>({"hi", "abcd", "efgh"}));
    // A very long text stays linear: one advance per code point.
    FakeMetrics metrics;
    const std::string text(5000, 'x');
    const TextBlock big = layoutTextBlock(metrics, text, {.maxWidth = 95});
    CHECK_EQ(big.lineCount, std::size_t{556});
    CHECK_EQ(big.glyphs.size(), std::size_t{5000});
}

SCHUIMM_TEST(TextBlock_Utf8CodePointsAreGlyphsNotBytes)
{
    // "é" is two bytes, "€" three, "😀" four: four code points, four glyphs.
    const TextBlock block = layout("e\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80");
    REQUIRE(block.glyphs.size() == 4);
    CHECK_EQ(block.glyphs[1].glyph, std::uint32_t{0xE9});
    CHECK_EQ(block.glyphs[2].glyph, std::uint32_t{0x20AC});
    CHECK_EQ(block.glyphs[3].glyph, std::uint32_t{0x1F600});
    CHECK(block.size.x == 40.0f);
    // Ill-formed bytes become one replacement character each, never a crash.
    const TextBlock broken = layout("a\xFF\xC3");
    REQUIRE(broken.glyphs.size() == 3);
    CHECK_EQ(broken.glyphs[1].glyph, std::uint32_t{0xFFFD});
}

SCHUIMM_TEST(TextBlock_AlignmentOutlineAndLineSpacing)
{
    const TextBlock centered = layout("ab\nW\nabcd", {.alignment = HorizontalAlignment::Center});
    CHECK(centered.size.x == 40.0f);
    CHECK(centered.glyphs[0].pen.x == 10.0f); // (40 - 20) / 2.
    CHECK(centered.glyphs[2].pen.x == 10.0f);
    const TextBlock right = layout("ab\nabcd", {.alignment = HorizontalAlignment::Right});
    CHECK(right.glyphs[0].pen.x == 20.0f);
    // The outline pads every side; the glyphs move in by its width.
    const TextBlock outlined = layout("ab\ncd", {.lineSpacing = 4, .outlineWidth = 2});
    CHECK(outlined.size == (Vec2{24, 32})); // 20 + 4; 12 + 4 + 12 + 4.
    CHECK(outlined.glyphs[0].pen == (Vec2{2, 10}));
    CHECK(outlined.glyphs[2].pen == (Vec2{2, 26})); // The second line advances 12 + 4.
    // The maximum width includes the outline.
    CHECK(lines(layout("ab cd", {.maxWidth = 48, .outlineWidth = 2})) == std::vector<std::string>({"ab", "cd"}));
    CHECK(lines(layout("ab cd", {.maxWidth = 48})) == std::vector<std::string>({"ab cd"}));
    // Anchors.
    CHECK(alignBlock({100, 50}, {40, 20}, HorizontalAlignment::Left, VerticalAlignment::Top) == (Vec2{100, 50}));
    CHECK(alignBlock({100, 50}, {40, 20}, HorizontalAlignment::Center, VerticalAlignment::Middle) == (Vec2{80, 40}));
    CHECK(alignBlock({100, 50}, {40, 20}, HorizontalAlignment::Right, VerticalAlignment::Bottom) == (Vec2{60, 30}));
}

SCHUIMM_TEST(TextBlock_ColorCodes)
{
    CHECK_EQ(parseColorCode("#FFFFFF").value_or(0), std::uint32_t{0xFFFFFFFF});
    CHECK_EQ(parseColorCode("#ff8000").value_or(0), std::uint32_t{0xFF8000FF});
    CHECK_EQ(parseColorCode("#11223380").value_or(0), std::uint32_t{0x11223380});
    CHECK(!parseColorCode("FFFFFF"));
    CHECK(!parseColorCode("#FFF"));
    CHECK(!parseColorCode("#GG0000"));
    CHECK(!parseColorCode("#FFFFFF0"));
    CHECK_EQ(formatColorCode(0xFF8000FF), std::string("#FF8000"));
    CHECK_EQ(formatColorCode(0x11223380), std::string("#11223380"));
}

SCHUIMM_TEST(TextBlock_MetricsCacheMatchesTheFontFace)
{
    const auto face = notoSans();
    auto cache = GlyphMetricsCache::create(face, 20);
    REQUIRE(cache.has_value());
    GlyphMetricsCache& metrics = **cache;
    const std::uint32_t a = metrics.glyphIndex(U'A');
    CHECK(a != 0);
    auto bitmap = face->rasterize(a, 20);
    REQUIRE(bitmap.has_value());
    CHECK(metrics.advance(a) == bitmap->advance); // Layout advances like drawing.
    CHECK(metrics.lineHeight() == face->metrics(20)->lineHeight);
    // A code point the font lacks maps to '?', for layout and drawing alike.
    CHECK_EQ(metrics.glyphIndex(U'\U0001F600'), face->glyphIndex(U'?'));
    CHECK(!GlyphMetricsCache::create(face, 0).has_value());
    CHECK(!GlyphMetricsCache::create(nullptr, 12).has_value());
}

SCHUIMM_TEST(TextBlock_OutlinesAreGrownGlyphsFromTheContours)
{
    const auto face = notoSans();
    const std::uint32_t o = face->glyphIndex(U'o');
    auto fill = face->rasterize(o, 24);
    auto outline = face->rasterizeOutline(o, 24, 2);
    REQUIRE(fill.has_value());
    REQUIRE(outline.has_value());
    // About two pixels larger on every side, and placed so it surrounds the fill.
    CHECK(outline->width >= fill->width + 3);
    CHECK(outline->height >= fill->height + 3);
    CHECK(outline->bearingX <= fill->bearingX - 1);
    CHECK(outline->bearingY >= fill->bearingY + 1);
    CHECK(outline->advance == fill->advance);
    // The hole of the 'o' gets smaller: its centre stays empty in the fill, the outline still
    // leaves a hole at size 24 with a width of 2.
    const auto at = [](const GlyphBitmap& glyph, int x, int y) { return glyph.coverage[static_cast<std::size_t>(y * glyph.width + x)]; };
    CHECK_EQ(at(*fill, fill->width / 2, fill->height / 2), std::uint8_t{0});
    CHECK_EQ(at(*outline, outline->width / 2, outline->height / 2), std::uint8_t{0});
    // A space has nothing to outline.
    auto space = face->rasterizeOutline(face->glyphIndex(U' '), 24, 2);
    REQUIRE(space.has_value());
    CHECK(space->isEmpty());
    CHECK(!face->rasterizeOutline(o, 24, 0).has_value());
    CHECK(!face->rasterizeOutline(o, 24, FontFace::maxOutlineWidth + 1).has_value());
}

SCHUIMM_TEST(TextBlock_DrawingPutsEveryOutlineUnderTheFill)
{
    FakeRenderer renderer;
    const auto face = notoSans();
    auto font = Font::create(renderer, face, {.pixelSize = 20, .preloadLatin1 = false});
    REQUIRE(font.has_value());
    auto metrics = GlyphMetricsCache::create(face, 20);
    REQUIRE(metrics.has_value());
    const TextBlock block = layoutTextBlock(**metrics, "Hi you", {.outlineWidth = 2});
    REQUIRE(block.glyphs.size() == 6);
    const Color fill{1.0f, 1.0f, 0.5f, 1.0f};
    const Color outline{0.0f, 0.0f, 0.0f, 1.0f};
    drawTextBlock(renderer, **font, block, {10.4f, 20.6f}, {fill, outline, 2, 3});
    // Five visible glyphs (the space has no image), outlines first.
    REQUIRE(renderer.sprites.size() == 10);
    for (std::size_t i = 0; i < 5; ++i) {
        CHECK(renderer.sprites[i].tint == outline);
        CHECK(renderer.sprites[i + 5].tint == fill);
        CHECK_EQ(renderer.sprites[i].layer, 3);
        // Each outline surrounds its glyph, both on whole pixels.
        const RectF o = renderer.sprites[i].destination;
        const RectF f = renderer.sprites[i + 5].destination;
        CHECK(o.x < f.x);
        CHECK(o.y < f.y);
        CHECK(o.x + o.width > f.x + f.width);
        CHECK(std::floor(f.x) == f.x);
        CHECK(std::floor(f.y) == f.y);
    }
    // Images are cached: drawing again in another colour rasterises nothing new.
    const auto& page = static_cast<const FakeTexture&>((*font)->page(0));
    const int updates = page.updates;
    drawTextBlock(renderer, **font, block, {0, 0}, {Color::white(), Color::white(), 2, 0});
    CHECK_EQ(page.updates, updates);
    // The atlas holds premultiplied white: red, green and blue equal alpha.
    const auto& pixels = page.pixels;
    bool covered = false;
    for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
        CHECK(pixels[i] == pixels[i + 3]);
        covered = covered || pixels[i + 3] == 255;
        if (pixels[i] != pixels[i + 3]) break;
    }
    CHECK(covered);
    // Without an outline only the fill is drawn.
    renderer.sprites.clear();
    drawTextBlock(renderer, **font, layoutTextBlock(**metrics, "Hi", {}), {0, 0}, {fill, outline, 0, 0});
    CHECK_EQ(renderer.sprites.size(), std::size_t{2});
}

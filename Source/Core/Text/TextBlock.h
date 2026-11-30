#pragma once

// Text block layout: lines, word wrapping and alignment of a UTF-8 string in one font at one
// size, from glyph metrics only (no rasterisation, no textures, no GPU). Measuring and drawing
// use the same result, so a text is drawn exactly where it was measured and picked
// (Documentation/Architecture/Text.md).
//
// The model:
//   * '\n' starts a new line; '\r' is ignored. A tab counts as a space.
//   * With a maximum width, lines wrap at spaces. A word wider than a whole line is broken
//     between code points, at least one code point per line, so layout always ends.
//   * Spaces at the end of a wrapped line do not count towards its width.
//   * Every line advances by the font's line height plus the line spacing (whole pixels).
//   * The block is padded by the outline width on every side; its size includes the padding.
//   * Each line is aligned within the block (left, centre or right).
// No shaping, ligatures, bidirectional text or Unicode line breaking rules: one code point is
// one glyph, and only spaces are break opportunities.

#include "Core/Common/Geometry.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace schuimm {

enum class HorizontalAlignment : std::uint8_t { Left, Center, Right };
enum class VerticalAlignment : std::uint8_t { Top, Middle, Bottom };

// The metrics of one font at one size (GraphicsResources/GlyphMetricsCache implements it from a
// FontFace; tests use fakes). Glyph indices are the font's own.
class GlyphMetrics {
public:
    virtual ~GlyphMetrics() = default;
    // The glyph drawn for a code point (a replacement for code points the font lacks).
    [[nodiscard]] virtual std::uint32_t glyphIndex(char32_t codepoint) = 0;
    [[nodiscard]] virtual float advance(std::uint32_t glyph) = 0;
    [[nodiscard]] virtual float kerning(std::uint32_t left, std::uint32_t right) = 0;
    [[nodiscard]] virtual float ascender() const = 0;   // Top of a line to its baseline.
    [[nodiscard]] virtual float lineHeight() const = 0; // Baseline to baseline.
};

struct TextBlockSettings {
    float maxWidth = 0.0f;     // Of the whole block, outline included; 0 = no wrapping.
    float lineSpacing = 0.0f;  // Extra pixels between lines (>= 0).
    HorizontalAlignment alignment = HorizontalAlignment::Left; // Of the lines within the block.
    int outlineWidth = 0;      // Padding on every side, for the outline (>= 0).
};

struct TextBlockGlyph {
    std::uint32_t glyph = 0;
    Vec2 pen; // The glyph's pen position on its baseline, relative to the block's top-left corner.
};

struct TextBlock {
    std::vector<TextBlockGlyph> glyphs; // Spaces included (they may have no image).
    Vec2 size;                          // Outline padding included; {0, 0} for empty text.
    std::size_t lineCount = 0;
};

[[nodiscard]] TextBlock layoutTextBlock(GlyphMetrics& metrics, std::string_view text, const TextBlockSettings& settings);

// The top-left corner of a block of `size` whose anchor is `anchor`: the horizontal alignment
// says which of its left edge, centre or right edge, the vertical one which of its top, middle or
// bottom is at the anchor.
[[nodiscard]] Vec2 alignBlock(Vec2 anchor, Vec2 size, HorizontalAlignment horizontal, VerticalAlignment vertical) noexcept;

} // namespace schuimm

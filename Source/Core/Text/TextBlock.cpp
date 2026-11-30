#include "Core/Text/TextBlock.h"

#include "Core/Text/Utf8.h"

#include <algorithm>
#include <cmath>

namespace schuimm {

namespace {

struct Glyph {
    std::uint32_t index = 0;
    float advance = 0.0f;
    bool space = false;
};

// One line being built: its glyphs with their x positions (relative to the line start).
struct Line {
    std::vector<TextBlockGlyph> glyphs;
    float width = 0.0f;    // Up to the end of the last non-space glyph.
    float pen = 0.0f;      // Where the next glyph goes (after trailing spaces).
    std::size_t visible = 0; // Glyphs up to and including the last non-space one.
    bool hasPrevious = false;
    std::uint32_t previous = 0;
};

class Builder {
public:
    Builder(GlyphMetrics& metrics, const TextBlockSettings& settings)
        : metrics_(metrics)
        , limit_(settings.maxWidth > 0.0f ? std::max(settings.maxWidth - 2.0f * static_cast<float>(settings.outlineWidth), 0.0f)
                                          : 0.0f)
        , wraps_(settings.maxWidth > 0.0f)
    {
    }

    void paragraph(const std::vector<Glyph>& glyphs)
    {
        std::size_t i = 0;
        while (i < glyphs.size()) {
            if (glyphs[i].space) {
                // Spaces stay on the line; at the start of a wrapped line they are dropped.
                if (!(wrapped_ && line_.glyphs.empty())) append(glyphs[i], false);
                ++i;
                continue;
            }
            std::size_t end = i;
            while (end < glyphs.size() && !glyphs[end].space) ++end;
            word(glyphs, i, end);
            i = end;
        }
        finishLine(false);
    }

    [[nodiscard]] std::vector<Line>& lines() noexcept { return lines_; }

private:
    [[nodiscard]] float kern(std::uint32_t next) const
    {
        return line_.hasPrevious ? metrics_.kerning(line_.previous, next) : 0.0f;
    }

    void append(const Glyph& glyph, bool visible)
    {
        line_.pen += kern(glyph.index);
        line_.glyphs.push_back({glyph.index, {line_.pen, 0.0f}});
        line_.pen += glyph.advance;
        if (visible) {
            line_.width = line_.pen;
            line_.visible = line_.glyphs.size();
        }
        line_.hasPrevious = true;
        line_.previous = glyph.index;
    }

    // The width the line would have with glyphs [begin, end) appended.
    [[nodiscard]] float widthWith(const std::vector<Glyph>& glyphs, std::size_t begin, std::size_t end) const
    {
        float pen = line_.pen;
        bool hasPrevious = line_.hasPrevious;
        std::uint32_t previous = line_.previous;
        for (std::size_t i = begin; i < end; ++i) {
            if (hasPrevious) pen += metrics_.kerning(previous, glyphs[i].index);
            pen += glyphs[i].advance;
            hasPrevious = true;
            previous = glyphs[i].index;
        }
        return pen;
    }

    void word(const std::vector<Glyph>& glyphs, std::size_t begin, std::size_t end)
    {
        if (!wraps_ || widthWith(glyphs, begin, end) <= limit_) {
            for (std::size_t i = begin; i < end; ++i) append(glyphs[i], true);
            return;
        }
        if (!line_.glyphs.empty()) finishLine(true);
        // On an empty line: the whole word if it fits, otherwise as many code points as fit, at
        // least one, then the rest on the following lines.
        std::size_t i = begin;
        while (i < end) {
            if (widthWith(glyphs, i, end) <= limit_) {
                for (; i < end; ++i) append(glyphs[i], true);
                return;
            }
            std::size_t fit = i + 1;
            while (fit < end && widthWith(glyphs, i, fit + 1) <= limit_) ++fit;
            for (; i < fit; ++i) append(glyphs[i], true);
            if (i < end) finishLine(true);
        }
    }

    void finishLine(bool wrapped)
    {
        // Spaces after the last visible glyph are not part of the line.
        line_.glyphs.resize(line_.visible);
        lines_.push_back(std::move(line_));
        line_ = {};
        wrapped_ = wrapped;
    }

    GlyphMetrics& metrics_;
    float limit_;
    bool wraps_;
    bool wrapped_ = false;
    Line line_;
    std::vector<Line> lines_;
};

} // namespace

TextBlock layoutTextBlock(GlyphMetrics& metrics, std::string_view text, const TextBlockSettings& settings)
{
    TextBlock block;
    if (text.empty()) return block;
    const auto spaceIndex = metrics.glyphIndex(U' ');
    const float spaceAdvance = metrics.advance(spaceIndex);
    Builder builder(metrics, settings);
    std::vector<Glyph> paragraph;
    std::string_view rest = text;
    char32_t codepoint = 0;
    while (utf8::decodeNext(rest, codepoint)) {
        if (codepoint == U'\r') continue;
        if (codepoint == U'\n') {
            builder.paragraph(paragraph);
            paragraph.clear();
            continue;
        }
        if (codepoint == U' ' || codepoint == U'\t') {
            paragraph.push_back({spaceIndex, spaceAdvance, true});
            continue;
        }
        const std::uint32_t index = metrics.glyphIndex(codepoint);
        paragraph.push_back({index, metrics.advance(index), false});
    }
    builder.paragraph(paragraph);

    const auto& lines = builder.lines();
    const float outline = static_cast<float>(std::max(settings.outlineWidth, 0));
    const float advance = std::round(metrics.lineHeight() + std::max(settings.lineSpacing, 0.0f));
    float contentWidth = 0.0f;
    for (const Line& line : lines) contentWidth = std::max(contentWidth, line.width);
    const float ascender = std::round(metrics.ascender());
    for (std::size_t l = 0; l < lines.size(); ++l) {
        const Line& line = lines[l];
        float x = outline;
        if (settings.alignment == HorizontalAlignment::Center) x += (contentWidth - line.width) * 0.5f;
        if (settings.alignment == HorizontalAlignment::Right) x += contentWidth - line.width;
        const float baseline = outline + ascender + static_cast<float>(l) * advance;
        for (const TextBlockGlyph& glyph : line.glyphs) block.glyphs.push_back({glyph.glyph, {x + glyph.pen.x, baseline}});
    }
    block.lineCount = lines.size();
    const float height = std::round(metrics.lineHeight()) * static_cast<float>(lines.size()) +
                         (advance - std::round(metrics.lineHeight())) * static_cast<float>(lines.size() - 1);
    block.size = {contentWidth + 2.0f * outline, height + 2.0f * outline};
    return block;
}

Vec2 alignBlock(Vec2 anchor, Vec2 size, HorizontalAlignment horizontal, VerticalAlignment vertical) noexcept
{
    Vec2 topLeft = anchor;
    if (horizontal == HorizontalAlignment::Center) topLeft.x -= size.x * 0.5f;
    if (horizontal == HorizontalAlignment::Right) topLeft.x -= size.x;
    if (vertical == VerticalAlignment::Middle) topLeft.y -= size.y * 0.5f;
    if (vertical == VerticalAlignment::Bottom) topLeft.y -= size.y;
    return topLeft;
}

} // namespace schuimm

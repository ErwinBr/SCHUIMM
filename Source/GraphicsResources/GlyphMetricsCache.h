#pragma once

#include "Core/Common/Error.h"
#include "Core/Text/TextBlock.h"
#include "Resource/Font/FontFace.h"

#include <cstdint>
#include <map>
#include <memory>
#include <unordered_map>
#include <utility>

namespace schuimm {

// The glyph metrics of a font face at one pixel size, for text layout (Core/Text/TextBlock.h),
// cached per glyph and per kerning pair. CPU only: it needs no renderer, so headless sessions
// measure text exactly like a session that draws it (Font draws the glyphs at the positions the
// layout computed).
//
// A code point the face does not cover maps to '?' (or .notdef if the face has no '?'), so
// layout and drawing agree on the replacement. Not thread-safe (FontFace).
class GlyphMetricsCache final : public GlyphMetrics {
public:
    [[nodiscard]] static Result<std::unique_ptr<GlyphMetricsCache>> create(std::shared_ptr<const FontFace> face, int pixelSize);

    [[nodiscard]] std::uint32_t glyphIndex(char32_t codepoint) override;
    [[nodiscard]] float advance(std::uint32_t glyph) override;
    [[nodiscard]] float kerning(std::uint32_t left, std::uint32_t right) override;
    [[nodiscard]] float ascender() const override { return metrics_.ascender; }
    [[nodiscard]] float lineHeight() const override { return metrics_.lineHeight; }

    [[nodiscard]] int pixelSize() const noexcept { return pixelSize_; }
    [[nodiscard]] const std::shared_ptr<const FontFace>& face() const noexcept { return face_; }

private:
    GlyphMetricsCache(std::shared_ptr<const FontFace> face, int pixelSize, FontMetrics metrics);

    std::shared_ptr<const FontFace> face_;
    int pixelSize_;
    FontMetrics metrics_;
    std::uint32_t replacement_ = 0;
    std::unordered_map<char32_t, std::uint32_t> indices_;
    std::unordered_map<std::uint32_t, float> advances_;
    std::map<std::pair<std::uint32_t, std::uint32_t>, float> kerning_;
};

} // namespace schuimm

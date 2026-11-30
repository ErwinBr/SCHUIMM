#include "GraphicsResources/GlyphMetricsCache.h"

namespace schuimm {

GlyphMetricsCache::GlyphMetricsCache(std::shared_ptr<const FontFace> face, int pixelSize, FontMetrics metrics)
    : face_(std::move(face))
    , pixelSize_(pixelSize)
    , metrics_(metrics)
{
    replacement_ = face_->glyphIndex(U'?');
}

Result<std::unique_ptr<GlyphMetricsCache>> GlyphMetricsCache::create(std::shared_ptr<const FontFace> face, int pixelSize)
{
    if (!face) return makeError(ErrorCode::InvalidArgument, "a font face is required");
    auto metrics = face->metrics(pixelSize);
    if (!metrics) return std::unexpected(metrics.error());
    return std::unique_ptr<GlyphMetricsCache>(new GlyphMetricsCache(std::move(face), pixelSize, *metrics));
}

std::uint32_t GlyphMetricsCache::glyphIndex(char32_t codepoint)
{
    if (const auto found = indices_.find(codepoint); found != indices_.end()) return found->second;
    std::uint32_t index = face_->glyphIndex(codepoint);
    if (index == 0) index = replacement_;
    indices_.emplace(codepoint, index);
    return index;
}

float GlyphMetricsCache::advance(std::uint32_t glyph)
{
    if (const auto found = advances_.find(glyph); found != advances_.end()) return found->second;
    const float value = face_->advance(glyph, pixelSize_);
    advances_.emplace(glyph, value);
    return value;
}

float GlyphMetricsCache::kerning(std::uint32_t left, std::uint32_t right)
{
    if (!face_->hasKerning()) return 0.0f;
    const auto key = std::make_pair(left, right);
    if (const auto found = kerning_.find(key); found != kerning_.end()) return found->second;
    const float value = face_->kerning(left, right, pixelSize_);
    kerning_.emplace(key, value);
    return value;
}

} // namespace schuimm

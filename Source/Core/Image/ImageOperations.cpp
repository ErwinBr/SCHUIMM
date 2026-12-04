#include "Core/Image/ImageOperations.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace schuimm {

namespace {

struct Span {
    int first = 0;              // First source pixel.
    std::vector<double> weight; // Coverage of source pixels first, first + 1, ...
};

// The source pixels each of `target` pixels covers along one axis of `source` pixels.
std::vector<Span> spans(int source, int target)
{
    std::vector<Span> result(static_cast<std::size_t>(target));
    const double scale = static_cast<double>(source) / static_cast<double>(target);
    for (int i = 0; i < target; ++i) {
        const double begin = i * scale;
        const double end = (i + 1) * scale;
        Span& span = result[static_cast<std::size_t>(i)];
        span.first = std::min(static_cast<int>(std::floor(begin)), source - 1);
        for (int s = span.first; s < source && s < end; ++s) {
            const double covered = std::min(end, s + 1.0) - std::max(begin, static_cast<double>(s));
            if (covered > 0.0) {
                span.weight.push_back(covered);
            } else if (span.weight.empty()) {
                ++span.first; // A pixel touched only at its edge.
            }
        }
        if (span.weight.empty()) span.weight.push_back(1.0);
    }
    return result;
}

std::uint8_t channel(double value) noexcept
{
    return static_cast<std::uint8_t>(std::clamp(std::lround(value), 0L, 255L));
}

} // namespace

void unpremultiply(Image& image) noexcept
{
    for (int y = 0; y < image.height(); ++y) {
        auto row = image.row(y);
        for (std::size_t x = 0; x + 3 < row.size(); x += 4) {
            const unsigned a = row[x + 3];
            if (a == 0) {
                row[x] = row[x + 1] = row[x + 2] = 0;
                continue;
            }
            for (std::size_t c = 0; c < 3; ++c) {
                const unsigned value = (row[x + c] * 255u + a / 2u) / a;
                row[x + c] = static_cast<std::uint8_t>(std::min(value, 255u));
            }
        }
    }
}

Result<Image> resizeImageArea(const Image& source, Extent2D size)
{
    auto created = Image::create(size, PixelFormat::RGBA8);
    if (!created) return std::unexpected(created.error());
    Image target = std::move(*created);
    if (source.isEmpty()) return target;
    const std::vector<Span> columns = spans(source.width(), size.width);
    const std::vector<Span> rows = spans(source.height(), size.height);
    for (int ty = 0; ty < size.height; ++ty) {
        const Span& rowSpan = rows[static_cast<std::size_t>(ty)];
        auto out = target.row(ty);
        for (int tx = 0; tx < size.width; ++tx) {
            const Span& columnSpan = columns[static_cast<std::size_t>(tx)];
            double r = 0.0, g = 0.0, b = 0.0, a = 0.0, total = 0.0;
            for (std::size_t j = 0; j < rowSpan.weight.size(); ++j) {
                const auto in = source.row(rowSpan.first + static_cast<int>(j));
                for (std::size_t i = 0; i < columnSpan.weight.size(); ++i) {
                    const double w = rowSpan.weight[j] * columnSpan.weight[i];
                    const std::size_t at = static_cast<std::size_t>(columnSpan.first + static_cast<int>(i)) * 4;
                    const double alpha = in[at + 3];
                    r += w * in[at] * alpha;
                    g += w * in[at + 1] * alpha;
                    b += w * in[at + 2] * alpha;
                    a += w * alpha;
                    total += w;
                }
            }
            const std::size_t at = static_cast<std::size_t>(tx) * 4;
            if (a <= 0.0) {
                out[at] = out[at + 1] = out[at + 2] = out[at + 3] = 0;
                continue;
            }
            out[at] = channel(r / a);
            out[at + 1] = channel(g / a);
            out[at + 2] = channel(b / a);
            out[at + 3] = channel(a / total);
        }
    }
    return target;
}

} // namespace schuimm

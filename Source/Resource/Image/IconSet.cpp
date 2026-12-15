#include "Resource/Image/IconSet.h"

#include "Core/Common/StringBuilder.h"
#include "Resource/Image/ImageEncoder.h"
#include "Resource/Image/PngDecoder.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

namespace schuimm {

namespace {

void put16le(std::vector<std::byte>& out, std::uint32_t v)
{
    out.push_back(static_cast<std::byte>(v & 0xFFu));
    out.push_back(static_cast<std::byte>((v >> 8) & 0xFFu));
}

void put32le(std::vector<std::byte>& out, std::uint32_t v)
{
    put16le(out, v & 0xFFFFu);
    put16le(out, v >> 16);
}

void put32be(std::vector<std::byte>& out, std::uint32_t v)
{
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<std::byte>((v >> shift) & 0xFFu));
}

void putTag(std::vector<std::byte>& out, const char (&tag)[5])
{
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::byte>(tag[i]));
}

// The source pixels a target pixel covers along one axis, with their overlaps in units of
// 1/target (they add up to `source`).
struct Span {
    int first = 0;
    std::vector<std::uint64_t> weights;
};

std::vector<Span> spans(int source, int target)
{
    std::vector<Span> out(static_cast<std::size_t>(target));
    const auto s = static_cast<std::int64_t>(source);
    const auto t = static_cast<std::int64_t>(target);
    for (std::int64_t x = 0; x < t; ++x) {
        // Target pixel x covers [x*s, (x+1)*s) in units of 1/t; source pixel i covers [i*t, (i+1)*t).
        const std::int64_t begin = x * s;
        const std::int64_t end = (x + 1) * s;
        Span& span = out[static_cast<std::size_t>(x)];
        span.first = static_cast<int>(begin / t);
        for (std::int64_t i = begin / t; i * t < end; ++i) {
            const std::int64_t overlap = std::min(end, (i + 1) * t) - std::max(begin, i * t);
            span.weights.push_back(static_cast<std::uint64_t>(overlap));
        }
    }
    return out;
}

} // namespace

const IconImage* IconSet::find(int size) const noexcept
{
    for (const IconImage& image : images) {
        if (image.size == size) return &image;
    }
    return nullptr;
}

Image downscaleSquare(const Image& image, int size)
{
    const int source = image.size().width;
    Image out = Image::create({size, size}).value();
    if (size == source) {
        std::ranges::copy(image.pixels(), out.pixels().begin());
        return out;
    }
    const std::vector<Span> columns = spans(source, size);
    const std::vector<Span> rows = spans(source, size);
    const auto in = image.pixels();
    const std::size_t inStride = image.rowStride();
    auto pixels = out.pixels();
    const std::size_t outStride = out.rowStride();
    const auto total = static_cast<std::uint64_t>(source) * static_cast<std::uint64_t>(source);
    for (int y = 0; y < size; ++y) {
        const Span& row = rows[static_cast<std::size_t>(y)];
        for (int x = 0; x < size; ++x) {
            const Span& column = columns[static_cast<std::size_t>(x)];
            // Premultiplied sums (colour x alpha) and the alpha sum, weighted by area.
            std::array<std::uint64_t, 3> colour{};
            std::uint64_t alpha = 0;
            for (std::size_t j = 0; j < row.weights.size(); ++j) {
                const std::size_t sy = static_cast<std::size_t>(row.first) + j;
                for (std::size_t i = 0; i < column.weights.size(); ++i) {
                    const std::size_t sx = static_cast<std::size_t>(column.first) + i;
                    const std::uint8_t* p = &in[sy * inStride + sx * 4];
                    const std::uint64_t weight = row.weights[j] * column.weights[i];
                    for (int c = 0; c < 3; ++c) colour[static_cast<std::size_t>(c)] += weight * p[c] * p[3];
                    alpha += weight * p[3];
                }
            }
            std::uint8_t* q = &pixels[static_cast<std::size_t>(y) * outStride + static_cast<std::size_t>(x) * 4];
            // Back to straight alpha, rounded to nearest; a fully transparent pixel is black.
            for (int c = 0; c < 3; ++c) {
                q[c] = alpha == 0 ? 0 : static_cast<std::uint8_t>((colour[static_cast<std::size_t>(c)] + alpha / 2) / alpha);
            }
            q[3] = static_cast<std::uint8_t>((alpha + total / 2) / total); // The weights add up to `total`.
        }
    }
    return out;
}

Result<IconSet> makeIconSet(std::span<const std::byte> png, std::string_view sourceName)
{
    auto image = detail::decodePng(png, sourceName);
    if (!image) return std::unexpected(image.error());
    const Extent2D size = image->size();
    if (size.width != size.height) {
        return makeError(ErrorCode::InvalidData,
                         concat(sourceName, ": an icon is square, found ", size.width, " x ", size.height, " pixels"));
    }
    if (size.width < minIconSourceSize) {
        return makeError(ErrorCode::InvalidData, concat(sourceName, ": an icon is at least ", minIconSourceSize, " x ",
                                                        minIconSourceSize, " pixels, found ", size.width, " x ", size.height));
    }
    IconSet set;
    for (const int target : iconSizes) {
        if (target > size.width) break;
        auto encoded = encodePng(downscaleSquare(*image, target));
        if (!encoded) return std::unexpected(encoded.error());
        set.images.push_back({target, std::move(*encoded)});
    }
    return set;
}

std::vector<std::byte> encodeIco(const IconSet& icons)
{
    std::vector<const IconImage*> entries;
    for (const IconImage& image : icons.images) {
        if (image.size <= 256) entries.push_back(&image);
    }
    std::vector<std::byte> out;
    put16le(out, 0); // Reserved.
    put16le(out, 1); // An icon.
    put16le(out, static_cast<std::uint32_t>(entries.size()));
    auto offset = static_cast<std::uint32_t>(6 + 16 * entries.size());
    for (const IconImage* image : entries) {
        const auto side = static_cast<std::uint8_t>(image->size == 256 ? 0 : image->size); // 0 means 256.
        out.push_back(static_cast<std::byte>(side));
        out.push_back(static_cast<std::byte>(side));
        out.push_back(std::byte{0}); // No palette.
        out.push_back(std::byte{0}); // Reserved.
        put16le(out, 1);             // Colour planes.
        put16le(out, 32);            // Bits per pixel.
        put32le(out, static_cast<std::uint32_t>(image->png.size()));
        put32le(out, offset);
        offset += static_cast<std::uint32_t>(image->png.size());
    }
    for (const IconImage* image : entries) out.insert(out.end(), image->png.begin(), image->png.end());
    return out;
}

std::vector<std::byte> encodeIcns(const IconSet& icons)
{
    struct Element {
        const char (&tag)[5];
        int size;
    };
    static constexpr char icp4[] = "icp4", icp5[] = "icp5", ic11[] = "ic11", ic12[] = "ic12", ic07[] = "ic07",
                          ic08[] = "ic08", ic13[] = "ic13", ic09[] = "ic09", ic14[] = "ic14", ic10[] = "ic10";
    const Element elements[] = {{icp4, 16}, {icp5, 32}, {ic11, 32}, {ic12, 64}, {ic07, 128},
                                {ic08, 256}, {ic13, 256}, {ic09, 512}, {ic14, 512}, {ic10, 1024}};
    std::vector<std::byte> body;
    for (const Element& element : elements) {
        const IconImage* image = icons.find(element.size);
        if (image == nullptr) continue;
        putTag(body, element.tag);
        put32be(body, static_cast<std::uint32_t>(8 + image->png.size()));
        body.insert(body.end(), image->png.begin(), image->png.end());
    }
    std::vector<std::byte> out;
    putTag(out, "icns");
    put32be(out, static_cast<std::uint32_t>(8 + body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

} // namespace schuimm

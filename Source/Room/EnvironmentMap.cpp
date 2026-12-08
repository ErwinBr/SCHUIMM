#include "Room/EnvironmentMap.h"

#include "Core/Common/StringBuilder.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace schuimm::room {

double mapTexelCoordinate(double position, double extent, int texels) noexcept
{
    if (!std::isfinite(position)) position = 0.0;
    return position / extent * static_cast<double>(texels) - 0.5;
}

MapAxisSample sampleMapAxis(double position, double extent, int texels) noexcept
{
    const double last = static_cast<double>(texels - 1);
    const double t = std::clamp(mapTexelCoordinate(position, extent, texels), 0.0, last);
    const double first = std::floor(t);
    const int index = static_cast<int>(first);
    return {index, std::min(index + 1, texels - 1), static_cast<float>(t - first)};
}

namespace {

Status checkSize(Extent2D size)
{
    if (size.width < 1 || size.height < 1 || size.width > Image::maxDimension || size.height > Image::maxDimension) {
        return makeError(ErrorCode::InvalidData, concat("a map's width and height must be 1 to ", Image::maxDimension,
                                                        ", found ", size.width, " x ", size.height));
    }
    return {};
}

// width * height * channels without overflow (the dimensions are already within maxDimension).
Result<std::size_t> texelBytes(Extent2D size, std::size_t channels)
{
    const auto width = static_cast<std::size_t>(size.width);
    const auto height = static_cast<std::size_t>(size.height);
    if (height != 0 && width > std::numeric_limits<std::size_t>::max() / height / channels) {
        return makeError(ErrorCode::InvalidData, "map too large");
    }
    return width * height * channels;
}

} // namespace

EnvironmentMap::EnvironmentMap(Extent2D size, Channels channels, std::vector<std::uint8_t> texels)
    : size_(size)
    , channels_(channels)
    , texels_(std::move(texels))
{
}

Result<EnvironmentMap> EnvironmentMap::create(Extent2D size, Channels channels, std::vector<std::uint8_t> texels)
{
    if (auto status = checkSize(size); !status) return std::unexpected(status.error());
    auto bytes = texelBytes(size, static_cast<std::size_t>(channels));
    if (!bytes) return std::unexpected(bytes.error());
    if (texels.size() != *bytes) {
        return makeError(ErrorCode::InvalidData, concat("a ", size.width, " x ", size.height, " map needs ", *bytes,
                                                        " bytes, found ", texels.size()));
    }
    return EnvironmentMap(size, channels, std::move(texels));
}

Result<EnvironmentMap> EnvironmentMap::fromRgb(const Image& image)
{
    if (image.format() != PixelFormat::RGBA8) return makeError(ErrorCode::InvalidData, "expected an RGBA8 image");
    if (auto status = checkSize(image.size()); !status) return std::unexpected(status.error());
    auto bytes = texelBytes(image.size(), 3);
    if (!bytes) return std::unexpected(bytes.error());
    std::vector<std::uint8_t> texels;
    texels.reserve(*bytes);
    for (int y = 0; y < image.height(); ++y) {
        const auto row = image.row(y);
        for (std::size_t i = 0; i + 3 < row.size(); i += 4) {
            texels.insert(texels.end(), {row[i], row[i + 1], row[i + 2]});
        }
    }
    return create(image.size(), Channels::Rgb, std::move(texels));
}

Result<EnvironmentMap> EnvironmentMap::fromGrey(const Image& image)
{
    if (image.format() != PixelFormat::RGBA8) return makeError(ErrorCode::InvalidData, "expected an RGBA8 image");
    if (auto status = checkSize(image.size()); !status) return std::unexpected(status.error());
    auto bytes = texelBytes(image.size(), 1);
    if (!bytes) return std::unexpected(bytes.error());
    std::vector<std::uint8_t> texels;
    texels.reserve(*bytes);
    for (int y = 0; y < image.height(); ++y) {
        const auto row = image.row(y);
        for (std::size_t i = 0; i + 3 < row.size(); i += 4) {
            if (row[i] != row[i + 1] || row[i] != row[i + 2]) {
                return makeError(ErrorCode::InvalidData,
                                 concat("a scale map must be greyscale, but pixel (", i / 4, ", ", y, ") has colour (",
                                        static_cast<int>(row[i]), ", ", static_cast<int>(row[i + 1]), ", ",
                                        static_cast<int>(row[i + 2]), ")"));
            }
            texels.push_back(row[i]);
        }
    }
    return create(image.size(), Channels::Grey, std::move(texels));
}

std::array<float, 3> EnvironmentMap::texel(int x, int y) const noexcept
{
    const auto channels = static_cast<std::size_t>(channels_);
    const std::size_t index = (static_cast<std::size_t>(y) * static_cast<std::size_t>(size_.width) + static_cast<std::size_t>(x)) * channels;
    // Divided, not multiplied by 1/255: 255 must give exactly 1 (a white map is no map).
    const auto value = [&](std::size_t i) { return static_cast<float>(texels_[i]) / 255.0f; };
    if (channels_ == Channels::Grey) return {value(index), value(index), value(index)};
    return {value(index), value(index + 1), value(index + 2)};
}

std::array<float, 3> EnvironmentMap::sample(Extent2D room, Vec2 position) const noexcept
{
    const MapAxisSample x = sampleMapAxis(static_cast<double>(position.x), room.width, size_.width);
    const MapAxisSample y = sampleMapAxis(static_cast<double>(position.y), room.height, size_.height);
    const auto a = texel(x.first, y.first);
    const auto b = texel(x.second, y.first);
    const auto c = texel(x.first, y.second);
    const auto d = texel(x.second, y.second);
    std::array<float, 3> result{};
    for (std::size_t i = 0; i < 3; ++i) {
        const float top = a[i] + (b[i] - a[i]) * x.weight;
        const float bottom = c[i] + (d[i] - c[i]) * x.weight;
        result[i] = top + (bottom - top) * y.weight;
    }
    return result;
}

float EnvironmentMap::sampleValue(Extent2D room, Vec2 position) const noexcept
{
    return sample(room, position)[0];
}

} // namespace schuimm::room

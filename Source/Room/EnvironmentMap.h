#pragma once

// EnvironmentMap: an immutable, CPU-side image stretched over a whole room and sampled at logical
// room positions (Rooms.md, "Environmental maps"). Light maps keep three bytes (R, G, B) per
// texel; texture scale maps keep one grey byte per texel. A map keeps its authored resolution:
// it is never scaled up to the room's size, never uploaded to the GPU and never colour-managed
// (bytes are read as numbers, 0 to 255 mapping to 0 to 1).
//
// Sampling convention: a room position p in a room of size R maps to the texel coordinate
// t = p / R * N - 0.5 on an axis of N texels, so texel i covers [i, i + 1) / N of the room and
// its centre is sampled exactly. t is clamped to [0, N - 1] (positions beyond the room take the
// nearest edge), then the four neighbouring texels are blended bilinearly. An axis of one
// texel is constant. Non-finite positions sample the first texel.

#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"
#include "Core/Image/Image.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace schuimm::room {

// The two neighbouring texels of a texel coordinate on one axis and the weight of the second.
struct MapAxisSample {
    int first = 0;
    int second = 0;
    float weight = 0.0f;
};

// Texel coordinate of `position` on an axis of `texels` texels over a room `extent` long
// (unclamped; see the convention above). extent and texels are positive.
[[nodiscard]] double mapTexelCoordinate(double position, double extent, int texels) noexcept;
[[nodiscard]] MapAxisSample sampleMapAxis(double position, double extent, int texels) noexcept;

class EnvironmentMap {
public:
    enum class Channels : std::uint8_t { Grey = 1, Rgb = 3 };

    // A light map: the RGB of every pixel (alpha ignored).
    [[nodiscard]] static Result<EnvironmentMap> fromRgb(const Image& image);
    // A scale map: every pixel must be grey (R == G == B; alpha ignored), else InvalidData.
    [[nodiscard]] static Result<EnvironmentMap> fromGrey(const Image& image);
    // From raw texels (row order, top to bottom): width * height * channels bytes, each
    // dimension in [1, Image::maxDimension].
    [[nodiscard]] static Result<EnvironmentMap> create(Extent2D size, Channels channels, std::vector<std::uint8_t> texels);

    [[nodiscard]] Extent2D size() const noexcept { return size_; }
    [[nodiscard]] Channels channels() const noexcept { return channels_; }
    [[nodiscard]] std::span<const std::uint8_t> texels() const noexcept { return texels_; }
    [[nodiscard]] std::size_t byteSize() const noexcept { return texels_.size(); }

    // One texel's value, 0 to 1 per channel (x in [0, width), y in [0, height)). A grey map
    // repeats its value in all three channels.
    [[nodiscard]] std::array<float, 3> texel(int x, int y) const noexcept;
    // The bilinear sample at a room position of a room of `room` size (positive dimensions).
    [[nodiscard]] std::array<float, 3> sample(Extent2D room, Vec2 position) const noexcept;
    // The first channel of sample() (the value of a grey map).
    [[nodiscard]] float sampleValue(Extent2D room, Vec2 position) const noexcept;

private:
    EnvironmentMap(Extent2D size, Channels channels, std::vector<std::uint8_t> texels);

    Extent2D size_{};
    Channels channels_ = Channels::Rgb;
    std::vector<std::uint8_t> texels_;
};

} // namespace schuimm::room

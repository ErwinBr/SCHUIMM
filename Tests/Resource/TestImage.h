#pragma once

#include "TestPng.h"

#include <cstdint>
#include <stdexcept>
#include <vector>
#include <zlib.h>

namespace schuimm::test {

// An RGBA PNG of the given pixels (row order, 4 bytes each).
inline std::vector<std::byte> rgbaPng(std::uint32_t width, std::uint32_t height, const std::vector<std::uint8_t>& rgba)
{
    const std::size_t rowSize = 1 + static_cast<std::size_t>(width) * 4;
    if (rgba.size() != static_cast<std::size_t>(width) * height * 4) throw std::runtime_error("wrong test pixel count");
    std::vector<std::byte> raw(rowSize * height, std::byte{0});
    for (std::size_t y = 0; y < height; ++y) {
        for (std::size_t i = 0; i + 1 < rowSize; ++i) raw[y * rowSize + 1 + i] = static_cast<std::byte>(rgba[y * (rowSize - 1) + i]);
    }
    const auto rawSize = static_cast<uLong>(raw.size());
    uLongf compressedSize = compressBound(rawSize);
    std::vector<std::byte> compressed(compressedSize);
    if (compress(reinterpret_cast<Bytef*>(compressed.data()), &compressedSize,
                 reinterpret_cast<const Bytef*>(raw.data()), rawSize) != Z_OK) {
        throw std::runtime_error("could not compress test image");
    }
    compressed.resize(compressedSize);
    auto png = pngSignatureAndHeader(width, height);
    appendPngChunk(png, "IDAT", compressed);
    appendPngChunk(png, "IEND", {});
    return png;
}

inline std::vector<std::byte> opaquePng(std::uint32_t width, std::uint32_t height)
{
    return rgbaPng(width, height, std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height * 4, 0xff));
}

// A PNG of one colour (0xRRGGBBAA).
inline std::vector<std::byte> solidPng(std::uint32_t width, std::uint32_t height, std::uint32_t rgba)
{
    std::vector<std::uint8_t> pixels;
    for (std::size_t i = 0; i < static_cast<std::size_t>(width) * height; ++i) {
        for (int shift : {24, 16, 8, 0}) pixels.push_back(static_cast<std::uint8_t>((rgba >> shift) & 0xFFu));
    }
    return rgbaPng(width, height, pixels);
}

} // namespace schuimm::test

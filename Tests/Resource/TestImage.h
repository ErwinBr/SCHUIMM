#pragma once

#include "TestPng.h"

#include <stdexcept>
#include <zlib.h>

namespace schuimm::test {

inline std::vector<std::byte> opaquePng(std::uint32_t width, std::uint32_t height)
{
    const std::size_t rowSize = 1 + static_cast<std::size_t>(width) * 4;
    std::vector<std::byte> raw(rowSize * height, std::byte{0xff});
    for (std::size_t y = 0; y < height; ++y) raw[y * rowSize] = std::byte{0}; // PNG filter: None.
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

} // namespace schuimm::test

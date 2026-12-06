#pragma once

// CPU-side image encoding: an RGBA8 image (straight alpha, sRGB, rows top to bottom) to a PNG
// file in memory, for save-file thumbnails. decodeImage() reads it back with the same pixels.

#include "Core/Common/Error.h"
#include "Core/Image/Image.h"

#include <cstddef>
#include <vector>

namespace schuimm {

// Errors: InvalidArgument for an empty image; IoFailure when libpng fails.
[[nodiscard]] Result<std::vector<std::byte>> encodePng(const Image& image);

} // namespace schuimm

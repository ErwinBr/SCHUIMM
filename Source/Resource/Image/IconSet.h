#pragma once

// Application icons from one square PNG (Milestone 5, Phase 4; Releasing.md): the image scaled
// down to the sizes each platform asks for, and written as a Windows icon (.ico), a macOS icon
// (.icns) and plain PNGs for a Linux icon theme. Deterministic: integer area averaging with
// premultiplied alpha, and the engine's own PNG encoder (bundled zlib), so the same source gives
// the same bytes on every platform.

#include "Core/Common/Error.h"
#include "Core/Image/Image.h"

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace schuimm {

inline constexpr int minIconSourceSize = 256;

// Every size an icon set can hold, ascending; a set holds those not larger than its source.
inline constexpr int iconSizes[] = {16, 24, 32, 48, 64, 128, 256, 512, 1024};

struct IconImage {
    int size = 0;                 // Width and height, in pixels.
    std::vector<std::byte> png;   // The image at that size, PNG-encoded.
};

struct IconSet {
    std::vector<IconImage> images; // Ascending by size.

    [[nodiscard]] const IconImage* find(int size) const noexcept;
};

// `image` scaled to size x size (not larger than the image): each target pixel is the area-weighted
// average of the source pixels it covers, in premultiplied alpha, rounded to nearest.
[[nodiscard]] Image downscaleSquare(const Image& image, int size);

// Decodes `png` and makes the set. InvalidData (naming `sourceName`) when it is not a PNG, not
// square, or smaller than minIconSourceSize.
[[nodiscard]] Result<IconSet> makeIconSet(std::span<const std::byte> png, std::string_view sourceName);

// A Windows icon: one PNG-compressed entry per size from 16 to 256 (Windows Vista and later).
[[nodiscard]] std::vector<std::byte> encodeIco(const IconSet& icons);
// A macOS icon: PNG elements icp4 (16), icp5 (32), ic11 (16@2x), ic12 (32@2x), ic07 (128),
// ic08 (256), ic13 (128@2x), ic09 (512), ic14 (256@2x), ic10 (512@2x), for the sizes present.
[[nodiscard]] std::vector<std::byte> encodeIcns(const IconSet& icons);

} // namespace schuimm

#pragma once

// Pixel operations on RGBA8 images (Image.h): converting between straight and premultiplied
// alpha, and area-averaged scaling. CPU only, independent of any graphics API.

#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"
#include "Core/Image/Image.h"

namespace schuimm {

// Divides the colour of premultiplied pixels by their alpha, with rounding: the result has
// straight alpha. A pixel with alpha 0 becomes transparent black. Low alpha loses precision
// (a premultiplied channel has at most alpha + 1 distinct values).
void unpremultiply(Image& image) noexcept;

// `source` (straight alpha) resampled to `size` by area averaging: each target pixel averages
// the source pixels it covers, weighted by coverage, in premultiplied space (so transparent
// pixels do not bleed their colour), and the result has straight alpha again. Meant for
// reducing; enlarging repeats pixels. Errors: the size is invalid for Image::create.
[[nodiscard]] Result<Image> resizeImageArea(const Image& source, Extent2D size);

} // namespace schuimm

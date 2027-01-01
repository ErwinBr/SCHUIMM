#pragma once
#include "Core/Image/Image.h"

namespace schuimm::editor::visual {
// The part `source` of an image, scaled to fit a square of `size` pixels. Large artwork is averaged,
// small artwork keeps hard pixels. Empty when the rectangle lies outside the image.
Image thumbnail(const Image&,RectI source,int size);
} // namespace schuimm::editor::visual

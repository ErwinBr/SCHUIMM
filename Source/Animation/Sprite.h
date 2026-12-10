#pragma once

// A sprite: one piece of artwork, defined by an image, a source rectangle in that image and a
// pivot. Immutable and cheap to copy (it names its image by asset path; no pixels are held), so
// any number of animation frames, and later rig nodes, can refer to the same artwork.
//
// The source rectangle is in image pixels from the image's top-left corner and lies inside the
// image. The pivot is in pixels relative to the source rectangle's top-left corner, on pixel
// edges: [0, 0] is the rectangle's top-left corner, [width, height] its bottom-right corner. It
// may lie outside the rectangle (trimmed artwork). Documentation/Architecture/Sprites.md.

#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"
#include "Resource/AssetPath.h"

#include <functional>

namespace schuimm::animation {

struct SpriteDefinition {
    AssetPath image;
    RectI source;
    Vec2 pivot;

    friend bool operator==(const SpriteDefinition&, const SpriteDefinition&) = default;
};

// The size of an image (from its header), for checking source rectangles and completing omitted
// ones. Used by the sprite sheet and animation loaders; tests supply fakes.
using ImageSizeFunction = std::function<Result<Extent2D>(const AssetPath& image)>;

} // namespace schuimm::animation

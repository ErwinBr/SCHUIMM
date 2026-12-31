#pragma once

// Spritesheet resources (*.sprites.json), format version 1:
//
//   { "version": 1,
//     "pages": { "front": "Actors/Hero/hero_1.png", "back": "Actors/Hero/hero_2.png" },
//     "grids": [ { "page": "front", "origin": [0, 0], "cell_size": [64, 128], "columns": 4, "rows": 2,
//                  "spacing": [0, 0], "pivot": [32, 128], "names": ["walk_1", "walk_2", null, ...],
//                  "pivots": { "walk_2": [30, 128] } } ],
//     "sprites": { "head": { "page": "back", "source": [0, 0, 20, 24], "pivot": [10, 30] } } }
//
//   * pages: required object, 1 to maxSpriteSheetPages pages; names are identifiers, values PNG
//     asset paths. Several pages (and sheets) may name the same image.
//   * grids: optional array of at most maxSpriteSheetGrids grids. Cells are numbered row-major:
//     left to right, then top to bottom; cell (column c, row r) has its top-left corner at
//     origin + (c * (cell width + spacing x), r * (cell height + spacing y)). `names` has exactly
//     columns * rows entries, each a sprite name or null for an unused cell. spacing defaults to
//     [0, 0], pivot (shared by every cell, relative to the cell) to [0, 0]. Every cell lies inside
//     its page. `pivots` optionally gives individual cells their own pivot, by the name of a cell
//     of the same grid; every other cell uses `pivot`.
//   * sprites: optional object of manually defined sprites: page and source [x, y, width, height]
//     required, inside the page; pivot optional, default [0, 0].
//   * At least one sprite and at most maxSpritesPerSheet; names unique across every grid and
//     sprite. Rectangles may overlap. Pivots are finite, within 2^20 pixels, and may lie outside
//     their rectangle.
//
// Unknown properties, duplicate keys and other versions are errors (InvalidData, "<source>:
// <path>: <reason>"). Documentation/Architecture/Sprites.md describes the format.

#include "Animation/Sprite.h"
#include "Animation/SpriteSheet.h"
#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Resource/Image/ImageDecoder.h"
#include "Resource/ResourceCache.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace schuimm::animation {

// Parses and validates a sheet. `imageSize` is asked once per distinct page image; its errors are
// returned with the page's property path.
[[nodiscard]] Result<SpriteSheet> decodeSpriteSheet(std::span<const std::byte> data, std::string_view sourceName,
                                                    const ImageSizeFunction& imageSize);

// Reads `asset` (at most 16 MiB) and decodes it, taking page sizes from `images` (image headers
// only: loadImageInfo). No pixels are decoded and no graphics context is involved.
[[nodiscard]] Result<SpriteSheet> loadSpriteSheet(const AssetLocator& locator, const AssetPath& asset,
                                                  ResourceCache<ImageInfo>& images);

} // namespace schuimm::animation

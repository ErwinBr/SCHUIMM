#pragma once

// A spritesheet (*.sprites.json): a named collection of reusable sprites across one or more
// texture pages. Each page is an ordinary image (PNG), loaded, cached and turned into a GPU
// texture on its own like any other image; a sheet never assumes its sprites share one texture.
//
// Sprite names are unique within the whole sheet, not per page: a sprite's identity does not
// depend on its page or rectangle, so artwork can move between pages without changing the
// animations that name it. Grid definitions are resolved into the same SpriteDefinition as
// manually defined sprites when the sheet is loaded.
//
// Immutable once loaded and shared through shared_ptr. No graphics context is involved.
// Documentation/Architecture/Sprites.md describes the format.

#include "Animation/Sprite.h"
#include "Core/Common/Geometry.h"
#include "Resource/AssetPath.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::animation {

inline constexpr int spriteSheetVersion = 1;
inline constexpr std::size_t maxSpriteSheetPages = 64;
inline constexpr std::size_t maxSpriteSheetGrids = 256;
// Sprites in a sheet, and cells in one grid (unused cells included).
inline constexpr std::size_t maxSpritesPerSheet = 16384;

struct SpriteSheetPage {
    std::string name;
    AssetPath image;
    Extent2D size; // From the image header when the sheet was loaded.

    friend bool operator==(const SpriteSheetPage&, const SpriteSheetPage&) = default;
};

struct NamedSprite {
    std::string name;
    std::size_t page = 0; // Index into SpriteSheet::pages.
    SpriteDefinition sprite;

    friend bool operator==(const NamedSprite&, const NamedSprite&) = default;
};

struct SpriteSheet {
    std::vector<SpriteSheetPage> pages; // Sorted by name; names are unique.
    std::vector<NamedSprite> sprites;   // Sorted by name; names are unique across all pages.

    [[nodiscard]] const NamedSprite* find(std::string_view name) const noexcept;
    [[nodiscard]] std::optional<std::size_t> findPage(std::string_view name) const noexcept;

    friend bool operator==(const SpriteSheet&, const SpriteSheet&) = default;
};

} // namespace schuimm::animation

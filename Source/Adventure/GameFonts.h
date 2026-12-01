#pragma once

// The named fonts of a game session (GameResource::fonts). Each has
//   * the font face (CPU) and its glyph metrics at the font's size, for layout and measuring,
//     available headless (room::TextMetricsProvider);
//   * a drawing font (atlas textures), made for a renderer on first use.
// Layout and drawing use the same face at the same size, so text is drawn where it was measured.

#include "Adventure/GameResource.h"
#include "Core/Common/Error.h"
#include "GraphicsResources/Font.h"
#include "GraphicsResources/GlyphMetricsCache.h"
#include "Room/TextAppearance.h"
#include "RoomGraphics/RoomRenderer.h"

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::adventure {

class GameFonts final : public room::TextMetricsProvider {
public:
    // Loads every face (InvalidData for an unsupported file, the locator's error otherwise).
    // `logger` (optional) is told when a drawing font's atlas is full.
    [[nodiscard]] static Result<std::unique_ptr<GameFonts>> load(const AssetLocator& locator,
                                                                 std::span<const FontDefinition> fonts, Logger* logger = nullptr);

    [[nodiscard]] GlyphMetrics* metrics(std::string_view font) override;
    [[nodiscard]] bool contains(std::string_view font) const noexcept { return find(font) != nullptr; }
    // The drawing font of `font` for `renderer`, created on first use (and again if the renderer
    // changes); nullptr for an unknown id or when the atlas cannot be created.
    [[nodiscard]] Font* font(std::string_view font, Renderer2D& renderer);
    // A lookup for room::drawRoom with `renderer`. The fonts must outlive its use.
    [[nodiscard]] room::FontLookup lookup(Renderer2D& renderer);
    // Releases the drawing fonts (before the graphics device goes away).
    void releaseDrawingFonts() noexcept;

private:
    struct Entry {
        std::string id;
        int size = 0;
        std::shared_ptr<const FontFace> face;
        std::unique_ptr<GlyphMetricsCache> metrics;
        std::unique_ptr<Font> drawing;
        Renderer2D* renderer = nullptr;
    };
    [[nodiscard]] Entry* find(std::string_view font) noexcept;
    [[nodiscard]] const Entry* find(std::string_view font) const noexcept;

    std::vector<Entry> entries_;
    Logger* logger_ = nullptr;
};

} // namespace schuimm::adventure

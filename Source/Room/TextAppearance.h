#pragma once

// The text appearance of a room or interface object (`"text": {...}` in its resource): what it
// shows and how. The fonts are the game's named fonts (GameResource::fonts); the room layer only
// keeps their ids. Layout and drawing happen in the adventure layer (Text.md).

#include "Core/Text/TextBlock.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace schuimm::room {

inline constexpr int maxTextOutlineWidth = 32; // Pixels (FontFace::maxOutlineWidth).
inline constexpr float maxTextWidth = 100000.0f;
inline constexpr float maxLineSpacing = 1000.0f;

struct TextAppearance {
    std::string value;
    std::string font;                       // A font id of the game.
    std::uint32_t color = 0xFFFFFFFFu;      // 0xRRGGBBAA, straight alpha.
    std::uint32_t outlineColor = 0x000000FFu;
    int outlineWidth = 0;                   // Pixels; 0 = no outline.
    HorizontalAlignment horizontal = HorizontalAlignment::Left;
    VerticalAlignment vertical = VerticalAlignment::Top;
    float maxWidth = 0.0f;                  // 0 = no wrapping.
    float lineSpacing = 0.0f;               // Extra pixels between lines.

    friend bool operator==(const TextAppearance&, const TextAppearance&) = default;
};

// How an appearance is laid out (Core/Text/TextBlock.h).
[[nodiscard]] inline TextBlockSettings layoutSettings(const TextAppearance& text) noexcept
{
    return {text.maxWidth, text.lineSpacing, text.horizontal, text.outlineWidth};
}

// The metrics of the game's fonts by id, for layout. The adventure layer implements it (its
// GameFonts); the room layer only asks. nullptr for an unknown font.
class TextMetricsProvider {
public:
    virtual ~TextMetricsProvider() = default;
    [[nodiscard]] virtual GlyphMetrics* metrics(std::string_view font) = 0;
};

} // namespace schuimm::room

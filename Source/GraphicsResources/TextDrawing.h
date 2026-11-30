#pragma once

#include "Core/Text/TextBlock.h"
#include "GraphicsResources/Font.h"
#include "Graphics/Interface/Color.h"
#include "Graphics/Interface/Renderer2D.h"

namespace schuimm {

// How a laid-out text block is drawn.
struct TextPaint {
    Color fill = Color::white();
    Color outline = Color::black();
    int outlineWidth = 0; // 0: no outline. Must match the layout's outline padding.
    int layer = 0;
};

// Draws a text block laid out with the metrics of `font`'s face and size, its top-left corner at
// `topLeft` in the current view. Glyph images are placed on whole units of the view, so text maps
// 1:1 onto pixels under an identity view. With an outline, every glyph's outline mask is drawn
// first, in the outline colour, then every glyph in the fill colour on top: a glyph's outline
// never covers its neighbour's fill. Both are premultiplied "over", so a translucent fill shows
// the outline through it rather than a dark fringe.
void drawTextBlock(Renderer2D& renderer, Font& font, const TextBlock& block, Vec2 topLeft, const TextPaint& paint);

} // namespace schuimm

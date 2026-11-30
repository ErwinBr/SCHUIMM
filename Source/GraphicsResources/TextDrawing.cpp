#include "GraphicsResources/TextDrawing.h"

#include <cmath>

namespace schuimm {

namespace {

void drawImage(Renderer2D& renderer, const GlyphInfo& image, Vec2 pen, Color tint, int layer)
{
    if (image.texture == nullptr || tint.a <= 0.0f) return;
    Sprite sprite;
    sprite.texture = image.texture;
    sprite.destination = {std::round(pen.x) + image.offset.x, std::round(pen.y) + image.offset.y, image.source.width,
                          image.source.height};
    sprite.source = image.source;
    sprite.tint = tint;
    sprite.layer = layer;
    renderer.drawSprite(sprite);
}

} // namespace

void drawTextBlock(Renderer2D& renderer, Font& font, const TextBlock& block, Vec2 topLeft, const TextPaint& paint)
{
    if (paint.outlineWidth > 0) {
        for (const TextBlockGlyph& glyph : block.glyphs) {
            drawImage(renderer, font.outlineImage(glyph.glyph, paint.outlineWidth), topLeft + glyph.pen, paint.outline, paint.layer);
        }
    }
    for (const TextBlockGlyph& glyph : block.glyphs) {
        drawImage(renderer, font.glyphImage(glyph.glyph), topLeft + glyph.pen, paint.fill, paint.layer);
    }
}

} // namespace schuimm

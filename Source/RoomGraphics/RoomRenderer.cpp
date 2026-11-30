#include "RoomGraphics/RoomRenderer.h"

#include "Core/Common/StringBuilder.h"

namespace schuimm::room {

Sprite makeSprite(const RoomSprite& roomSprite, const RoomTextures& textures, int layer)
{
    Sprite sprite;
    sprite.texture = textures.find(roomSprite.image);
    sprite.destination = roomSprite.destination;
    sprite.source = RectF{static_cast<float>(roomSprite.source.x), static_cast<float>(roomSprite.source.y),
                          static_cast<float>(roomSprite.source.width), static_cast<float>(roomSprite.source.height)};
    sprite.flipX = roomSprite.flipX;
    sprite.layer = layer;
    return sprite;
}

TextPaint textPaint(const TextAppearance& text, int layer) noexcept
{
    return {colorFromCode(text.color), colorFromCode(text.outlineColor), text.outlineWidth, layer};
}

Color colorFromCode(std::uint32_t rgba) noexcept
{
    const auto channel = [rgba](int shift) { return static_cast<float>((rgba >> shift) & 0xFFu) / 255.0f; };
    return {channel(24), channel(16), channel(8), channel(0)};
}

Status drawRoom(Renderer2D& renderer, const RoomDrawList& list, const RoomTextures& textures, int layer, const FontLookup& fonts)
{
    const auto missing = [&textures](const RoomSprite& sprite) { return textures.find(sprite.image) == nullptr; };
    if (list.background && missing(*list.background)) {
        return makeError(ErrorCode::NotFound, concat("no texture prepared for '", list.background->image.view(), "'"));
    }
    for (const RoomDrawItem& item : list.items) {
        if (item.sprite && missing(*item.sprite)) {
            return makeError(ErrorCode::NotFound, concat("no texture prepared for '", item.sprite->image.view(), "'"));
        }
    }
    if (list.background) renderer.drawSprite(makeSprite(*list.background, textures, layer));
    for (const RoomDrawItem& item : list.items) {
        if (item.sprite) {
            renderer.drawSprite(makeSprite(*item.sprite, textures, layer));
        } else if (item.text && fonts) {
            const TextAppearance* appearance = item.text->appearance;
            const TextBlock* block = item.text->block;
            if (appearance == nullptr || block == nullptr) continue;
            // A font the lookup does not know draws nothing; the game build checks the ids.
            if (Font* font = fonts(appearance->font)) {
                drawTextBlock(renderer, *font, *block, item.text->topLeft, textPaint(*appearance, layer));
            }
        }
    }
    return {};
}

} // namespace schuimm::room

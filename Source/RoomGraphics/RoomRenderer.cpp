#include "RoomGraphics/RoomRenderer.h"

#include "Core/Common/StringBuilder.h"

namespace schuimm::room {

Sprite makeSprite(const RoomSprite& roomSprite, const RoomTextures& textures, int layer, const DynamicTextureCache* dynamic)
{
    Sprite sprite;
    if (roomSprite.dynamic) {
        sprite.texture = dynamic != nullptr ? dynamic->find(roomSprite.dynamic) : nullptr;
    } else if (roomSprite.image) {
        sprite.texture = textures.find(*roomSprite.image);
    }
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

Status prepareDynamicSprite(const RoomSprite& sprite, DynamicTextureCache* dynamic)
{
    if (!sprite.dynamic) return {};
    if (dynamic == nullptr) return makeError(ErrorCode::InvalidState, "no texture cache for run-time images");
    auto texture = dynamic->acquire(sprite.dynamic);
    if (!texture) return std::unexpected(texture.error());
    return {};
}

Status drawRoom(Renderer2D& renderer, const RoomDrawList& list, const RoomTextures& textures, int layer, const FontLookup& fonts,
                DynamicTextureCache* dynamic)
{
    const auto check = [&](const RoomSprite& sprite) -> Status {
        if (sprite.dynamic) return prepareDynamicSprite(sprite, dynamic);
        if (!sprite.image || textures.find(*sprite.image) == nullptr) {
            return makeError(ErrorCode::NotFound,
                             concat("no texture prepared for '", sprite.image ? sprite.image->view() : std::string_view{}, "'"));
        }
        return {};
    };
    if (list.background) {
        if (auto status = check(*list.background); !status) return status;
    }
    for (const RoomDrawItem& item : list.items) {
        if (item.sprite) {
            if (auto status = check(*item.sprite); !status) return status;
        }
    }
    if (list.background) renderer.drawSprite(makeSprite(*list.background, textures, layer, dynamic));
    for (const RoomDrawItem& item : list.items) {
        if (item.sprite) {
            renderer.drawSprite(makeSprite(*item.sprite, textures, layer, dynamic));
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

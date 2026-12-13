#include "RoomGraphics/RoomRenderer.h"

#include "Core/Common/StringBuilder.h"
#include "Room/EntityProjection.h"

#include <numbers>

namespace schuimm::room {

SceneView sceneView(const Camera2D& camera) noexcept
{
    return {camera.viewport(), camera.position(), camera.zoom(), camera.pixelSnap()};
}

Color tintColor(std::uint32_t tint, float opacity, const LightColor& light) noexcept
{
    Color color = colorFromCode(tint);
    color.r *= light[0];
    color.g *= light[1];
    color.b *= light[2];
    color.a = opacity;
    return color;
}

void applyAppearance(Sprite& sprite, Vec2 anchor, float degrees, std::uint32_t tint, float opacity,
                     const LightColor& light) noexcept
{
    if (degrees != 0.0f) {
        sprite.origin = {anchor.x - sprite.destination.x, anchor.y - sprite.destination.y};
        sprite.rotation = static_cast<float>(static_cast<double>(degrees) * std::numbers::pi / 180.0);
    }
    sprite.tint = tintColor(tint, opacity, light);
}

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
    sprite.flipY = roomSprite.flipY;
    sprite.layer = layer;
    return sprite;
}

TextPaint textPaint(const TextAppearance& text, int layer, std::uint32_t tint, float opacity, const LightColor& light) noexcept
{
    const Color t = tintColor(tint, 1.0f, light);
    const auto paint = [&](std::uint32_t code) {
        const Color c = colorFromCode(code);
        return Color{c.r * t.r, c.g * t.g, c.b * t.b, c.a * opacity};
    };
    return {paint(text.color), paint(text.outlineColor), text.outlineWidth, layer};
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

Transform2D textView(const Transform2D& base, const RoomDrawItem& item) noexcept
{
    Transform2D view = base * rotationAbout(item.anchor, item.rotation);
    if (item.textScale.x != 1.0f || item.textScale.y != 1.0f) {
        view = view * Transform2D::translation(item.anchor) * Transform2D::scaling(item.textScale.x, item.textScale.y) *
               Transform2D::translation(-item.anchor);
    }
    return view;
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
    for (const RoomDrawItem& item : list.items) {
        if (item.sprite) {
            if (auto status = check(*item.sprite); !status) return status;
        }
        for (const RoomSprite& part : item.parts) {
            if (auto status = check(part); !status) return status;
        }
    }
    const Transform2D saved = renderer.view();
    Transform2D current = saved;
    const auto useView = [&](const Transform2D& view) {
        if (view != current) {
            renderer.setView(view);
            current = view;
        }
    };
    for (const RoomDrawItem& item : list.items) {
        const Transform2D base = item.projection.value_or(saved);
        if (!item.parts.empty()) {
            // A rigged actor's node sprites: each placed by its full transform, then the item's
            // rotation about its anchor; the node's opacity and tint multiply the item's.
            useView(base);
            const Transform2D turned = rotationAbout(item.anchor, item.rotation);
            for (const RoomSprite& part : item.parts) {
                Sprite sprite = makeSprite(part, textures, layer, dynamic);
                sprite.transform = part.transform ? turned * *part.transform : turned;
                sprite.tint = tintColor(item.tint, item.opacity * part.opacity, item.light);
                sprite.tint.r *= part.tint[0];
                sprite.tint.g *= part.tint[1];
                sprite.tint.b *= part.tint[2];
                renderer.drawSprite(sprite);
            }
        } else if (item.sprite) {
            useView(base);
            Sprite sprite = makeSprite(*item.sprite, textures, layer, dynamic);
            applyAppearance(sprite, item.anchor, item.rotation, item.tint, item.opacity, item.light);
            renderer.drawSprite(sprite);
        } else if (item.text && fonts) {
            // Text turns and scales through the view: the layout's glyphs stay as they are.
            useView(textView(base, item));
            const TextAppearance* appearance = item.text->appearance;
            const TextBlock* block = item.text->block;
            if (appearance == nullptr || block == nullptr) continue;
            // A font the lookup does not know draws nothing; the game build checks the ids.
            if (Font* font = fonts(appearance->font)) {
                drawTextBlock(renderer, *font, *block, item.text->topLeft, textPaint(*appearance, layer, item.tint, item.opacity, item.light));
            }
        }
    }
    useView(saved);
    return {};
}

} // namespace schuimm::room

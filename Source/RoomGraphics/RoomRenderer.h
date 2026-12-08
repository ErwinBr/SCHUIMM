#pragma once

// Draws a room's draw list (RoomInstance::drawList()) through the Renderer2D interface: one
// sprite (or text block) per item in list order (back to front), all on one layer, so
// the order is deterministic. Read-only: drawing never advances movement or animation.
// Coordinates are room coordinates; set the view (Renderer2D::setView, Camera2D) to show the room.
// An item with a projection of its own (parallax, zoom factor) is drawn through it instead, and
// the caller's view is restored afterwards. Rotation, tint and opacity come from the item.

#include "Core/Common/Error.h"
#include "Graphics/Common/Camera2D.h"
#include "Graphics/Interface/Renderer2D.h"
#include "Graphics/Interface/Sprite.h"
#include "GraphicsResources/DynamicTextureCache.h"
#include "GraphicsResources/TextDrawing.h"
#include "Room/EntityProjection.h"
#include "Room/RoomDrawList.h"
#include "RoomGraphics/RoomTextures.h"

#include <cstdint>
#include <functional>
#include <string_view>

namespace schuimm::room {

// The room's view of a camera (RoomInstance::drawList, entityAt).
[[nodiscard]] SceneView sceneView(const Camera2D& camera) noexcept;

// The sprite for one room sprite (texture: nullptr if `textures` lacks the image, or for a
// dynamic image `dynamic` has no texture of).
[[nodiscard]] Sprite makeSprite(const RoomSprite& sprite, const RoomTextures& textures, int layer = 0,
                                const DynamicTextureCache* dynamic = nullptr);
// Rotates `sprite` clockwise by `degrees` around `anchor` (in its coordinates) and colours it:
// the tint (0xRRGGBBFF) times the light, with the opacity as alpha. The batch premultiplies it,
// so a premultiplied texel becomes rgb·tint·light·opacity, alpha·opacity.
void applyAppearance(Sprite& sprite, Vec2 anchor, float degrees, std::uint32_t tint, float opacity,
                     const LightColor& light = neutralLight) noexcept;
[[nodiscard]] Color tintColor(std::uint32_t tint, float opacity, const LightColor& light = neutralLight) noexcept;
// Uploads the dynamic image of `sprite`, if it has one, to `dynamic`. A sprite with a dynamic
// image and no cache: InvalidState.
[[nodiscard]] Status prepareDynamicSprite(const RoomSprite& sprite, DynamicTextureCache* dynamic);

// The drawing font of a game font id (nullptr if unknown).
using FontLookup = std::function<Font*(std::string_view font)>;

// A colour code (0xRRGGBBAA, straight alpha) as a Color, and how a text appearance is painted.
[[nodiscard]] Color colorFromCode(std::uint32_t rgba) noexcept;
// The text's own colours, multiplied by the tint and the light, their alpha by the opacity.
[[nodiscard]] TextPaint textPaint(const TextAppearance& text, int layer = 0, std::uint32_t tint = 0xFFFFFFFFu,
                                  float opacity = 1.0f, const LightColor& light = neutralLight) noexcept;

// The view a text object is drawn through: `base` (its projection), then its perspective scale
// and rotation about its anchor (the glyph layout stays as it is).
[[nodiscard]] Transform2D textView(const Transform2D& base, const RoomDrawItem& item) noexcept;

// Submits every item: sprites, and text objects through `fonts` (text is
// skipped without it). Dynamic images (RoomObject::setImage) are uploaded to `dynamic` first.
// NotFound (nothing submitted) if an image was not prepared; errors of prepareDynamicSprite.
[[nodiscard]] Status drawRoom(Renderer2D& renderer, const RoomDrawList& list, const RoomTextures& textures,
                              int layer = 0, const FontLookup& fonts = {}, DynamicTextureCache* dynamic = nullptr);

} // namespace schuimm::room

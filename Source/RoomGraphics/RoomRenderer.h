#pragma once

// Draws a room's draw list (RoomInstance::drawList()) through the Renderer2D interface: the
// background first, then one sprite per item in list order (back to front), all on one layer, so
// the order is deterministic. Read-only: drawing never advances movement or animation.
// Coordinates are room coordinates; set the view (Renderer2D::setView, Camera2D) to show the room.

#include "Core/Common/Error.h"
#include "Graphics/Interface/Renderer2D.h"
#include "Graphics/Interface/Sprite.h"
#include "GraphicsResources/DynamicTextureCache.h"
#include "GraphicsResources/TextDrawing.h"
#include "Room/RoomDrawList.h"
#include "RoomGraphics/RoomTextures.h"

#include <cstdint>
#include <functional>
#include <string_view>

namespace schuimm::room {

// The sprite for one room sprite (texture: nullptr if `textures` lacks the image, or for a
// dynamic image `dynamic` has no texture of).
[[nodiscard]] Sprite makeSprite(const RoomSprite& sprite, const RoomTextures& textures, int layer = 0,
                                const DynamicTextureCache* dynamic = nullptr);
// Uploads the dynamic image of `sprite`, if it has one, to `dynamic`. A sprite with a dynamic
// image and no cache: InvalidState.
[[nodiscard]] Status prepareDynamicSprite(const RoomSprite& sprite, DynamicTextureCache* dynamic);

// The drawing font of a game font id (nullptr if unknown).
using FontLookup = std::function<Font*(std::string_view font)>;

// A colour code (0xRRGGBBAA, straight alpha) as a Color, and how a text appearance is painted.
[[nodiscard]] Color colorFromCode(std::uint32_t rgba) noexcept;
[[nodiscard]] TextPaint textPaint(const TextAppearance& text, int layer = 0) noexcept;

// Submits the background and every item: sprites, and text objects through `fonts` (text is
// skipped without it). Dynamic images (RoomObject::setImage) are uploaded to `dynamic` first.
// NotFound (nothing submitted) if an image was not prepared; errors of prepareDynamicSprite.
[[nodiscard]] Status drawRoom(Renderer2D& renderer, const RoomDrawList& list, const RoomTextures& textures,
                              int layer = 0, const FontLookup& fonts = {}, DynamicTextureCache* dynamic = nullptr);

} // namespace schuimm::room

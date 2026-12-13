#pragma once

// What a room instance draws, in drawing order, without any graphics API (RoomGraphics turns it
// into sprites). Built by RoomInstance::drawList(), which only reads the instance.
//
//   * Every visible scenery layer, every visible room object with a sprite or text, and every
//     visible actor, sorted back to front in the room's composed depth order (RoomInstance::sceneOrder)
//     and, for equal depths, by sequence: layers, then objects, then actors, each in the order of
//     the room resource.
//
// Layers and objects are placed with their pivot on their position (Rooms.md), scaled about it by
// the room's perspective when they take part; actors with their current frame's pivot on their
// ground point, at their effective scale (ActorRenderState.h); a rigged actor as its node sprites,
// each placed by its own transform (Rigs.md).
// Flipping is already applied to the sprite (mirrored around the anchor); rotation, projection,
// tint, light and opacity are the item's (EntityProjection.h). Fully transparent items are left out.

#include "Core/Common/Geometry.h"
#include "Core/Common/Transform2D.h"
#include "Resource/AssetPath.h"
#include "Room/TextAppearance.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace schuimm {
class Image;
}

namespace schuimm::room {

// Environmental light (Rooms.md, "Light maps"): R, G, B factors, 0 to 1, that multiply an
// item's manual tint. Neutral (no light map, or an entity that does not take part) is white.
using LightColor = std::array<float, 3>;
inline constexpr LightColor neutralLight{1.0f, 1.0f, 1.0f};

// A text object to draw: its appearance and layout (owned by the object, valid while the list
// is drawn) and the top-left corner of its block.
struct RoomText {
    const TextAppearance* appearance = nullptr;
    const TextBlock* block = nullptr;
    Vec2 topLeft;
};

// One image region drawn into a room-space rectangle: a region of an image asset, or (`dynamic`
// set, `image` unset) of an image made at run time (RoomObject::setImage).
struct RoomSprite {
    std::optional<AssetPath> image;
    RectI source;      // Image pixels.
    RectF destination; // Room coordinates (with a transform: the quad's own space).
    bool flipX = false;
    std::shared_ptr<const Image> dynamic;
    bool flipY = false;
    // A rig node's sprite: `destination` is {0, 0, source size} in sprite pixels and this maps it
    // into room coordinates (Pose::spriteTransform, then the actor's ActorInstance::rigTransform).
    std::optional<Transform2D> transform{};
    // A rig node's inherited opacity and tint, multiplying the item's.
    float opacity = 1.0f;
    std::array<float, 3> tint{1.0f, 1.0f, 1.0f};
};

// A sprite mirrored around `anchor` (the entity's position) by the manual flips, composed with
// the frame's own mirroring (exclusive or). The anchor's pixel stays where it was.
[[nodiscard]] RoomSprite flippedSprite(RoomSprite sprite, Vec2 anchor, bool flipX, bool flipY) noexcept;

enum class RoomDrawKind { Layer, Object, Actor, Item };

struct RoomDrawItem {
    RoomDrawKind kind = RoomDrawKind::Layer;
    float depth = 0.0f;       // Effective depth: ground y unless fixed (Rooms.md, Depth).
    std::size_t sequence = 0; // Tie-breaker (see above).
    std::size_t index = 0;    // Into the room's layers, objects or actors.
    std::optional<RoomSprite> sprite; // Every item but a text object or a rigged actor has one.
    std::optional<RoomText> text{};   // A text object: drawn instead of a sprite.
    // The entity's projection (room -> screen) when it differs from the room's (parallax or zoom
    // factor); nullopt: the view the caller set for the room.
    std::optional<Transform2D> projection{};
    Vec2 anchor{};                 // The rotation centre, in room coordinates: the position.
    float rotation = 0.0f;         // Degrees clockwise.
    float opacity = 1.0f;
    std::uint32_t tint = 0xFFFFFFFFu; // 0xRRGGBBFF: the manual tint.
    LightColor light = neutralLight;  // The light map's colour at the entity; multiplies the tint.
    // A text object's effective scale per axis, about the anchor (a sprite's is in its
    // destination): the glyphs are laid out unscaled (font size and wrap width as authored).
    Vec2 textScale{1.0f, 1.0f};
    // A rigged actor: its drawn node sprites, back to front (Pose::drawOrder), drawn together at
    // the actor's place in the order.
    std::vector<RoomSprite> parts{};
};

[[nodiscard]] inline bool sceneDepthBefore(float leftDepth, std::size_t leftSequence,
                                           float rightDepth, std::size_t rightSequence) noexcept
{
    return leftDepth != rightDepth ? leftDepth < rightDepth : leftSequence < rightSequence;
}

[[nodiscard]] std::optional<RoomSprite> makeStaticSceneSprite(const std::map<AssetPath, Extent2D>& sizes,
                                                             const AssetPath& image, Vec2 position, Vec2 pivot);

struct RoomDrawList {
    std::vector<RoomDrawItem> items; // Back to front.
};

} // namespace schuimm::room

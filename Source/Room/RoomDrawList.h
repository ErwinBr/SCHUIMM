#pragma once

// What a room instance draws, in drawing order, without any graphics API (RoomGraphics turns it
// into sprites). Built by RoomInstance::drawList(), which only reads the instance.
//
//   * Every visible scenery layer, every visible room object with a sprite or text, and every
//     visible actor, sorted back to front in the room's composed depth order (RoomInstance::sceneOrder)
//     and, for equal depths, by sequence: layers, then objects, then actors, each in the order of
//     the room resource.
//
// Layers and objects are placed with their pivot on their position (Rooms.md); actors with their
// current frame's pivot on their ground point, at their effective scale (ActorRenderState.h).

#include "Core/Common/Geometry.h"
#include "Resource/AssetPath.h"
#include "Room/TextAppearance.h"

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace schuimm {
class Image;
}

namespace schuimm::room {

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
    RectF destination; // Room coordinates.
    bool flipX = false;
    std::shared_ptr<const Image> dynamic;
};

enum class RoomDrawKind { Layer, Object, Actor, Item };

struct RoomDrawItem {
    RoomDrawKind kind = RoomDrawKind::Layer;
    float depth = 0.0f;       // Effective depth: ground y unless fixed (Rooms.md, Depth).
    std::size_t sequence = 0; // Tie-breaker (see above).
    std::size_t index = 0;    // Into the room's layers, objects or actors.
    std::optional<RoomSprite> sprite; // Every item but a text object has one.
    std::optional<RoomText> text{};   // A text object: drawn instead of a sprite.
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

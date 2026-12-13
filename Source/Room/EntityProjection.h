#pragma once

// The one projection of room artwork onto the screen (Rooms.md, "Projection and appearance"),
// used by drawing, picking, composition and speech alike. No graphics API: the adventure layer
// describes its camera as a SceneView.
//
// For an entity with parallax p and zoom factor f, under a camera with centre c, zoom z and
// viewport v:
//
//   effective zoom  ez  = clamp(z^f, minEffectiveZoom, maxEffectiveZoom)
//   effective centre ce = p·c + (1 − p)·v/2              (per axis)
//   screen              = (room − ce)·ez + v/2           (translation rounded if pixel snapping)
//
// p = 1 and f = 1 is exactly the camera (Camera2D::viewTransform); p = 0 and f = 0 is
// `screen = room`, independent of the camera. At zoom 1 with the room origin at the top-left of
// the screen every parallax agrees: the room origin is the parallax reference.
//
// The artwork of an entity is transformed in room space before projection: flipped (mirrored
// around its anchor, the position: hotspot, pivot or ground point; an actor by its animation
// only), scaled per axis about the anchor by its effective scale (manual x perspective), then
// rotated clockwise around the anchor. Mirroring and scaling commute; the rotation comes last,
// so a nonuniform scale stretches the artwork along its own axes.

#include "Core/Common/Geometry.h"
#include "Core/Common/Transform2D.h"

namespace schuimm::room {

inline constexpr float minEffectiveZoom = 1.0e-4f;
inline constexpr float maxEffectiveZoom = 1.0e4f;

// A camera as the room sees it. The default is the identity: screen = room.
struct SceneView {
    Extent2D viewport{};
    Vec2 centre{};
    float zoom = 1.0f;
    bool pixelSnap = false;
};

[[nodiscard]] float effectiveZoom(float cameraZoom, float zoomFactor) noexcept;

// room -> screen for an entity with this parallax and zoom factor.
[[nodiscard]] Transform2D sceneProjection(const SceneView& view, Vec2 parallax = {1.0f, 1.0f},
                                          float zoomFactor = 1.0f) noexcept;

// A clockwise rotation by `degrees` around `anchor`.
[[nodiscard]] Transform2D rotationAbout(Vec2 anchor, float degrees) noexcept;

// The axis-aligned bounds of a transformed rectangle (conservative for rotations).
[[nodiscard]] RectF transformedBounds(const Transform2D& transform, const RectF& rectangle) noexcept;

// Component-wise product: a vector in an entity's artwork scaled by its per-axis scale.
[[nodiscard]] constexpr Vec2 scaledBy(Vec2 v, Vec2 scale) noexcept { return {v.x * scale.x, v.y * scale.y}; }

// A rectangle scaled per axis about `anchor` (which stays where it is). Scales are positive.
[[nodiscard]] RectF scaledAbout(RectF rectangle, Vec2 anchor, Vec2 scale) noexcept;

// A rectangle mirrored around `anchor`: horizontally and/or vertically.
[[nodiscard]] RectF mirrored(RectF rectangle, Vec2 anchor, bool x, bool y) noexcept;

} // namespace schuimm::room

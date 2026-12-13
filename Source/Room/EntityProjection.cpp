#include "Room/EntityProjection.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace schuimm::room {

float effectiveZoom(float cameraZoom, float zoomFactor) noexcept
{
    if (zoomFactor == 1.0f) return std::clamp(cameraZoom, minEffectiveZoom, maxEffectiveZoom);
    const double zoom = std::pow(static_cast<double>(cameraZoom), static_cast<double>(zoomFactor));
    if (!std::isfinite(zoom)) return maxEffectiveZoom;
    return std::clamp(static_cast<float>(zoom), minEffectiveZoom, maxEffectiveZoom);
}

Transform2D sceneProjection(const SceneView& view, Vec2 parallax, float zoomFactor) noexcept
{
    const float ez = effectiveZoom(view.zoom, zoomFactor);
    const float halfWidth = static_cast<float>(view.viewport.width) * 0.5f;
    const float halfHeight = static_cast<float>(view.viewport.height) * 0.5f;
    // Written as Camera2D::viewTransform does, so the default projection is bit-identical.
    const float cx = parallax.x == 1.0f ? view.centre.x : parallax.x * view.centre.x + (1.0f - parallax.x) * halfWidth;
    const float cy = parallax.y == 1.0f ? view.centre.y : parallax.y * view.centre.y + (1.0f - parallax.y) * halfHeight;
    float tx = halfWidth - cx * ez;
    float ty = halfHeight - cy * ez;
    if (view.pixelSnap) {
        tx = std::round(tx);
        ty = std::round(ty);
    }
    return Transform2D{ez, 0.0f, 0.0f, ez, tx, ty};
}

Transform2D rotationAbout(Vec2 anchor, float degrees) noexcept
{
    if (degrees == 0.0f) return Transform2D::identity();
    const auto radians = static_cast<float>(static_cast<double>(degrees) * std::numbers::pi / 180.0);
    return Transform2D::translation(anchor) * Transform2D::rotation(radians) * Transform2D::translation(-anchor);
}

RectF transformedBounds(const Transform2D& transform, const RectF& r) noexcept
{
    const Vec2 corners[] = {transform.apply({r.x, r.y}), transform.apply({r.x + r.width, r.y}),
                            transform.apply({r.x + r.width, r.y + r.height}), transform.apply({r.x, r.y + r.height})};
    Vec2 low = corners[0];
    Vec2 high = corners[0];
    for (const Vec2 corner : corners) {
        low = {std::min(low.x, corner.x), std::min(low.y, corner.y)};
        high = {std::max(high.x, corner.x), std::max(high.y, corner.y)};
    }
    return {low.x, low.y, high.x - low.x, high.y - low.y};
}

RectF scaledAbout(RectF rectangle, Vec2 anchor, Vec2 scale) noexcept
{
    if (scale.x == 1.0f && scale.y == 1.0f) return rectangle;
    return {anchor.x + (rectangle.x - anchor.x) * scale.x, anchor.y + (rectangle.y - anchor.y) * scale.y,
            rectangle.width * scale.x, rectangle.height * scale.y};
}

RectF mirrored(RectF rectangle, Vec2 anchor, bool x, bool y) noexcept
{
    if (x) rectangle.x = 2.0f * anchor.x - (rectangle.x + rectangle.width);
    if (y) rectangle.y = 2.0f * anchor.y - (rectangle.y + rectangle.height);
    return rectangle;
}

} // namespace schuimm::room

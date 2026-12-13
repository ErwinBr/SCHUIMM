#pragma once

// Room perspective: the scale map (RoomResource::scaleMap) gives a scale for a ground position. It
// scales actors (their effective scale is manual scale x perspective scale, per axis) and, unless an actor
// opts out, their walking speed; objects and layers that opt in are scaled by it too (Rooms.md,
// "Perspective").
//
// A linear map depends on y only (evaluateScaleMap). A texture map samples a greyscale image
// stretched over the room (EnvironmentMap.h, bilinear): scale = min + grey x (max - min).

#include "Core/Common/Geometry.h"
#include "Room/EnvironmentMap.h"
#include "Room/RoomResource.h"

#include <memory>

namespace schuimm::room {

// Piecewise linear between the points, clamped beyond the first and the last (no extrapolation).
// Increasing and decreasing scales are both fine.
[[nodiscard]] float evaluateScaleMap(const ScaleMap& map, float y) noexcept;

// 1 without a map. For a linear map only.
[[nodiscard]] inline float perspectiveScaleAt(const ScaleMap* map, float y) noexcept
{
    return map == nullptr ? 1.0f : evaluateScaleMap(*map, y);
}

// A room's scale map, ready to evaluate. Cheap to copy; a linear perspective refers to its map,
// which must outlive it (the room's resource), a texture perspective shares its image.
class Perspective {
public:
    enum class Kind { None, Linear, Texture };

    // No map: scale 1 everywhere.
    Perspective() noexcept = default;
    [[nodiscard]] static Perspective linear(const ScaleMap& map) noexcept;
    // `image` is grey (non-null), `room` has positive dimensions, 0 < minScale <= maxScale.
    [[nodiscard]] static Perspective texture(std::shared_ptr<const EnvironmentMap> image, Extent2D room, float minScale,
                                             float maxScale) noexcept;

    [[nodiscard]] Kind kind() const noexcept { return kind_; }
    [[nodiscard]] bool active() const noexcept { return kind_ != Kind::None; }

    // The scale at a ground position (1 without a map).
    [[nodiscard]] float scale(Vec2 position) const noexcept;
    // The same in double precision (what walking integrates; scale() rounds it).
    [[nodiscard]] double exactScale(double x, double y) const noexcept;

    // Linear only: the map.
    [[nodiscard]] const ScaleMap* linearMap() const noexcept { return map_; }
    // Texture only: the image, the room size and the scale range.
    [[nodiscard]] const EnvironmentMap* image() const noexcept { return image_.get(); }
    [[nodiscard]] Extent2D roomSize() const noexcept { return room_; }
    [[nodiscard]] double minScale() const noexcept { return minScale_; }
    [[nodiscard]] double maxScale() const noexcept { return maxScale_; }

private:
    Kind kind_ = Kind::None;
    const ScaleMap* map_ = nullptr;
    std::shared_ptr<const EnvironmentMap> image_;
    Extent2D room_{};
    double minScale_ = 1.0;
    double maxScale_ = 1.0;
};

} // namespace schuimm::room

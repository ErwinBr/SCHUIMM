#include "Room/Perspective.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace schuimm::room {

float evaluateScaleMap(const ScaleMap& map, float y) noexcept
{
    const auto& points = map.points;
    if (points.empty()) return 1.0f;
    if (!(y > points.front().y)) return points.front().scale; // Also NaN.
    if (!(y < points.back().y)) return points.back().scale;
    // The first point below y: points[i - 1].y <= y < points[i].y.
    const auto next = std::upper_bound(points.begin(), points.end(), y,
                                       [](float value, const ScalePoint& point) { return value < point.y; });
    const ScalePoint& b = *next;
    const ScalePoint& a = *(next - 1);
    const double t = (static_cast<double>(y) - static_cast<double>(a.y)) / (static_cast<double>(b.y) - static_cast<double>(a.y));
    return static_cast<float>(static_cast<double>(a.scale) + (static_cast<double>(b.scale) - static_cast<double>(a.scale)) * t);
}

Perspective Perspective::linear(const ScaleMap& map) noexcept
{
    Perspective perspective;
    perspective.kind_ = Kind::Linear;
    perspective.map_ = &map;
    return perspective;
}

Perspective Perspective::texture(std::shared_ptr<const EnvironmentMap> image, Extent2D room, float minScale,
                                 float maxScale) noexcept
{
    Perspective perspective;
    perspective.kind_ = Kind::Texture;
    perspective.image_ = std::move(image);
    perspective.room_ = room;
    perspective.minScale_ = static_cast<double>(minScale);
    perspective.maxScale_ = static_cast<double>(maxScale);
    return perspective;
}

double Perspective::exactScale(double x, double y) const noexcept
{
    switch (kind_) {
    case Kind::None: return 1.0;
    case Kind::Linear: return static_cast<double>(evaluateScaleMap(*map_, static_cast<float>(y)));
    case Kind::Texture: break;
    }
    const Extent2D size = image_->size();
    const auto axis = [](double position, double extent, int texels) {
        const double t = std::clamp(mapTexelCoordinate(position, extent, texels), 0.0, static_cast<double>(texels - 1));
        const double first = std::floor(t);
        const int index = static_cast<int>(first);
        return std::pair{std::pair{index, std::min(index + 1, texels - 1)}, t - first};
    };
    const auto [columns, u] = axis(x, static_cast<double>(room_.width), size.width);
    const auto [rows, v] = axis(y, static_cast<double>(room_.height), size.height);
    const auto texels = image_->texels();
    const auto at = [&](int column, int row) {
        return static_cast<double>(texels[static_cast<std::size_t>(row) * static_cast<std::size_t>(size.width) +
                                          static_cast<std::size_t>(column)]) / 255.0;
    };
    const double top = at(columns.first, rows.first) * (1.0 - u) + at(columns.second, rows.first) * u;
    const double bottom = at(columns.first, rows.second) * (1.0 - u) + at(columns.second, rows.second) * u;
    const double grey = top * (1.0 - v) + bottom * v;
    return minScale_ + grey * (maxScale_ - minScale_);
}

float Perspective::scale(Vec2 position) const noexcept
{
    switch (kind_) {
    case Kind::None: return 1.0f;
    case Kind::Linear: return evaluateScaleMap(*map_, position.y);
    case Kind::Texture: break;
    }
    return static_cast<float>(exactScale(static_cast<double>(position.x), static_cast<double>(position.y)));
}

} // namespace schuimm::room

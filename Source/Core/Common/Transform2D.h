#pragma once

#include "Core/Common/Geometry.h"

#include <cmath>
#include <limits>
#include <optional>

namespace schuimm {

// 2D affine transformation (2x3 matrix), mapping a point p to
//
//   | a  c  tx |   | p.x |
//   | b  d  ty | * | p.y |
//                  |  1  |
//
// The engine's 2D coordinate systems have y pointing down, so a positive rotation angle turns
// clockwise on screen. Composition reads right to left, as with matrices:
// (outer * inner).apply(p) == outer.apply(inner.apply(p)).
struct Transform2D {
    float a = 1.0f;
    float b = 0.0f;
    float c = 0.0f;
    float d = 1.0f;
    float tx = 0.0f;
    float ty = 0.0f;

    [[nodiscard]] static constexpr Transform2D identity() noexcept { return {}; }
    [[nodiscard]] static constexpr Transform2D translation(Vec2 offset) noexcept
    {
        return {1.0f, 0.0f, 0.0f, 1.0f, offset.x, offset.y};
    }
    [[nodiscard]] static constexpr Transform2D scaling(float sx, float sy) noexcept
    {
        return {sx, 0.0f, 0.0f, sy, 0.0f, 0.0f};
    }
    [[nodiscard]] static Transform2D rotation(float radians) noexcept
    {
        const float cs = std::cos(radians);
        const float sn = std::sin(radians);
        return {cs, sn, -sn, cs, 0.0f, 0.0f};
    }

    // Transforms a point (translation applies).
    [[nodiscard]] constexpr Vec2 apply(Vec2 p) const noexcept { return {a * p.x + c * p.y + tx, b * p.x + d * p.y + ty}; }
    // Transforms a point in double precision, or nullopt if the result is not a finite float. A
    // representable transformation can still overflow on a point: the inverse of a nearly singular
    // one has huge coefficients whose products overflow a float, or cancel to NaN. Picking uses
    // this for every point it maps back into artwork.
    [[nodiscard]] std::optional<Vec2> applyChecked(Vec2 p) const noexcept
    {
        const auto wide = [](float v) { return static_cast<double>(v); };
        const double x = wide(a) * wide(p.x) + wide(c) * wide(p.y) + wide(tx);
        const double y = wide(b) * wide(p.x) + wide(d) * wide(p.y) + wide(ty);
        constexpr double largest = static_cast<double>(std::numeric_limits<float>::max());
        if (!std::isfinite(x) || !std::isfinite(y) || std::fabs(x) > largest || std::fabs(y) > largest) {
            return std::nullopt;
        }
        return Vec2{static_cast<float>(x), static_cast<float>(y)};
    }
    // Transforms a direction or size (translation does not apply).
    [[nodiscard]] constexpr Vec2 applyVector(Vec2 v) const noexcept { return {a * v.x + c * v.y, b * v.x + d * v.y}; }

    [[nodiscard]] constexpr float determinant() const noexcept { return a * d - b * c; }

    // The inverse transformation, or nullopt if there is none that can be represented: the matrix
    // is singular (e.g. zero scale), a coefficient is not finite, or an inverse coefficient does
    // not fit a finite float (a determinant so small that its reciprocal overflows). Computed in
    // double, so an ordinary transformation's inverse is as exact as a float allows.
    [[nodiscard]] std::optional<Transform2D> inverse() const noexcept
    {
        const auto wide = [](float v) { return static_cast<double>(v); };
        const double da = wide(a), db = wide(b), dc = wide(c), dd = wide(d), dtx = wide(tx), dty = wide(ty);
        const double det = da * dd - db * dc;
        if (det == 0.0 || !std::isfinite(det)) return std::nullopt;
        const double ia = dd / det;
        const double ib = -db / det;
        const double ic = -dc / det;
        const double id = da / det;
        const double itx = -(ia * dtx + ic * dty);
        const double ity = -(ib * dtx + id * dty);
        constexpr double largest = static_cast<double>(std::numeric_limits<float>::max());
        for (const double value : {ia, ib, ic, id, itx, ity}) {
            if (!std::isfinite(value) || std::fabs(value) > largest) return std::nullopt;
        }
        return Transform2D{static_cast<float>(ia), static_cast<float>(ib), static_cast<float>(ic),
                           static_cast<float>(id), static_cast<float>(itx), static_cast<float>(ity)};
    }

    // Whether every coefficient is finite.
    [[nodiscard]] bool isFinite() const noexcept
    {
        return std::isfinite(a) && std::isfinite(b) && std::isfinite(c) && std::isfinite(d) && std::isfinite(tx) &&
               std::isfinite(ty);
    }

    friend constexpr Transform2D operator*(const Transform2D& outer, const Transform2D& inner) noexcept
    {
        return {outer.a * inner.a + outer.c * inner.b,
                outer.b * inner.a + outer.d * inner.b,
                outer.a * inner.c + outer.c * inner.d,
                outer.b * inner.c + outer.d * inner.d,
                outer.a * inner.tx + outer.c * inner.ty + outer.tx,
                outer.b * inner.tx + outer.d * inner.ty + outer.ty};
    }

    friend constexpr bool operator==(const Transform2D&, const Transform2D&) noexcept = default;
};

[[nodiscard]] inline bool approxEqual(const Transform2D& x, const Transform2D& y, float tolerance = 1e-5f) noexcept
{
    return std::fabs(x.a - y.a) <= tolerance && std::fabs(x.b - y.b) <= tolerance && std::fabs(x.c - y.c) <= tolerance &&
           std::fabs(x.d - y.d) <= tolerance && std::fabs(x.tx - y.tx) <= tolerance && std::fabs(x.ty - y.ty) <= tolerance;
}

} // namespace schuimm

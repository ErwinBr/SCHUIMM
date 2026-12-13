#include "Room/EntityAppearance.h"

#include "Core/Common/StringBuilder.h"

#include <cmath>

namespace schuimm::room {

Status checkParallax(Vec2 parallax)
{
    const auto valid = [](float value) { return std::isfinite(value) && std::fabs(value) <= maxParallax; };
    if (!valid(parallax.x) || !valid(parallax.y)) {
        return makeError(ErrorCode::InvalidArgument, "the parallax must be finite, from -4 to 4 on each axis");
    }
    return {};
}

Status checkZoomFactor(float factor)
{
    if (!std::isfinite(factor) || factor < 0.0f || factor > maxZoomFactor) {
        return makeError(ErrorCode::InvalidArgument, "the zoom factor must be finite, from 0 to 4");
    }
    return {};
}

Status checkOpacity(float opacity)
{
    if (!std::isfinite(opacity) || opacity < 0.0f || opacity > 1.0f) {
        return makeError(ErrorCode::InvalidArgument, "the opacity must be from 0 to 1");
    }
    return {};
}

Status checkTint(std::uint32_t tint)
{
    if ((tint & 0xFFu) != 0xFFu) {
        return makeError(ErrorCode::InvalidArgument, "a tint is an opaque colour (\"#RRGGBB\"): use the opacity for transparency");
    }
    return {};
}

Status checkScale(Vec2 scale)
{
    const auto valid = [](float value) {
        return std::isfinite(value) && static_cast<double>(value) >= minManualScale && static_cast<double>(value) <= maxManualScale;
    };
    if (!valid(scale.x) || !valid(scale.y)) {
        return makeError(ErrorCode::InvalidArgument, "the scale must be from 0.001 to 1000 on each axis (flip instead of a negative scale)");
    }
    return {};
}

Result<float> normalizeRotation(float degrees)
{
    if (!std::isfinite(degrees) || std::fabs(degrees) > maxRotation) {
        return makeError(ErrorCode::InvalidArgument, "the rotation must be finite, within ±1048576 degrees");
    }
    double angle = std::fmod(static_cast<double>(degrees), 360.0);
    if (angle < 0.0) angle += 360.0;
    auto result = static_cast<float>(angle);
    if (result >= 360.0f) result = 0.0f;
    return result + 0.0f; // No negative zero.
}

Status checkAppearance(const Appearance& a, AppearanceCapabilities allowed, std::string_view what)
{
    const auto fail = [what](std::string_view problem) {
        return makeError(ErrorCode::InvalidData, concat(what, ": ", problem));
    };
    if (auto s = checkParallax(a.parallax); !s) return fail(s.error().message);
    if (auto s = checkZoomFactor(a.zoomFactor); !s) return fail(s.error().message);
    if (auto s = checkOpacity(a.opacity); !s) return fail(s.error().message);
    if (auto s = checkTint(a.tint); !s) return fail(s.error().message);
    if (auto s = checkScale(a.scale); !s) return fail(s.error().message);
    if (!std::isfinite(a.rotation) || a.rotation < 0.0f || a.rotation >= 360.0f) {
        return fail("the rotation is not normalized");
    }
    if (!allowed.projection && !a.defaultProjection()) return fail("it has no parallax or zoom factor");
    if (!allowed.rotation && a.rotation != 0.0f) return fail("it cannot be rotated");
    if (!allowed.flip && (a.flipX || a.flipY)) return fail("it cannot be flipped");
    return {};
}

} // namespace schuimm::room

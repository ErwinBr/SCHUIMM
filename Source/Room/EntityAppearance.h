#pragma once

// How a room or interface entity's artwork is shown, apart from its artwork and position
// (Rooms.md, "Projection and appearance"): its projection (parallax, zoom factor; room entities),
// its colour (opacity, tint; every entity), and its artwork transform (the manual X/Y scale:
// every entity; rotation: actors, objects and layers; flipping: objects and layers). One
// representation for actors, objects, layers and items; which fields an entity may change is its
// capability (AppearanceCapabilities). Changing appearance never moves
// the entity's logical position, interaction position or depth line.

#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"

#include <cstdint>
#include <string_view>

namespace schuimm::room {

inline constexpr float maxParallax = 4.0f;     // Per axis, either sign.
inline constexpr float maxZoomFactor = 4.0f;   // From 0 (ignores camera zoom).
inline constexpr float maxRotation = 1048576.0f; // Degrees, either sign, before normalizing.
inline constexpr std::uint32_t whiteTint = 0xFFFFFFFFu;
inline constexpr double minManualScale = 0.001; // Per axis: a manual scale is finite and positive.
inline constexpr double maxManualScale = 1000.0;

struct Appearance {
    Vec2 parallax{1.0f, 1.0f};
    float zoomFactor = 1.0f;
    float opacity = 1.0f;
    std::uint32_t tint = whiteTint; // 0xRRGGBBFF: opaque, multiplies the artwork's colour.
    Vec2 scale{1.0f, 1.0f};         // The manual scale, per axis (the effective scale adds perspective).
    float rotation = 0.0f;          // Degrees clockwise, in [0, 360).
    bool flipX = false;
    bool flipY = false;

    [[nodiscard]] bool defaultProjection() const noexcept
    {
        return parallax.x == 1.0f && parallax.y == 1.0f && zoomFactor == 1.0f;
    }
    friend bool operator==(const Appearance&, const Appearance&) noexcept = default;
};

// What an entity's appearance may differ from the default in. Opacity and tint: always.
struct AppearanceCapabilities {
    bool projection = false; // Parallax and zoom factor: room actors, objects and layers.
    bool rotation = false;   // Objects and layers.
    bool flip = false;       // Objects (not text objects) and layers.
};

// Each check names the property in its message (InvalidArgument).
[[nodiscard]] Status checkParallax(Vec2 parallax);
[[nodiscard]] Status checkZoomFactor(float factor);
[[nodiscard]] Status checkOpacity(float opacity);
// A tint is an opaque colour code: "#RRGGBB" (opacity is its own property).
[[nodiscard]] Status checkTint(std::uint32_t tint);
// Each axis finite, from minManualScale to maxManualScale (no zero, negative or flipping scale).
[[nodiscard]] Status checkScale(Vec2 scale);
// An angle in degrees, normalized to [0, 360); nonfinite or beyond ±maxRotation: InvalidArgument.
[[nodiscard]] Result<float> normalizeRotation(float degrees);

// The whole appearance: every value valid and normalized, and every field outside `allowed`
// at its default. InvalidData naming `what` (a captured state that cannot be applied).
[[nodiscard]] Status checkAppearance(const Appearance& appearance, AppearanceCapabilities allowed, std::string_view what);

} // namespace schuimm::room

#pragma once

// Animated entity properties (Adventure.md, "Animated properties"): timed operations that change
// one property of one entity or interface over a duration with an easing (move_to, rotate,
// scale_to, fade_to, tint_to, and an interface's fade_in and fade_out). Each entity
// has at most one operation per property; it lives in AdventureContext, advances once per update
// (AdventureContext::updatePropertyOperations) and ends through the usual record, deliver,
// execute steps. The value at any time follows from the start, the destination and the eased
// elapsed fraction of the duration (never from the previous frame), so frame rates do not change
// where an operation goes, and a restored operation goes on along the same curve.

#include "Core/Common/Easing.h"
#include "Core/Common/Geometry.h"
#include "Script/Runtime/Completion.h"
#include "Script/Runtime/Value.h"

#include <cstdint>
#include <string_view>
#include <variant>

namespace schuimm::adventure {

enum class AnimatedProperty : std::uint8_t { Position, Rotation, Scale, Opacity, Tint };
inline constexpr std::uint8_t animatedPropertyCount = 5;
[[nodiscard]] std::string_view animatedPropertyName(AnimatedProperty property) noexcept;

// The longest operation (seconds), like the camera's.
inline constexpr double maxOperationSeconds = 3600.0;

// The endpoints of a change: two vectors (position, scale); an unwrapped start angle and a signed
// displacement (rotation); two levels (opacity); two colours (tint).
struct VectorChange {
    Vec2 start;
    Vec2 destination;
};
struct AngleChange {
    double start = 0.0;
    double displacement = 0.0;
};
struct LevelChange {
    float start = 0.0f;
    float destination = 0.0f;
};
struct ColorChange {
    std::uint32_t start = 0;
    std::uint32_t destination = 0;
};
using PropertyChange = std::variant<VectorChange, AngleChange, LevelChange, ColorChange>;

// Whether `change` holds the kind of endpoints `property` has.
[[nodiscard]] bool changeFits(AnimatedProperty property, const PropertyChange& change) noexcept;

// The value at this elapsed time; exactly the destination once the time is up.
[[nodiscard]] Vec2 vectorAt(const VectorChange& change, double elapsed, double duration, Easing easing) noexcept;
// The normalized rotation (0 up to 360) of the unwrapped angle start + displacement · progress.
[[nodiscard]] float rotationAt(const AngleChange& change, double elapsed, double duration, Easing easing) noexcept;
[[nodiscard]] float levelAt(const LevelChange& change, double elapsed, double duration, Easing easing) noexcept;
// Each RGBA channel rounded from its endpoints (never from the previous colour).
[[nodiscard]] std::uint32_t colorAt(const ColorChange& change, double elapsed, double duration, Easing easing) noexcept;

struct PropertyOperation {
    script::Value target;    // A typed reference: an actor, object, layer, item or interface.
    bool persistent = false; // An interface's, its objects' and layers', or an item's: outlives the room.
    AnimatedProperty property = AnimatedProperty::Position;
    PropertyChange change;
    double duration = 0.0; // Positive (a zero-duration request applies at once and has no operation).
    double elapsed = 0.0;  // Below the duration while the operation exists.
    Easing easing = Easing::Linear;
    script::CompletionRef token; // The waiting caller's.
    bool hideOnCompletion = false; // An interface's fade_out(): hidden when it completes.
};

} // namespace schuimm::adventure

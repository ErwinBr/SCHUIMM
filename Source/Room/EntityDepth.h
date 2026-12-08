#pragma once

// The depth of a room entity (Rooms.md, "Depth"), one representation for actors, objects and
// layers:
//
//   * automatic (no value): the depth is the ground y, `position.y`, and follows every move;
//   * without a depth line, a value is an absolute depth: moving keeps it;
//   * with a depth line, a value is the reference depth's offset from `position.y`, so moving
//     translates the boundary, and the line's points (local, immutable) never change.
//
// So the reference depth is `y + offset` with a line and `value` (or `y`) without; set_depth(d)
// stores `d − y` or `d`. A supplied depth is within ±maxEntityDepth; a line's reference can
// then move further with its entity (up to ±maxDerivedDepth).

#include "Core/Common/Error.h"
#include "Core/Common/StringBuilder.h"

#include <cmath>
#include <optional>
#include <string_view>

namespace schuimm::room {

// The largest depth a script or resource may supply, as for coordinates (maxActorCoordinate).
inline constexpr float maxEntityDepth = 1048576.0f;
// What a depth line's stored offset and reference can reach: a supplied depth minus a legal y,
// then moved to another legal y. Every state the engine produces stays restorable.
inline constexpr float maxDepthLineOffset = 2.0f * maxEntityDepth;
inline constexpr float maxDerivedDepth = 3.0f * maxEntityDepth;

class EntityDepth {
public:
    EntityDepth() = default;

    // The authored depth of an entity at `y` (its authored position).
    [[nodiscard]] static EntityDepth authored(std::optional<float> depth, bool line, float y) noexcept
    {
        EntityDepth result;
        if (depth) result.value_ = line ? *depth - y : *depth;
        return result;
    }

    // The depth used for sorting: the reference depth of a line.
    [[nodiscard]] float reference(bool line, float y) const noexcept
    {
        return line ? y + value_.value_or(0.0f) : value_.value_or(y);
    }

    // InvalidArgument (unchanged) for a non-finite depth or one beyond maxEntityDepth.
    [[nodiscard]] Status set(float depth, bool line, float y, std::string_view what)
    {
        if (!std::isfinite(depth) || std::fabs(depth) > maxEntityDepth) {
            return makeError(ErrorCode::InvalidArgument, concat(what, ": the depth ", depth, " must be finite and within ",
                                                                static_cast<double>(maxEntityDepth)));
        }
        value_ = line ? depth - y : depth;
        return {};
    }

    // Session snapshots: the stored value, as described above.
    [[nodiscard]] std::optional<float> state() const noexcept { return value_; }
    // Without a line the stored depth is a supplied one; with a line, the offset and the reference
    // it gives at `y` are within what supplying and moving can produce.
    [[nodiscard]] static bool valid(std::optional<float> state, bool line, float y) noexcept
    {
        if (!state) return true;
        if (!std::isfinite(*state)) return false;
        if (!line) return std::fabs(*state) <= maxEntityDepth;
        const float reference = y + *state;
        return std::fabs(*state) <= maxDepthLineOffset && std::isfinite(reference) && std::fabs(reference) <= maxDerivedDepth;
    }
    void restore(std::optional<float> state) noexcept { value_ = state; }

    friend bool operator==(const EntityDepth&, const EntityDepth&) = default;

private:
    std::optional<float> value_;
};

} // namespace schuimm::room

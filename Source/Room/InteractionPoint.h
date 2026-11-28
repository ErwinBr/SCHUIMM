#pragma once

#include "Core/Common/Geometry.h"
#include "Room/Facing.h"

#include <optional>

namespace schuimm::room {

struct InteractionPoint {
    std::optional<Vec2> offset;
    std::optional<Facing> direction; // The approaching actor's final facing.

    friend bool operator==(const InteractionPoint&, const InteractionPoint&) = default;
};

} // namespace schuimm::room

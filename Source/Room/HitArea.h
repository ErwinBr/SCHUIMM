#pragma once

#include "Core/Common/Geometry.h"

#include <variant>
#include <vector>

namespace schuimm::room {

// Entity-local geometry, measured from an object's origin or an actor's ground point.
using HitArea = std::variant<RectF, std::vector<Vec2>>;

} // namespace schuimm::room

#pragma once

// Following a path: the per-actor movement state and its time-based advance. Part of an
// ActorInstance (which applies the position and chooses facing and animation); paths come from
// the room's NavigationMap. Pure state and arithmetic: no navigation queries, no animation.
//
// Timing: advance(seconds) moves along the path at `speed` room pixels per second, times the
// room's perspective scale at the actor's ground position when a perspective is given:
// - A linear scale map is piecewise linear in y, so the scale is linear in the distance travelled
//   within each piece of a segment between two control-point y values, s(l) = s0 + k l, and the
//   motion is integrated exactly there:
//       time to travel L:          ln(1 + k L / s0) / (v k)      (L / (v s0) when k ~ 0)
//       distance travelled in T:   s0 (exp(v k T) - 1) / k       (v s0 T when k ~ 0)
// - A texture scale map is bilinear between texel centres, so each segment is cut where it
//   crosses a texel line on either axis; within a piece the scale is exactly quadratic in the
//   distance, the time has a closed form (ActorMovement.cpp, TextureTravel) and the distance
//   reached is solved on it by bracketed Newton iteration, exact to double precision. Only the
//   pieces walked in an update are visited.
// Either way the result does not depend on how the time is split into updates, up to rounding
// (a relative 1e-9 over the full scale range of 0.001 to 1000). Time left over at a
// waypoint carries on to the next segment; the final waypoint is reached exactly. The position is
// recomputed from the segment start and the distance travelled (double), so errors do not
// accumulate.

#include "Core/Common/Geometry.h"
#include "Room/Perspective.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace schuimm::room {

// Identifies one walk request (non-zero, unique in the process), so that code waiting for a walk
// can tell its own completion from a replacement or cancellation.
using MovementRequestId = std::uint64_t;

enum class MovementStatus {
    Idle,      // Never asked to walk.
    Moving,
    Completed, // The last request reached its (resolved) destination.
    Cancelled, // The last request was stopped, replaced by an explicit change, or the actor was moved.
};

[[nodiscard]] const char* movementStatusName(MovementStatus status) noexcept;

// How a request's path was made: through the room's navigation (walk_to), or as one straight line
// that ignores it (force_walk_to). A forced walk is never replanned.
enum class MovementMode {
    Navigated,
    Forced,
};

struct MovementState {
    MovementStatus status = MovementStatus::Idle;
    MovementRequestId request = 0; // Of the last accepted request; 0 before the first.
    Vec2 requested;                // Where the request asked to go.
    Vec2 resolved;                 // Where it goes (DestinationPolicy applied).
    std::vector<Vec2> path;        // Waypoints from the start position to `resolved`.
    std::size_t nextWaypoint = 0;  // While moving: the waypoint being walked to (path[nextWaypoint]).
    double travelled = 0.0;        // While moving: distance from path[nextWaypoint - 1].
    MovementMode mode = MovementMode::Navigated; // Of the last accepted request.
};

class MovementController {
public:
    [[nodiscard]] const MovementState& state() const noexcept { return state_; }
    [[nodiscard]] bool isMoving() const noexcept { return state_.status == MovementStatus::Moving; }

    // Starts following `path` (at least two points; consecutive points may coincide).
    void start(MovementRequestId request, Vec2 requested, Vec2 resolved, std::vector<Vec2> path,
               MovementMode mode = MovementMode::Navigated);
    // Updates the requested point when it projects to the current route's destination.
    void updateRequestedDestination(Vec2 requested) noexcept { state_.requested = requested; }
    // A request that needed no walking.
    void completeImmediately(MovementRequestId request, Vec2 requested, Vec2 resolved,
                             MovementMode mode = MovementMode::Navigated);
    // Moving -> Cancelled, keeping the segment and the distance travelled (position() stays where
    // the walk stopped); no effect otherwise.
    void cancel() noexcept;

    // The direction of the segment being walked ({0, 0} when not moving).
    [[nodiscard]] Vec2 segmentDirection() const noexcept;

    struct Step {
        Vec2 position;
        bool segmentChanged = false; // A waypoint was passed.
        bool arrived = false;        // The destination was reached (status is now Completed).
        // The direction of the last (non-degenerate) segment walked during this advance, the
        // final one included: on arrival it gives the facing to keep, whatever the update rate.
        std::optional<Vec2> lastDirection;
    };
    // Advances a moving controller by `seconds` (no effect when not moving or for seconds <= 0).
    // `speed` > 0 in room pixels per second; `perspective` (may be null) scales it.
    Step advance(double seconds, double speed, const Perspective* perspective);

    // Session snapshots: replaces the state as it was captured (checked by the actor first).
    void restore(MovementState state) { state_ = std::move(state); }
    // Whether `state` is one a controller can be in (session snapshots check every restored walk):
    // - always: known status and mode; finite points within `maxCoordinate`; travelled >= 0;
    // - Idle: the default state (no request, no path, Navigated);
    // - otherwise a request; a forced one has requested == resolved;
    // - Moving and Cancelled: at least two points, the last at `resolved`;
    //   1 <= nextWaypoint < path.size(); travelled within that segment; forced: two points;
    // - Completed: travelled 0 and either {resolved} with nextWaypoint 0 (completed at once) or
    //   the walked path (nextWaypoint == path.size(), the last point at `resolved`; forced: two).
    // A valid state can be advanced: no index outside the path. (The actor checks its position.)
    [[nodiscard]] static bool valid(const MovementState& state, float maxCoordinate) noexcept;

    // Where the walk is: on its current segment while moving or after a cancel, the resolved
    // destination once completed, {0, 0} before any request.
    [[nodiscard]] Vec2 position() const noexcept;

private:
    MovementState state_;
};

[[nodiscard]] MovementRequestId allocateMovementRequest() noexcept;

} // namespace schuimm::room

#include "Room/ActorMovement.h"

#include "Core/Common/GeometryPredicates.h"
#include "Room/Perspective.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <utility>

namespace schuimm::room {

namespace {

// |k L / s0| below this: the scale is treated as constant over the piece.
constexpr double linearThreshold = 1e-9;

struct Travel {
    double time = 0.0;     // Time used.
    double distance = 0.0; // New distance along the segment.
};

// Linear map: the scale is linear in the distance within each piece of the segment between two
// control-point y values, and the motion is integrated exactly (ActorMovement.h).
Travel travelLinear(Vec2 a, Vec2 b, double length, double startDistance, double seconds, double speed,
                    const ScaleMap& map)
{
    const auto ay = static_cast<double>(a.y);
    const double dy = static_cast<double>(b.y) - ay;
    const auto yAt = [&](double l) { return static_cast<float>(ay + dy * l / length); };
    // Piece boundaries: where the segment crosses a control point's y, after startDistance.
    std::vector<double> cuts;
    if (dy != 0.0) {
        for (const ScalePoint& point : map.points) {
            const double l = (static_cast<double>(point.y) - ay) * length / dy;
            if (l > startDistance && l < length) cuts.push_back(l);
        }
        std::sort(cuts.begin(), cuts.end());
    }
    cuts.push_back(length);

    double used = 0.0;
    double at = startDistance;
    for (const double end : cuts) {
        const double pieceLength = end - at;
        if (pieceLength <= 0.0) continue;
        const auto s0 = static_cast<double>(evaluateScaleMap(map, yAt(at)));
        const auto s1 = static_cast<double>(evaluateScaleMap(map, yAt(end)));
        const double k = (s1 - s0) / pieceLength;
        const double left = seconds - used;
        const bool linear = std::fabs(k * pieceLength / s0) < linearThreshold;
        const double pieceTime = linear ? pieceLength / (speed * s0) : std::log1p(k * pieceLength / s0) / (speed * k);
        if (pieceTime <= left) {
            used += pieceTime;
            at = end;
            continue;
        }
        const double moved = linear ? speed * s0 * left : s0 * std::expm1(speed * k * left) / k;
        return {seconds, std::min(end, at + std::max(0.0, moved))};
    }
    return {used, length};
}

// Texture map: each segment is cut where either texel coordinate crosses a texel line (or the
// clamped edge), so within a piece the bilinear scale along the line is exactly a quadratic in the
// distance, s(l) = s0 + b l + c l^2 (positive: the scale map's minimum is above zero). The time to
// walk t into a piece, T(t) = integral of 1 / (v s), has a closed form; the distance reached when
// time runs out inside a piece is solved on it by a bracketed Newton iteration.
class TextureTravel {
public:
    TextureTravel(const Perspective& perspective, Vec2 a, Vec2 b, double length, double speed)
        : perspective_(perspective)
        , ax_(static_cast<double>(a.x))
        , ay_(static_cast<double>(a.y))
        , dx_((static_cast<double>(b.x) - ax_) / length)
        , dy_((static_cast<double>(b.y) - ay_) / length)
        , length_(length)
        , speed_(speed)
    {
        const Extent2D image = perspective.image()->size();
        const Extent2D room = perspective.roomSize();
        axes_[0] = axis(ax_, dx_, static_cast<double>(room.width), image.width);
        axes_[1] = axis(ay_, dy_, static_cast<double>(room.height), image.height);
    }

    Travel run(double startDistance, double seconds) const
    {
        double used = 0.0;
        double at = startDistance;
        // Each piece ends at a texel line or the segment end: at most width + height + 1 pieces.
        while (at < length_) {
            const double end = nextCut(at);
            const Quadratic piece = fit(at, end);
            const double left = seconds - used;
            const double pieceTime = piece.time(end - at) / speed_;
            if (pieceTime <= left) {
                used += pieceTime;
                at = end;
                continue;
            }
            return {seconds, std::min(end, at + distanceIn(piece, end - at, left))};
        }
        return {used, length_};
    }

private:
    // The texel coordinate along one axis is origin + rate * l; it matters only within [0, last].
    struct Axis {
        double origin = 0.0;
        double rate = 0.0;
        double last = 0.0;
    };

    // The scale over a piece, s(t) = s0 + b t + c t^2 for t from the piece's start.
    struct Quadratic {
        double s0 = 1.0;
        double b = 0.0;
        double c = 0.0;

        [[nodiscard]] double at(double t) const { return s0 + (b + c * t) * t; }

        // The integral of 1 / s from 0 to t (t >= 0), in a form that is exact for constant,
        // linear and quadratic s alike and does not cancel. With D = b^2 - 4 s0 c and
        // den = 2 s0 + b t, den^2 - D t^2 = 4 s0 s(t) > 0:
        //   D > 0:  ln((den + u t) / (den - u t)) / u,   u = sqrt(D), den - u t = 4 s0 s / (den + u t)
        //   D < 0:  2 atan2(w t, den) / w,               w = sqrt(-D)
        //   D = 0:  2 t / den
        // (c = 0 gives ln(1 + b t / s0) / b; b = c = 0 gives t / s0.)
        [[nodiscard]] double time(double t) const
        {
            if (!(t > 0.0)) return 0.0;
            const double d = b * b - 4.0 * s0 * c;
            const double den = 2.0 * s0 + b * t;
            if (d > 0.0) {
                const double u = std::sqrt(d);
                const double plus = den + u * t;
                const double minus = 4.0 * s0 * std::max(at(t), 0.0) / plus;
                const double x = 2.0 * u * t / minus;
                if (std::isfinite(x) && u * t > 0.0) return std::log1p(x) / u;
            } else if (d < 0.0) {
                const double w = std::sqrt(-d);
                if (w * t > 0.0) return 2.0 * std::atan2(w * t, den) / w;
            }
            return 2.0 * t / den;
        }
    };

    static Axis axis(double start, double direction, double extent, int texels)
    {
        const double origin = mapTexelCoordinate(start, extent, texels);
        return {origin, direction / extent * static_cast<double>(texels), static_cast<double>(texels - 1)};
    }

    // The first distance after `at` where an axis crosses a texel line in [0, last], else length.
    double nextCut(double at) const
    {
        double cut = length_;
        for (const Axis& axis : axes_) {
            if (axis.rate == 0.0) continue;
            const double t = axis.origin + axis.rate * at;
            double line = 0.0;
            if (axis.rate > 0.0) {
                if (t >= axis.last) continue;
                line = t < 0.0 ? 0.0 : std::floor(t) + 1.0;
            } else {
                if (t <= 0.0) continue;
                line = t > axis.last ? axis.last : std::ceil(t) - 1.0;
            }
            double l = (line - axis.origin) / axis.rate;
            // Rounding may put the crossing at or before `at`: take the following line.
            if (!(l > at)) {
                line += axis.rate > 0.0 ? 1.0 : -1.0;
                if (line < 0.0 || line > axis.last) continue;
                l = (line - axis.origin) / axis.rate;
                if (!(l > at)) continue;
            }
            cut = std::min(cut, l);
        }
        return cut;
    }

    double scaleAt(double l) const { return perspective_.exactScale(ax_ + dx_ * l, ay_ + dy_ * l); }

    // The piece's quadratic from three exact samples (start, middle, end). The rounding of c
    // changes the time by a relative error of about eps * s_max / s_min (1e-10 at the full
    // scale range of 0.001 to 1000).
    Quadratic fit(double l0, double l1) const
    {
        const double length = l1 - l0;
        const double s0 = scaleAt(l0);
        if (!(length > 0.0)) return {s0, 0.0, 0.0};
        const double half = scaleAt(l0 + 0.5 * length);
        const double s1 = scaleAt(l1);
        return {s0, (4.0 * half - 3.0 * s0 - s1) / length, 2.0 * (s1 + s0 - 2.0 * half) / (length * length)};
    }

    // The distance d in [0, length] walked into `piece` in `seconds` (less than the piece's time):
    // the root of time(d) / v = seconds. Newton steps (d time / d t = 1 / s) inside a bracket that
    // always holds the root; a step that leaves the bracket, or two rounds that do not halve it,
    // bisect instead. So the bracket at least halves every two rounds and, if the tolerance is
    // not met first, is below length * 2^-60 after the last round: the answer is exact to double
    // precision, never an unchecked estimate.
    double distanceIn(const Quadratic& piece, double length, double seconds) const
    {
        const double target = seconds * speed_;
        double low = 0.0;
        double high = length;
        double d = std::clamp(target * piece.s0, low, high);
        double checkpoint = high - low; // The bracket two rounds ago.
        for (int i = 0; i < maxIterations; ++i) {
            const double error = piece.time(d) - target;
            if (std::fabs(error) <= 4.0 * epsilon * target) break;
            if (error > 0.0) {
                high = d;
            } else {
                low = d;
            }
            if (!(high - low > epsilon * length)) {
                d = 0.5 * (low + high);
                break;
            }
            double next = d - error * piece.at(d);
            const bool slow = i % 2 == 1 && high - low > 0.5 * checkpoint;
            if (i % 2 == 1) checkpoint = high - low;
            if (slow || !(next > low && next < high)) next = 0.5 * (low + high);
            if (next == d) break;
            d = next;
        }
        return std::clamp(d, 0.0, length);
    }

    static constexpr int maxIterations = 128;
    static constexpr double epsilon = 2.220446049250313e-16;

    const Perspective& perspective_;
    double ax_;
    double ay_;
    double dx_;
    double dy_;
    double length_;
    double speed_;
    Axis axes_[2];
};

// Moves from `startDistance` along segment a -> b (length `length`) for at most `seconds`.
Travel travelAlong(Vec2 a, Vec2 b, double length, double startDistance, double seconds, double speed,
                   const Perspective* perspective)
{
    if (perspective != nullptr && perspective->kind() == Perspective::Kind::Linear) {
        return travelLinear(a, b, length, startDistance, seconds, speed, *perspective->linearMap());
    }
    if (perspective != nullptr && perspective->kind() == Perspective::Kind::Texture) {
        return TextureTravel(*perspective, a, b, length, speed).run(startDistance, seconds);
    }
    const double remaining = length - startDistance;
    const double reach = speed * seconds;
    if (reach >= remaining) return {remaining / speed, length};
    return {seconds, startDistance + reach};
}

} // namespace

const char* movementStatusName(MovementStatus status) noexcept
{
    switch (status) {
    case MovementStatus::Idle: return "idle";
    case MovementStatus::Moving: return "moving";
    case MovementStatus::Completed: return "completed";
    case MovementStatus::Cancelled: return "cancelled";
    }
    return "unknown";
}

MovementRequestId allocateMovementRequest() noexcept
{
    static std::atomic<MovementRequestId> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

void MovementController::start(MovementRequestId request, Vec2 requested, Vec2 resolved, std::vector<Vec2> path,
                               MovementMode mode)
{
    state_ = MovementState{MovementStatus::Moving, request, requested, resolved, std::move(path), 1, 0.0, mode};
}

void MovementController::completeImmediately(MovementRequestId request, Vec2 requested, Vec2 resolved,
                                             MovementMode mode)
{
    state_ = MovementState{MovementStatus::Completed, request, requested, resolved, {resolved}, 0, 0.0, mode};
}

void MovementController::cancel() noexcept
{
    if (state_.status == MovementStatus::Moving) state_.status = MovementStatus::Cancelled;
}

Vec2 MovementController::segmentDirection() const noexcept
{
    if (!isMoving()) return {};
    return state_.path[state_.nextWaypoint] - state_.path[state_.nextWaypoint - 1];
}

bool MovementController::valid(const MovementState& state, float maxCoordinate) noexcept
{
    const auto point = [maxCoordinate](Vec2 p) {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::fabs(p.x) <= maxCoordinate && std::fabs(p.y) <= maxCoordinate;
    };
    const auto same = [](Vec2 a, Vec2 b) { return distance(a, b) <= geometryTolerance; };
    switch (state.status) {
    case MovementStatus::Idle:
    case MovementStatus::Moving:
    case MovementStatus::Completed:
    case MovementStatus::Cancelled: break;
    default: return false;
    }
    if (state.mode != MovementMode::Navigated && state.mode != MovementMode::Forced) return false;
    if (!point(state.requested) || !point(state.resolved) || !std::isfinite(state.travelled) || state.travelled < 0.0) return false;
    for (const Vec2 p : state.path) {
        if (!point(p)) return false;
    }
    const bool forced = state.mode == MovementMode::Forced;
    if (state.status == MovementStatus::Idle) {
        // The default state: no request yet.
        return state.request == 0 && !forced && state.path.empty() && state.nextWaypoint == 0 && state.travelled == 0.0 &&
               state.requested == Vec2{} && state.resolved == Vec2{};
    }
    if (state.request == 0) return false;
    // A forced request goes straight to the point it asked for (it is never replanned).
    if (forced && !(state.requested == state.resolved)) return false;
    if (state.status == MovementStatus::Completed) {
        if (state.travelled != 0.0) return false;
        // completeImmediately: the destination alone.
        if (state.path.size() == 1) return state.nextWaypoint == 0 && state.path[0] == state.resolved;
        // An arrival: the whole path walked.
        return state.path.size() >= 2 && state.nextWaypoint == state.path.size() && same(state.path.back(), state.resolved) &&
               (!forced || state.path.size() == 2);
    }
    // Moving, or cancelled while moving (cancel() keeps the segment and the distance): a path of
    // at least two points ending at the destination, a waypoint inside it and a distance on its
    // segment. advance(), segmentDirection() and position() index only path[nextWaypoint - 1] and
    // path[nextWaypoint].
    if (state.path.size() < 2 || state.nextWaypoint == 0 || state.nextWaypoint >= state.path.size()) return false;
    if (!same(state.path.back(), state.resolved)) return false;
    if (forced && state.path.size() != 2) return false;
    const double length = distance(state.path[state.nextWaypoint - 1], state.path[state.nextWaypoint]);
    return state.travelled <= length * (1.0 + 1e-9) + 1e-9;
}

Vec2 MovementController::position() const noexcept
{
    switch (state_.status) {
    case MovementStatus::Idle: return {};
    case MovementStatus::Completed: return state_.resolved;
    case MovementStatus::Moving:
    case MovementStatus::Cancelled: break;
    }
    if (state_.nextWaypoint == 0 || state_.nextWaypoint >= state_.path.size()) return state_.resolved;
    const Vec2 a = state_.path[state_.nextWaypoint - 1];
    const Vec2 b = state_.path[state_.nextWaypoint];
    const double l = distance(a, b);
    return l > 0.0 ? lerp(a, b, state_.travelled / l) : b;
}

MovementController::Step MovementController::advance(double seconds, double speed, const Perspective* perspective)
{
    Step step;
    if (!isMoving() || !(seconds > 0.0) || !(speed > 0.0)) {
        step.position = position();
        return step;
    }
    double remaining = seconds;
    // Each iteration either finishes a segment or uses up the time: at most path.size() rounds.
    while (remaining > 0.0 && isMoving()) {
        const Vec2 a = state_.path[state_.nextWaypoint - 1];
        const Vec2 b = state_.path[state_.nextWaypoint];
        const double length = distance(a, b);
        bool segmentDone = length <= geometryTolerance;
        if (!segmentDone) {
            const Travel travel = travelAlong(a, b, length, state_.travelled, remaining, speed, perspective);
            remaining = std::max(0.0, remaining - travel.time);
            state_.travelled = travel.distance;
            segmentDone = state_.travelled >= length;
            step.lastDirection = b - a;
            if (!segmentDone && travel.time <= 0.0) break; // No numerical progress possible.
        }
        if (!segmentDone) break;
        state_.travelled = 0.0;
        ++state_.nextWaypoint;
        if (state_.nextWaypoint >= state_.path.size()) {
            state_.status = MovementStatus::Completed;
            step.arrived = true;
        } else {
            step.segmentChanged = true;
        }
    }
    step.position = position();
    return step;
}

} // namespace schuimm::room

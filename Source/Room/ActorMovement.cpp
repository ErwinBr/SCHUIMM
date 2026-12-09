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

// Texture map: within a piece of the segment where neither texel coordinate crosses an integer,
// the bilinear scale is a smooth (quadratic) function of the distance, so the time to walk a
// piece, the integral of 1 / (v s(l)), is computed by adaptive 5-point Gauss-Legendre quadrature,
// and the distance reached when time runs out inside a piece by safeguarded Newton iteration.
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
            const double left = seconds - used;
            const double pieceTime = time(at, end);
            if (pieceTime <= left) {
                used += pieceTime;
                at = end;
                continue;
            }
            return {seconds, std::min(end, at + distanceIn(at, end, left))};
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

    // 5-point Gauss-Legendre estimate of the time from l0 to l1.
    double gauss(double l0, double l1) const
    {
        static constexpr double nodes[] = {0.0, 0.5384693101056831, 0.9061798459386640};
        static constexpr double weights[] = {0.5688888888888889, 0.4786286704993665, 0.2369268850561891};
        const double middle = 0.5 * (l0 + l1);
        const double half = 0.5 * (l1 - l0);
        double sum = weights[0] / scaleAt(middle);
        for (int i = 1; i < 3; ++i) {
            sum += weights[i] * (1.0 / scaleAt(middle - half * nodes[i]) + 1.0 / scaleAt(middle + half * nodes[i]));
        }
        return sum * half / speed_;
    }

    double adaptive(double l0, double l1, double whole, int depth) const
    {
        const double middle = 0.5 * (l0 + l1);
        const double first = gauss(l0, middle);
        const double second = gauss(middle, l1);
        const double halves = first + second;
        if (depth >= maxDepth || std::fabs(halves - whole) <= tolerance * std::fabs(halves)) return halves;
        return adaptive(l0, middle, first, depth + 1) + adaptive(middle, l1, second, depth + 1);
    }

    // Time to walk from l0 to l1 (l0 <= l1, within one piece).
    double time(double l0, double l1) const
    {
        if (!(l1 > l0)) return 0.0;
        return adaptive(l0, l1, gauss(l0, l1), 0);
    }

    // The distance d in [0, end - at] walked from `at` in `seconds` (less than the piece's time).
    double distanceIn(double at, double end, double seconds) const
    {
        double low = 0.0;
        double high = end - at;
        double d = std::clamp(seconds * speed_ * scaleAt(at), low, high);
        for (int i = 0; i < maxIterations; ++i) {
            const double error = time(at, at + d) - seconds;
            if (std::fabs(error) <= tolerance * seconds) break;
            if (error > 0.0) {
                high = d;
            } else {
                low = d;
            }
            if (!(high - low > 0.0)) break;
            // Newton (d time / d l = 1 / (v s)); bisect when it leaves the bracket.
            double next = d - error * speed_ * scaleAt(at + d);
            if (!(next > low && next < high)) next = 0.5 * (low + high);
            if (next == d) break;
            d = next;
        }
        return std::max(0.0, d);
    }

    static constexpr int maxDepth = 8;
    static constexpr int maxIterations = 60;
    static constexpr double tolerance = 1e-9;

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
    if (static_cast<int>(state.status) < 0 || static_cast<int>(state.status) > static_cast<int>(MovementStatus::Cancelled)) {
        return false;
    }
    if (state.mode != MovementMode::Navigated && state.mode != MovementMode::Forced) return false;
    if (state.status == MovementStatus::Idle && state.mode != MovementMode::Navigated) return false;
    if (!point(state.requested) || !point(state.resolved) || !std::isfinite(state.travelled) || state.travelled < 0.0) return false;
    for (const Vec2 p : state.path) {
        if (!point(p)) return false;
    }
    switch (state.status) {
    case MovementStatus::Idle: return state.request == 0 && state.path.empty() && state.nextWaypoint == 0 && state.travelled == 0.0;
    case MovementStatus::Completed: return state.request != 0;
    case MovementStatus::Moving:
    case MovementStatus::Cancelled: break;
    }
    if (state.request == 0) return false;
    if (state.status == MovementStatus::Moving && (state.path.size() < 2 || state.nextWaypoint == 0)) return false;
    if (state.nextWaypoint == 0 || state.nextWaypoint >= state.path.size()) return state.nextWaypoint <= state.path.size();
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

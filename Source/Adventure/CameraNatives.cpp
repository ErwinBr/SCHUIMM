// The camera (Adventure.md, "The camera"): its position and zoom, following an actor with
// smoothing and a dead zone, and the scripted movement and zoom (move_camera_to,
// zoom_camera_to) with their easing. Position and zoom are separate channels, each with at most
// one operation; the interaction of the functions with them is the table in Adventure.md.

#include "Adventure/AdventureContext.h"
#include "Core/Common/StringBuilder.h"
#include "Script/Bytecode/Semantics.h"

#include <algorithm>
#include <cmath>

namespace schuimm::adventure {

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

std::optional<Vec2> toVec2(const Value& value) noexcept
{
    const auto fits = [](double c) { return std::isfinite(c) && std::fabs(c) <= 1e30; };
    if (!fits(value.vec2X()) || !fits(value.vec2Y())) return std::nullopt;
    return Vec2{static_cast<float>(value.vec2X()), static_cast<float>(value.vec2Y())};
}

Value vec2Value(Vec2 v) { return Value::fromVec2(static_cast<double>(v.x), static_cast<double>(v.y)); }

bool validSeconds(double seconds) noexcept
{
    return std::isfinite(seconds) && seconds >= 0.0 && seconds <= AdventureContext::maxCameraSeconds;
}

std::string secondsError(double seconds)
{
    return concat("the duration must be between 0 and ", AdventureContext::maxCameraSeconds, " seconds, not ",
                  script::formatFloat(seconds));
}

bool validSmoothing(double smoothing) noexcept
{
    return std::isfinite(smoothing) && smoothing >= 0.0 && smoothing <= static_cast<double>(room::maxCameraSmoothing);
}

bool validDeadZone(double half) noexcept
{
    return std::isfinite(half) && half >= 0.0 && half <= static_cast<double>(room::maxCameraDeadZone);
}

// The interpolated value at this eased progress; exactly the destination at the end.
float interpolate(float start, float destination, double progress) noexcept
{
    if (progress >= 1.0) return destination;
    return static_cast<float>(static_cast<double>(start) + (static_cast<double>(destination) - static_cast<double>(start)) * progress);
}

} // namespace

float cameraZoomAt(float start, float destination, double elapsed, double duration, Easing easing) noexcept
{
    if (!(elapsed < duration)) return destination;
    return interpolate(start, destination, ease(easing, elapsed / duration));
}

Vec2 cameraPositionAt(Vec2 start, Vec2 destination, double elapsed, double duration, Easing easing) noexcept
{
    if (!(elapsed < duration)) return destination;
    const double progress = ease(easing, elapsed / duration);
    return {interpolate(start.x, destination.x, progress), interpolate(start.y, destination.y, progress)};
}

Result<float> scriptCameraZoom(double value, const Camera2D& camera)
{
    // Checked as the script's double, and clamped before converting: a tiny positive zoom must
    // not become 0 as a float.
    if (!std::isfinite(value) || !(value > 0.0) || value > 1e30) {
        return makeError(ErrorCode::InvalidArgument, concat("the zoom must be a positive number, got ", script::formatFloat(value)));
    }
    return static_cast<float>(std::clamp(value, static_cast<double>(camera.minZoom()), static_cast<double>(camera.maxZoom())));
}

void AdventureContext::resetCamera(const room::RoomCamera& camera)
{
    cancelCameraMove("destroyed");
    cancelCameraZoom("destroyed");
    cameraDirection_.target = {};
    cameraDirection_.smoothing = camera.smoothing;
    cameraDirection_.deadZone = camera.deadZone;
}

void AdventureContext::cancelCameraMove(std::string_view reason)
{
    if (!cameraDirection_.move) return;
    script::CompletionRef token = std::move(cameraDirection_.move->token);
    cameraDirection_.move.reset();
    if (token && token->isPending()) {
        token->recordCancelled(std::string(reason));
        recorded_.push_back(std::move(token));
    }
}

void AdventureContext::cancelCameraZoom(std::string_view reason)
{
    if (!cameraDirection_.zoom) return;
    script::CompletionRef token = std::move(cameraDirection_.zoom->token);
    cameraDirection_.zoom.reset();
    if (token && token->isPending()) {
        token->recordCancelled(std::string(reason));
        recorded_.push_back(std::move(token));
    }
}

void AdventureContext::abandonCameraOperation(const script::CompletionToken* identity)
{
    // The waiter was cancelled: its operation stops where it is (the camera stays there).
    if (cameraDirection_.move && cameraDirection_.move->token.get() == identity) cancelCameraMove("cancelled");
    if (cameraDirection_.zoom && cameraDirection_.zoom->token.get() == identity) cancelCameraZoom("cancelled");
}

Result<script::CompletionRef> AdventureContext::moveCamera(Vec2 destination, double seconds, Easing easing)
{
    if (camera_ == nullptr) return makeError(ErrorCode::InvalidState, "there is no camera");
    if (room_ == nullptr) return makeError(ErrorCode::InvalidState, "move_camera_to() needs a room");
    if (!std::isfinite(destination.x) || !std::isfinite(destination.y)) {
        return makeError(ErrorCode::InvalidArgument, "the camera position is not finite");
    }
    if (!validSeconds(seconds)) return makeError(ErrorCode::InvalidArgument, secondsError(seconds));
    // The last request wins; following stops and does not come back on its own.
    cancelCameraMove("replaced");
    cameraDirection_.target = {};
    if (seconds == 0.0) {
        camera_->setPosition(destination);
        return script::CompletionRef{};
    }
    script::CompletionRef token = script::CompletionToken::create();
    token->setAbandonHandler([this, identity = token.get()] { abandonCameraOperation(identity); });
    cameraDirection_.move = CameraMove{camera_->position(), destination, seconds, 0.0, easing, token};
    return token;
}

Result<script::CompletionRef> AdventureContext::zoomCamera(float zoom, double seconds, Easing easing)
{
    if (camera_ == nullptr) return makeError(ErrorCode::InvalidState, "there is no camera");
    if (room_ == nullptr) return makeError(ErrorCode::InvalidState, "zoom_camera_to() needs a room");
    if (!std::isfinite(zoom) || !(zoom > 0.0f)) {
        return makeError(ErrorCode::InvalidArgument, concat("the zoom must be a positive number, got ", zoom));
    }
    if (!validSeconds(seconds)) return makeError(ErrorCode::InvalidArgument, secondsError(seconds));
    const float destination = std::clamp(zoom, camera_->minZoom(), camera_->maxZoom());
    cancelCameraZoom("replaced");
    if (seconds == 0.0) {
        camera_->setZoom(destination);
        return script::CompletionRef{};
    }
    script::CompletionRef token = script::CompletionToken::create();
    token->setAbandonHandler([this, identity = token.get()] { abandonCameraOperation(identity); });
    cameraDirection_.zoom = CameraZoom{camera_->zoom(), destination, seconds, 0.0, easing, token};
    return token;
}

void AdventureContext::updateCamera(double deltaSeconds)
{
    if (camera_ == nullptr) return;
    const double dt = std::isfinite(deltaSeconds) ? std::max(0.0, deltaSeconds) : 0.0;
    CameraDirection& direction = cameraDirection_;
    // The zoom first: the movement's bounds and the dead zone use the zoom of this update.
    if (direction.zoom) {
        CameraZoom& zoom = *direction.zoom;
        zoom.elapsed = std::min(zoom.elapsed + dt, zoom.duration);
        const bool done = zoom.elapsed >= zoom.duration;
        camera_->setZoom(cameraZoomAt(zoom.start, zoom.destination, zoom.elapsed, zoom.duration, zoom.easing));
        if (done) {
            script::CompletionRef token = std::move(zoom.token);
            direction.zoom.reset();
            token->recordCompleted();
            recorded_.push_back(std::move(token));
        }
    }
    if (direction.move) {
        // A movement and following never both move the camera (the movement stopped following).
        CameraMove& move = *direction.move;
        move.elapsed = std::min(move.elapsed + dt, move.duration);
        const bool done = move.elapsed >= move.duration;
        camera_->setPosition(cameraPositionAt(move.start, move.destination, move.elapsed, move.duration, move.easing));
        if (done) {
            script::CompletionRef token = std::move(move.token);
            direction.move.reset();
            token->recordCompleted();
            recorded_.push_back(std::move(token));
        }
    } else if (!direction.target.isNull()) {
        const room::ActorInstance* target = room_ != nullptr ? room_->actor(direction.target) : nullptr;
        if (target == nullptr) {
            direction.target = {}; // Gone: the camera stays where it is.
        } else {
            // The dead zone keeps its size on the screen whatever the zoom.
            const float zoom = camera_->zoom();
            camera_->follow(target->position(), dt, direction.smoothing,
                            Vec2{direction.deadZone.x / zoom, direction.deadZone.y / zoom});
        }
    }
}

void AdventureContext::addCameraNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    natives["get_camera_position"] = [this](NativeContext&, Arguments) {
        if (camera_ == nullptr) return NativeResult::error("there is no camera");
        return NativeResult::returnValue(vec2Value(camera_->position()));
    };
    natives["set_camera_position"] = [this](NativeContext&, Arguments a) {
        if (camera_ == nullptr) return NativeResult::error("there is no camera");
        const std::optional<Vec2> position = toVec2(a[0]);
        if (!position) return NativeResult::error("the camera position is not finite");
        cancelCameraMove("replaced");
        cameraDirection_.target = {};
        camera_->setPosition(*position);
        return NativeResult::returnValue();
    };
    natives["get_camera_zoom"] = [this](NativeContext&, Arguments) {
        if (camera_ == nullptr) return NativeResult::error("there is no camera");
        return NativeResult::returnValue(Value::fromFloat(static_cast<double>(camera_->zoom())));
    };
    natives["set_camera_zoom"] = [this](NativeContext&, Arguments a) {
        if (camera_ == nullptr) return NativeResult::error("there is no camera");
        const Result<float> zoom = scriptCameraZoom(a[0].asFloat(), *camera_);
        if (!zoom) return NativeResult::error(zoom.error().message);
        cancelCameraZoom("replaced");
        camera_->setZoom(*zoom);
        return NativeResult::returnValue();
    };
    // The camera follows an actor of the room, centred on it now.
    natives["set_camera_target"] = [this](NativeContext&, Arguments a) {
        if (camera_ == nullptr) return NativeResult::error("there is no camera");
        auto entity = resolveRoomEntity(a[0]);
        if (!entity) return NativeResult::error(entity.error().message);
        if (entity->actor == nullptr) return NativeResult::error("the camera can only follow an actor");
        cancelCameraMove("replaced");
        cameraDirection_.target = a[0].asReference();
        camera_->setPosition(entity->actor->position());
        return NativeResult::returnValue();
    };
    natives["clear_camera_target"] = [this](NativeContext&, Arguments) {
        cameraDirection_.target = {};
        return NativeResult::returnValue();
    };
    natives["get_camera_smoothing"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(Value::fromFloat(static_cast<double>(cameraDirection_.smoothing)));
    };
    natives["set_camera_smoothing"] = [this](NativeContext&, Arguments a) {
        const double smoothing = a[0].asFloat();
        if (!validSmoothing(smoothing)) {
            return NativeResult::error(concat("the smoothing must be from 0 to ", script::formatFloat(static_cast<double>(room::maxCameraSmoothing)),
                                              ", got ", script::formatFloat(smoothing)));
        }
        cameraDirection_.smoothing = static_cast<float>(smoothing);
        return NativeResult::returnValue();
    };
    natives["get_camera_dead_zone"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(vec2Value(cameraDirection_.deadZone));
    };
    natives["set_camera_dead_zone"] = [this](NativeContext&, Arguments a) {
        if (!validDeadZone(a[0].vec2X()) || !validDeadZone(a[0].vec2Y())) {
            return NativeResult::error(concat("the dead zone's half width and height must be from 0 to ",
                                              script::formatFloat(static_cast<double>(room::maxCameraDeadZone)), ", got (",
                                              script::formatFloat(a[0].vec2X()), ", ", script::formatFloat(a[0].vec2Y()), ")"));
        }
        cameraDirection_.deadZone = Vec2{static_cast<float>(a[0].vec2X()), static_cast<float>(a[0].vec2Y())};
        return NativeResult::returnValue();
    };
    const auto easingOf = [](Arguments a, std::size_t index) -> std::optional<Easing> {
        if (a.size() <= index) return Easing::Linear;
        const std::uint32_t ordinal = a[index].enumOrdinal();
        if (ordinal >= easingCount) return std::nullopt;
        return static_cast<Easing>(ordinal);
    };
    natives["move_camera_to"] = [this, easingOf](NativeContext&, Arguments a) {
        const std::optional<Vec2> destination = toVec2(a[0]);
        if (!destination) return NativeResult::error("the camera position is not finite");
        const std::optional<Easing> easing = easingOf(a, 2);
        if (!easing) return NativeResult::error("not an Easing");
        auto token = moveCamera(*destination, a[1].asFloat(), *easing);
        if (!token) return NativeResult::error(token.error().message);
        if (!*token) return NativeResult::returnValue();
        // Cancelling the waiter stops the movement where it is.
        return NativeResult::await(std::move(*token), true);
    };
    natives["zoom_camera_to"] = [this, easingOf](NativeContext&, Arguments a) {
        if (camera_ == nullptr) return NativeResult::error("there is no camera");
        const Result<float> zoom = scriptCameraZoom(a[0].asFloat(), *camera_);
        if (!zoom) return NativeResult::error(zoom.error().message);
        const std::optional<Easing> easing = easingOf(a, 2);
        if (!easing) return NativeResult::error("not an Easing");
        auto token = zoomCamera(*zoom, a[1].asFloat(), *easing);
        if (!token) return NativeResult::error(token.error().message);
        if (!*token) return NativeResult::returnValue();
        return NativeResult::await(std::move(*token), true);
    };
}

} // namespace schuimm::adventure

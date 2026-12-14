// Animated entity properties (PropertyOperations.h, Adventure.md "Animated properties"): the
// operations of AdventureContext, their update and lifetime, and the natives that start them.

#include "Adventure/PropertyOperations.h"

#include "Adventure/AdventureContext.h"
#include "Adventure/InterfaceScene.h"
#include "Adventure/Inventory.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Text/ColorCode.h"
#include "Script/Bytecode/Semantics.h"

#include <algorithm>
#include <cmath>
#include <limits>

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

// A script float as a float, or NaN when it does not fit (every check rejects NaN).
float narrow(double value) noexcept
{
    return std::isfinite(value) && std::fabs(value) <= 1e30 ? static_cast<float>(value) : std::numeric_limits<float>::quiet_NaN();
}

bool validSeconds(double seconds) noexcept { return std::isfinite(seconds) && seconds >= 0.0 && seconds <= maxOperationSeconds; }

// Every position an entity or interface can have (room or screen coordinates): the range is a
// box, so every point between two valid positions is valid too.
Status checkPosition(Vec2 position)
{
    const auto valid = [](float c) { return std::isfinite(c) && std::fabs(c) <= room::maxActorCoordinate; };
    if (valid(position.x) && valid(position.y)) return {};
    return makeError(ErrorCode::InvalidArgument, concat("the position (", position.x, ", ", position.y, ") must be within ",
                                                        static_cast<double>(room::maxActorCoordinate), " pixels of the origin"));
}

} // namespace

std::string_view animatedPropertyName(AnimatedProperty property) noexcept
{
    switch (property) {
    case AnimatedProperty::Position: return "position";
    case AnimatedProperty::Rotation: return "rotation";
    case AnimatedProperty::Scale: return "scale";
    case AnimatedProperty::Opacity: return "opacity";
    case AnimatedProperty::Tint: return "tint";
    }
    return "property";
}

bool changeFits(AnimatedProperty property, const PropertyChange& change) noexcept
{
    switch (property) {
    case AnimatedProperty::Position:
    case AnimatedProperty::Scale: return std::holds_alternative<VectorChange>(change);
    case AnimatedProperty::Rotation: return std::holds_alternative<AngleChange>(change);
    case AnimatedProperty::Opacity: return std::holds_alternative<LevelChange>(change);
    case AnimatedProperty::Tint: return std::holds_alternative<ColorChange>(change);
    }
    return false;
}

Vec2 vectorAt(const VectorChange& change, double elapsed, double duration, Easing easing) noexcept
{
    const double progress = easedProgress(easing, elapsed, duration);
    return {interpolate(change.start.x, change.destination.x, progress), interpolate(change.start.y, change.destination.y, progress)};
}

float rotationAt(const AngleChange& change, double elapsed, double duration, Easing easing) noexcept
{
    const double progress = easedProgress(easing, elapsed, duration);
    const double angle = interpolate(change.start, change.start + change.displacement, progress);
    double normalized = std::fmod(angle, 360.0);
    if (normalized < 0.0) normalized += 360.0;
    auto result = static_cast<float>(normalized);
    if (!(result < 360.0f)) result = 0.0f; // Also NaN (never: the endpoints are finite).
    return result + 0.0f;                   // No negative zero.
}

float levelAt(const LevelChange& change, double elapsed, double duration, Easing easing) noexcept
{
    return interpolate(change.start, change.destination, easedProgress(easing, elapsed, duration));
}

std::uint32_t colorAt(const ColorChange& change, double elapsed, double duration, Easing easing) noexcept
{
    const double progress = easedProgress(easing, elapsed, duration);
    if (progress >= 1.0) return change.destination;
    std::uint32_t color = 0;
    for (const int shift : {24, 16, 8, 0}) {
        const auto from = static_cast<std::uint8_t>((change.start >> shift) & 0xFFu);
        const auto to = static_cast<std::uint8_t>((change.destination >> shift) & 0xFFu);
        color |= std::uint32_t{interpolateChannel(from, to, progress)} << shift;
    }
    return color;
}

namespace {

Vec2 positionOf(const AdventureContext::Entity& entity, const InterfaceScene* scene) noexcept
{
    if (scene != nullptr) return scene->position();
    if (entity.item != nullptr) return entity.item->position;
    if (entity.actor != nullptr) return entity.actor->position();
    if (entity.layer != nullptr) return entity.layer->position();
    return entity.object->position();
}

Status setPositionOf(const AdventureContext::Entity& entity, InterfaceScene* scene, Vec2 position)
{
    if (scene != nullptr) return scene->setPosition(position);
    if (entity.item != nullptr) {
        if (auto status = checkPosition(position); !status) return status;
        entity.item->position = position;
        return {};
    }
    if (entity.actor != nullptr) return entity.actor->setPosition(position);
    if (entity.layer != nullptr) return entity.layer->setPosition(position);
    return entity.object->setPosition(position);
}

} // namespace

Result<AdventureContext::OperationTarget> AdventureContext::resolveOperationTarget(const Value& target) const
{
    if (target.is(script::ScriptType::Interface)) {
        auto scene = resolveInterface(target);
        if (!scene) return std::unexpected(scene.error());
        return OperationTarget{{}, *scene};
    }
    auto entity = resolve(target, true);
    if (!entity) return std::unexpected(entity.error());
    return OperationTarget{*entity, nullptr};
}

bool AdventureContext::operationFrozen(const OperationTarget& target) const
{
    if (!gamePaused_) return false;
    if (target.scene != nullptr) return frozen(target.scene->handle().id);
    const Entity& entity = target.entity;
    // Layers have no pause key of their own: their pauseability is their scene's or room's.
    if (entity.layer != nullptr) {
        return entity.scene != nullptr ? entity.scene->isPauseable(*entity.layer)
                                       : room_ == nullptr || room_->isPauseable(*entity.layer);
    }
    if (entity.item != nullptr) return frozen(entity.item->handle.id);
    if (entity.actor != nullptr) return frozen(entity.actor->handle().id);
    return frozen(entity.object->handle().id);
}

Status AdventureContext::readPropertyStart(const OperationTarget& target, const Value& targetValue, AnimatedProperty property,
                                           PropertyChange& change) const
{
    if (property == AnimatedProperty::Position) {
        std::get<VectorChange>(change).start = positionOf(target.entity, target.scene);
        return {};
    }
    if (target.scene != nullptr) {
        if (property != AnimatedProperty::Opacity) {
            return makeError(ErrorCode::InvalidArgument, concat("an interface's ", animatedPropertyName(property), " cannot change"));
        }
        std::get<LevelChange>(change).start = target.scene->opacity();
        return {};
    }
    auto appearance = appearanceTarget(targetValue, false);
    if (!appearance) return std::unexpected(appearance.error());
    const room::Appearance& current = appearance->current;
    switch (property) {
    case AnimatedProperty::Rotation:
        if (target.entity.item != nullptr) return makeError(ErrorCode::InvalidArgument, "items cannot be rotated");
        std::get<AngleChange>(change).start = static_cast<double>(current.rotation);
        break;
    case AnimatedProperty::Scale: std::get<VectorChange>(change).start = current.scale; break;
    case AnimatedProperty::Opacity: std::get<LevelChange>(change).start = current.opacity; break;
    case AnimatedProperty::Tint: std::get<ColorChange>(change).start = current.tint; break;
    case AnimatedProperty::Position: break;
    }
    return {};
}

Status AdventureContext::writeProperty(const OperationTarget& target, const PropertyOperation& operation)
{
    const double elapsed = operation.elapsed;
    const double duration = operation.duration;
    const Easing easing = operation.easing;
    if (operation.property == AnimatedProperty::Position) {
        return setPositionOf(target.entity, target.scene, vectorAt(std::get<VectorChange>(operation.change), elapsed, duration, easing));
    }
    if (target.scene != nullptr) {
        // Only the group opacity (readPropertyStart refuses the rest).
        target.scene->setOpacity(levelAt(std::get<LevelChange>(operation.change), elapsed, duration, easing));
        return {};
    }
    auto appearance = appearanceTarget(operation.target, false);
    if (!appearance) return std::unexpected(appearance.error());
    room::Appearance next = appearance->current;
    switch (operation.property) {
    case AnimatedProperty::Rotation: next.rotation = rotationAt(std::get<AngleChange>(operation.change), elapsed, duration, easing); break;
    case AnimatedProperty::Scale: next.scale = vectorAt(std::get<VectorChange>(operation.change), elapsed, duration, easing); break;
    case AnimatedProperty::Opacity: next.opacity = levelAt(std::get<LevelChange>(operation.change), elapsed, duration, easing); break;
    case AnimatedProperty::Tint: next.tint = colorAt(std::get<ColorChange>(operation.change), elapsed, duration, easing); break;
    case AnimatedProperty::Position: break;
    }
    return appearance->set(next);
}

Result<script::CompletionRef> AdventureContext::startPropertyOperation(const Value& targetValue, AnimatedProperty property,
                                                                      PropertyChange change, double seconds, Easing easing,
                                                                      bool hideOnCompletion)
{
    // The whole request first: nothing changes when any of it is wrong.
    if (!validSeconds(seconds)) {
        return makeError(ErrorCode::InvalidArgument, concat("the duration must be between 0 and ", maxOperationSeconds,
                                                            " seconds, not ", script::formatFloat(seconds)));
    }
    if (!validEasing(static_cast<std::uint8_t>(easing))) return makeError(ErrorCode::InvalidArgument, "not an Easing");
    auto target = resolveOperationTarget(targetValue);
    if (!target) return std::unexpected(target.error());
    if (!changeFits(property, change)) return makeError(ErrorCode::InvalidArgument, "the value does not fit the property");
    if (hideOnCompletion && (target->scene == nullptr || property != AnimatedProperty::Opacity)) {
        return makeError(ErrorCode::InvalidArgument, "only an interface's fade hides it");
    }
    // The destination (in-between values lie between two valid ones, so they are valid too).
    Status valid;
    switch (property) {
    case AnimatedProperty::Position: valid = checkPosition(std::get<VectorChange>(change).destination); break;
    case AnimatedProperty::Rotation: {
        const double displacement = std::get<AngleChange>(change).displacement;
        if (!std::isfinite(displacement) || std::fabs(displacement) > static_cast<double>(room::maxRotation)) {
            valid = makeError(ErrorCode::InvalidArgument, concat("the turn must be finite, within ±", static_cast<double>(room::maxRotation),
                                                                 " degrees, not ", script::formatFloat(displacement)));
        }
        break;
    }
    case AnimatedProperty::Scale: valid = room::checkScale(std::get<VectorChange>(change).destination); break;
    case AnimatedProperty::Opacity: valid = room::checkOpacity(std::get<LevelChange>(change).destination); break;
    case AnimatedProperty::Tint: valid = room::checkTint(std::get<ColorChange>(change).destination); break;
    }
    if (!valid) return std::unexpected(valid.error());
    if (auto status = readPropertyStart(*target, targetValue, property, change); !status) return std::unexpected(status.error());

    // The last request wins: it goes on from where the replaced one is now.
    const script::ObjectRef handle = targetValue.asReference();
    cancelPropertyOperation(handle, property, "replaced");
    // Moving an actor stops its walk, and an approach waiting to confirm its arrival with it.
    // It also ends an interaction with a room target that has not reached its handler: one still
    // approaching, and one that arrived and waits for its dispatch (its request and position
    // still match until the move advances). A running handler and an interaction with an
    // interface object or an item go on.
    if (property == AnimatedProperty::Position && target->entity.actor != nullptr) {
        room::ActorInstance& actor = *target->entity.actor;
        cancelInteractions(actor.handle(), InteractionSelection::PendingSpatialForActor, "stopped");
        actor.stopWalking();
        for (std::size_t i = walks_.size(); i-- > 0;) {
            if (walks_[i].actor != actor.handle()) continue;
            script::CompletionRef token = takeApproach(i, &actor);
            token->recordCancelled("stopped");
            recorded_.push_back(std::move(token));
        }
    }
    PropertyOperation operation{targetValue,
                                target->scene != nullptr || target->entity.scene != nullptr || target->entity.item != nullptr,
                                property,
                                change,
                                seconds,
                                0.0,
                                easing,
                                {},
                                hideOnCompletion};
    if (seconds == 0.0) {
        // At once: the destination, and no operation.
        if (auto status = writeProperty(*target, operation); !status) return std::unexpected(status.error());
        if (hideOnCompletion) target->scene->setVisible(false);
        return script::CompletionRef{};
    }
    operation.token = script::CompletionToken::create();
    operation.token->setAbandonHandler([this, identity = operation.token.get()] { abandonPropertyOperation(identity); });
    script::CompletionRef token = operation.token;
    propertyOperations_.push_back(std::move(operation));
    return token;
}

bool AdventureContext::propertyAnimated(script::ObjectRef target, AnimatedProperty property) const noexcept
{
    return std::ranges::any_of(propertyOperations_, [&](const PropertyOperation& operation) {
        return operation.property == property && operation.target.asReference() == target;
    });
}

Result<script::CompletionRef> AdventureContext::fadeInterface(const Value& sceneValue, bool in, double seconds)
{
    if (!validSeconds(seconds)) {
        return makeError(ErrorCode::InvalidArgument, concat("the duration must be between 0 and ", maxOperationSeconds,
                                                            " seconds, not ", script::formatFloat(seconds)));
    }
    auto scene = resolveInterface(sceneValue);
    if (!scene) return std::unexpected(scene.error());
    InterfaceScene& interface = **scene;
    const bool fading = propertyAnimated(interface.handle(), AnimatedProperty::Opacity);
    if (in && interface.visible() && interface.opacity() >= 1.0f && !fading) return script::CompletionRef{}; // Shown already.
    if (!in && !interface.visible()) {
        // Hidden already: nothing to do, unless a fade_to() changes its opacity. Then the last
        // request wins: the opacity goes to 0 like fade_to(0), and the scene stays hidden (there
        // is nothing to hide on completion).
        if (!fading) return script::CompletionRef{};
        return startPropertyOperation(sceneValue, AnimatedProperty::Opacity, LevelChange{0.0f, 0.0f}, seconds, Easing::Linear,
                                      false);
    }
    if (in && !interface.visible()) {
        // Shown from transparent (a fade_to() of the hidden scene gives way).
        cancelPropertyOperation(interface.handle(), AnimatedProperty::Opacity, "replaced");
        interface.setVisible(true);
        interface.setOpacity(0.0f);
    }
    return startPropertyOperation(sceneValue, AnimatedProperty::Opacity, LevelChange{0.0f, in ? 1.0f : 0.0f}, seconds, Easing::Linear,
                                  !in);
}

void AdventureContext::cancelPropertyOperation(script::ObjectRef target, AnimatedProperty property, std::string_view reason)
{
    cancelPropertyOperationsWhere(
        [&](const PropertyOperation& operation) { return operation.property == property && operation.target.asReference() == target; },
        reason);
}

void AdventureContext::cancelPropertyOperationsWhere(const std::function<bool(const PropertyOperation&)>& predicate,
                                                     std::string_view reason)
{
    for (auto it = propertyOperations_.begin(); it != propertyOperations_.end();) {
        if (!predicate(*it)) {
            ++it;
            continue;
        }
        script::CompletionRef token = std::move(it->token);
        it = propertyOperations_.erase(it);
        if (token && token->isPending()) {
            token->recordCancelled(std::string(reason));
            recorded_.push_back(std::move(token));
        }
    }
}

void AdventureContext::abandonPropertyOperation(const script::CompletionToken* identity)
{
    // Only the operation of this waiter: never one that replaced it.
    cancelPropertyOperationsWhere([identity](const PropertyOperation& operation) { return operation.token.get() == identity; },
                                  "cancelled");
}

void AdventureContext::walkStarted(const room::ActorInstance& actor)
{
    cancelPropertyOperation(actor.handle(), AnimatedProperty::Position, "replaced");
}

void AdventureContext::updatePropertyOperations(double deltaSeconds)
{
    const double dt = std::isfinite(deltaSeconds) ? std::max(0.0, deltaSeconds) : 0.0;
    for (std::size_t i = 0; i < propertyOperations_.size();) {
        PropertyOperation& operation = propertyOperations_[i];
        const auto target = resolveOperationTarget(operation.target);
        Status status;
        bool ended = false;
        std::string_view cancelled;
        if (!target) {
            cancelled = "destroyed"; // Its entity went away by other means than the usual cleanup.
        } else if (operation.property == AnimatedProperty::Position && target->entity.actor != nullptr &&
                   target->entity.actor->isWalking()) {
            cancelled = "replaced"; // A walk took over (walks are started through walkStarted).
        } else if (operationFrozen(*target)) {
            ++i;
            continue;
        } else {
            operation.elapsed = std::min(operation.elapsed + dt, operation.duration);
            ended = !(operation.elapsed < operation.duration);
            status = writeProperty(*target, operation);
            // A fade_out() hides its interface when it completes (never when it is replaced or
            // cancelled).
            if (status && ended && operation.hideOnCompletion && target->scene != nullptr) target->scene->setVisible(false);
        }
        if (cancelled.empty() && status && !ended) {
            ++i;
            continue;
        }
        script::CompletionRef token = std::move(operation.token);
        propertyOperations_.erase(propertyOperations_.begin() + static_cast<std::ptrdiff_t>(i));
        if (!cancelled.empty()) {
            token->recordCancelled(std::string(cancelled));
        } else if (!status) {
            script::ScriptError error;
            error.kind = script::ScriptErrorKind::Native;
            error.message = status.error().message;
            token->recordFailed(std::move(error));
        } else {
            token->recordCompleted();
        }
        recorded_.push_back(std::move(token));
    }
}

void AdventureContext::addOperationNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    const auto easingOf = [](Arguments a, std::size_t index) -> std::optional<Easing> {
        if (a.size() <= index) return Easing::Linear;
        const std::uint32_t ordinal = a[index].enumOrdinal();
        if (ordinal >= easingCount) return std::nullopt;
        return static_cast<Easing>(ordinal);
    };
    const auto await = [](Result<script::CompletionRef> token) {
        if (!token) return NativeResult::error(token.error().message);
        if (!*token) return NativeResult::returnValue();
        // Cancelling the waiter stops the operation where it is.
        return NativeResult::await(std::move(*token), true);
    };
    natives["move_to"] = [this, easingOf, await](NativeContext&, Arguments a) {
        const std::optional<Vec2> destination = toVec2(a[1]);
        if (!destination) return NativeResult::error("the position is not finite");
        const std::optional<Easing> easing = easingOf(a, 3);
        if (!easing) return NativeResult::error("not an Easing");
        return await(startPropertyOperation(a[0], AnimatedProperty::Position, VectorChange{{}, *destination}, a[2].asFloat(), *easing));
    };
    natives["rotate"] = [this, easingOf, await](NativeContext&, Arguments a) {
        const std::optional<Easing> easing = easingOf(a, 3);
        if (!easing) return NativeResult::error("not an Easing");
        return await(startPropertyOperation(a[0], AnimatedProperty::Rotation, AngleChange{0.0, a[1].asFloat()}, a[2].asFloat(), *easing));
    };
    // A number scales both axes; a vec2 each one.
    natives["scale_to"] = [this, easingOf, await](NativeContext&, Arguments a) {
        const std::optional<Easing> easing = easingOf(a, 3);
        if (!easing) return NativeResult::error("not an Easing");
        const Vec2 scale = a[1].is(script::ScriptType::Vec2) ? Vec2{narrow(a[1].vec2X()), narrow(a[1].vec2Y())}
                                                              : Vec2{narrow(a[1].asFloat()), narrow(a[1].asFloat())};
        return await(startPropertyOperation(a[0], AnimatedProperty::Scale, VectorChange{{}, scale}, a[2].asFloat(), *easing));
    };
    natives["fade_to"] = [this, easingOf, await](NativeContext&, Arguments a) {
        const std::optional<Easing> easing = easingOf(a, 3);
        if (!easing) return NativeResult::error("not an Easing");
        return await(startPropertyOperation(a[0], AnimatedProperty::Opacity, LevelChange{0.0f, narrow(a[1].asFloat())}, a[2].asFloat(),
                                            *easing));
    };
    natives["tint_to"] = [this, easingOf, await](NativeContext&, Arguments a) {
        const std::optional<Easing> easing = easingOf(a, 3);
        if (!easing) return NativeResult::error("not an Easing");
        const auto color = parseColorCode(a[1].asString());
        if (!color) return NativeResult::error(concat("'", a[1].asString(), "' is not a colour: write \"#RRGGBB\""));
        return await(startPropertyOperation(a[0], AnimatedProperty::Tint, ColorChange{0, *color}, a[2].asFloat(), *easing));
    };
}

} // namespace schuimm::adventure

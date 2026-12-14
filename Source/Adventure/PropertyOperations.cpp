// Animated entity properties (PropertyOperations.h, Adventure.md "Animated properties"): the
// operations of AdventureContext, their update and lifetime, and the natives that start them.

#include "Adventure/PropertyOperations.h"

#include "Adventure/AdventureContext.h"
#include "Adventure/InterfaceScene.h"
#include "Adventure/Inventory.h"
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

Result<script::CompletionRef> AdventureContext::startPropertyOperation(const Value& targetValue, AnimatedProperty property,
                                                                      PropertyChange change, double seconds, Easing easing)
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
    switch (property) {
    case AnimatedProperty::Position: {
        auto& vector = std::get<VectorChange>(change);
        if (auto status = checkPosition(vector.destination); !status) return std::unexpected(status.error());
        vector.start = positionOf(target->entity, target->scene);
        break;
    }
    default:
        return makeError(ErrorCode::InvalidArgument, concat("the ", animatedPropertyName(property), " cannot be animated yet"));
    }

    // The last request wins: it goes on from where the replaced one is now.
    const script::ObjectRef handle = targetValue.asReference();
    cancelPropertyOperation(handle, property, "replaced");
    // Moving an actor stops its walk, and an approach waiting to confirm its arrival with it.
    if (property == AnimatedProperty::Position && target->entity.actor != nullptr) {
        room::ActorInstance& actor = *target->entity.actor;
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
                                false};
    if (seconds == 0.0) {
        // At once: the destination, and no operation.
        const Status status = setPositionOf(target->entity, target->scene, std::get<VectorChange>(operation.change).destination);
        if (!status) return std::unexpected(status.error());
        return script::CompletionRef{};
    }
    operation.token = script::CompletionToken::create();
    operation.token->setAbandonHandler([this, identity = operation.token.get()] { abandonPropertyOperation(identity); });
    script::CompletionRef token = operation.token;
    propertyOperations_.push_back(std::move(operation));
    return token;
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
            const Vec2 position = vectorAt(std::get<VectorChange>(operation.change), operation.elapsed, operation.duration, operation.easing);
            status = setPositionOf(target->entity, target->scene, position);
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
}

} // namespace schuimm::adventure

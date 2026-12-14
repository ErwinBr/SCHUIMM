#include "Adventure/AdventureContext.h"
#include "Adventure/GameAudio.h"

#include "Adventure/GameResource.h"
#include "Adventure/InterfaceScene.h"
#include "Adventure/Inventory.h"
#include "Adventure/AdventureInterface.h"
#include "Animation/AnimationTime.h"
#include "Animation/ClipEvent.h"
#include "Core/Common/GeometryPredicates.h"
#include "Core/Common/CheckedMath.h"
#include "Core/Common/StringBuilder.h"
#include "RoomGraphics/RoomRenderer.h"
#include "Script/Bytecode/Disassembler.h"
#include "Script/Bytecode/Semantics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <span>
#include <unordered_map>
#include <utility>

namespace schuimm::adventure {

using script::NativeContext;
using script::NativeResult;
using script::Value;

namespace {

// "item 'lamp'", for messages.
std::string describeItem(const ItemInstance& item)
{
    return concat("item '", item.resource->id, "'");
}

// adventure.Direction ordinal -> Facing. Written out: the script enum's order is the interface's
// declaration, not the C++ enum's.
constexpr std::array<room::Facing, 8> directionTable = {
    room::Facing::North,     // NORTH
    room::Facing::NorthEast, // NORTH_EAST
    room::Facing::East,      // EAST
    room::Facing::SouthEast, // SOUTH_EAST
    room::Facing::South,     // SOUTH
    room::Facing::SouthWest, // SOUTH_WEST
    room::Facing::West,      // WEST
    room::Facing::NorthWest, // NORTH_WEST
};

// Script vectors are doubles; engine coordinates floats. Values that do not fit a float (or are
// not finite) are rejected before converting (converting them would be undefined).
std::optional<Vec2> toVec2(const Value& value) noexcept
{
    const auto fits = [](double c) { return std::isfinite(c) && std::fabs(c) <= 1e30; };
    if (!fits(value.vec2X()) || !fits(value.vec2Y())) return std::nullopt;
    return Vec2{static_cast<float>(value.vec2X()), static_cast<float>(value.vec2Y())};
}

std::optional<float> toFloat(double value) noexcept
{
    if (!std::isfinite(value) || std::fabs(value) > 1e30) return std::nullopt;
    return static_cast<float>(value);
}

Value vec2Value(Vec2 v) { return Value::fromVec2(static_cast<double>(v.x), static_cast<double>(v.y)); }

std::string describe(const Value& value)
{
    return concat(toString(value.type()), " reference #", value.asReference().id);
}

NativeResult failure(const Error& error) { return NativeResult::error(error.message); }

} // namespace

room::Facing facingFromDirection(std::uint32_t directionOrdinal) noexcept
{
    return directionOrdinal < directionTable.size() ? directionTable[directionOrdinal] : room::Facing::South;
}

std::uint32_t directionFromFacing(room::Facing facing) noexcept
{
    for (std::uint32_t i = 0; i < directionTable.size(); ++i) {
        if (directionTable[i] == facing) return i;
    }
    return 4; // SOUTH; unreachable: the table covers every facing.
}

AdventureContext::~AdventureContext()
{
    detach();
    cancelAll("destroyed", true);
}

void AdventureContext::cancelAll(const std::string& reason, bool includeInterfaces)
{
    // Speech of the room's entities ends with them; lines without a speaker, and those of items
    // and interface objects, end only with the session (or their caller). So do the runtime
    // speech settings of the entities.
    endSpeechWhere([&](const SpeechLine& line) {
        return includeInterfaces || (!line.speaker.isNull() && !persistentEntity(line.speaker));
    }, false, reason);
    std::erase_if(speechOverrides_, [&](const auto& entry) {
        return includeInterfaces || !persistentEntity(script::ObjectRef{entry.first});
    });
    // Sounds started by the room's and its actors' coroutines stop with the room; the session's
    // play on (until the session ends). Music belongs to no coroutine and is never stopped here.
    if (audio_ != nullptr) {
        audio_->stopOwned([&](script::ExecutionOwner owner) { return includeInterfaces || !isPersistentOwner(owner); }, reason,
                          recorded_);
    }
    // Move the records out first: delivering notifies schedulers, whose abandon handlers may
    // reach the room and report events back here.
    std::vector<Walk> walks = std::move(walks_);
    std::vector<Interaction> interactions = std::move(interactions_);
    std::vector<Playback> playbacks;
    auto firstCancelled = std::stable_partition(playbacks_.begin(), playbacks_.end(), [includeInterfaces](const Playback& p) {
        return p.persistent && !includeInterfaces;
    });
    playbacks.insert(playbacks.end(), std::make_move_iterator(firstCancelled), std::make_move_iterator(playbacks_.end()));
    playbacks_.erase(firstCancelled, playbacks_.end());
    // Animated properties end with their entities: an interface's, its children's and the items'
    // outlive the room.
    std::vector<PropertyOperation> operations;
    auto firstEnded = std::stable_partition(propertyOperations_.begin(), propertyOperations_.end(),
                                            [includeInterfaces](const PropertyOperation& o) { return o.persistent && !includeInterfaces; });
    operations.insert(operations.end(), std::make_move_iterator(firstEnded), std::make_move_iterator(propertyOperations_.end()));
    propertyOperations_.erase(firstEnded, propertyOperations_.end());
    // Captures belong to the session: they end with it (a restart, quit or failure).
    if (includeInterfaces) {
        for (CaptureRequest& request : captures_) {
            request.token->recordCancelled(reason);
            recorded_.push_back(std::move(request.token));
        }
        captures_.clear();
    }
    // The camera's operations and its target belong to the room (its settings are reset when the
    // next room is entered).
    cancelCameraMove(reason);
    cancelCameraZoom(reason);
    cameraDirection_.target = {};
    std::vector<script::CompletionRef> recorded = std::move(recorded_);
    walks_.clear();
    interactions_.clear();
    recorded_.clear();
    for (Walk& walk : walks) walk.token->recordCancelled(reason);
    for (Playback& playback : playbacks) playback.token->recordCancelled(reason);
    for (PropertyOperation& operation : operations) operation.token->recordCancelled(reason);
    for (Interaction& interaction : interactions) interaction.completion->recordCancelled(reason);
    for (const Interaction& interaction : interactions) {
        if (interaction.handler.isValid()) interaction.scheduler->cancel(interaction.handler);
        interaction.completion->deliver();
    }
    // Safe to notify now: rooms are only attached, detached and destroyed between frames.
    for (Walk& walk : walks) walk.token->deliver();
    for (Playback& playback : playbacks) playback.token->deliver();
    for (PropertyOperation& operation : operations) operation.token->deliver();
    for (script::CompletionRef& token : recorded) token->deliver();
}

Vec2 AdventureContext::screenToRoom(Vec2 position) const noexcept
{
    return room_ != nullptr && camera_ != nullptr ? camera_->screenToWorld(position) : position;
}

Vec2 AdventureContext::roomToScreen(Vec2 position) const noexcept
{
    return room_ != nullptr && camera_ != nullptr ? camera_->worldToScreen(position) : position;
}

room::SceneView AdventureContext::sceneView() const noexcept
{
    return room_ != nullptr && camera_ != nullptr ? room::sceneView(*camera_) : room::SceneView{};
}

std::vector<InterfaceScene*> AdventureContext::visibleInterfaces() const
{
    std::vector<InterfaceScene*> visible;
    if (interfaces_ == nullptr) return visible;
    for (const auto& scene : *interfaces_) {
        if (scene->visible()) visible.push_back(scene.get());
    }
    std::stable_sort(visible.begin(), visible.end(), [](const auto* left, const auto* right) {
        return left->order() < right->order();
    });
    return visible;
}

Value AdventureContext::entityAtScreen(Vec2 position) const
{
    if (std::isfinite(position.x) && std::isfinite(position.y)) {
        const auto visible = visibleInterfaces();
        for (auto scene = visible.rbegin(); scene != visible.rend(); ++scene) {
            const auto items = inventory_ != nullptr ? inventory_->presentedItems((*scene)->handle())
                                                    : std::vector<ItemInstance*>{};
            auto hit = (*scene)->pick(position, items);
            if (!hit.target.asReference().isNull()) return std::move(hit.target);
            if (hit.blocked || (*scene)->modal()) return Value::fromObject({});
        }
        if (room_ != nullptr) return room_->entityAt(position, sceneView());
    }
    return Value::fromObject({});
}

Value AdventureContext::mouseOver() const
{
    const auto position = input_.screenPosition();
    return position ? entityAtScreen(*position) : Value::fromObject({});
}

void AdventureContext::detach()
{
    if (room_ != nullptr) {
        room_->setEventListener(nullptr);
        room_ = nullptr;
        input_.roomChanged();
        refreshExternals();
    }
    cancelAll("destroyed");
}

void AdventureContext::setActiveRoom(room::RoomInstance* room)
{
    if (room == room_) return;
    detach();
    room_ = room;
    if (room_ != nullptr) room_->setEventListener(this);
    refreshExternals();
}

void AdventureContext::roomDestroyed()
{
    // The room calls this first thing in its destructor (it already forgot this listener).
    std::erase_if(animationEvents_, [](const AnimationEventRecord& record) { return record.scene == nullptr && !record.item; });
    talkingReleases_.clear(); // Only actors talk; the lines cancelled below queue none (no room).
    room_ = nullptr;
    input_.roomChanged();
    refreshExternals();
    cancelAll("destroyed");
}

void AdventureContext::movementEnded(script::ObjectRef actor, room::MovementRequestId request, room::MovementOutcome outcome)
{
    const auto walk = std::find_if(walks_.begin(), walks_.end(),
                                   [&](const Walk& w) { return w.actor == actor && w.request == request; });
    if (walk == walks_.end()) return; // Not a script's walk (or already ended).
    if (outcome == room::MovementOutcome::Completed) {
        if (walk->target) return; // The final target pose is checked after all actors move.
        walk->token->recordCompleted();
    } else {
        walk->token->recordCancelled(toString(outcome));
    }
    recorded_.push_back(std::move(walk->token));
    walks_.erase(walk);
}

void AdventureContext::playbackEnded(script::ObjectRef entity, bool isActor, std::size_t channel, std::uint64_t generation,
                                     room::PlaybackOutcome outcome)
{
    const auto playback = std::find_if(playbacks_.begin(), playbacks_.end(), [&](const Playback& p) {
        return p.entity == entity && p.actor == isActor && p.channel == channel && p.generation == generation;
    });
    if (playback == playbacks_.end()) return; // Nobody asked for an operation for it.
    if (outcome == room::PlaybackOutcome::Finished) {
        playback->token->recordCompleted();
    } else {
        playback->token->recordCancelled(toString(outcome));
    }
    recorded_.push_back(std::move(playback->token));
    playbacks_.erase(playback);
}

void AdventureContext::animationEvent(script::ObjectRef entity, bool isActor, std::size_t /*channel*/,
                                      std::uint64_t /*generation*/, std::string_view event)
{
    // Only entities with behaviour have handlers: actors and objects, in the room or an
    // interface. Scenery layers (and anything unknown) have none.
    InterfaceScene* scene = nullptr;
    bool item = false;
    if (!isActor && (room_ == nullptr || room_->object(entity) == nullptr)) {
        if (interfaces_ != nullptr) {
            for (const auto& candidate : *interfaces_) {
                if (candidate->object(entity) != nullptr) scene = candidate.get();
            }
        }
        item = scene == nullptr && inventory_ != nullptr && inventory_->find(entity) != nullptr;
        if (scene == nullptr && !item) return;
    }
    if (animationEvents_.size() >= maxPendingAnimationEvents) {
        ++droppedAnimationEvents_;
        return;
    }
    animationEvents_.push_back({entity, isActor, scene, std::string(event), item});
}

void AdventureContext::animationEventsDropped(script::ObjectRef /*entity*/, bool /*isActor*/, std::size_t /*channel*/,
                                              std::uint64_t count)
{
    droppedAnimationEvents_ += count;
}

void AdventureContext::publishAnimationEvents()
{
    if (droppedAnimationEvents_ != 0 && logger_ != nullptr) {
        logger_->warning("Animation", concat(droppedAnimationEvents_, " animation events in one update were not "
                                             "delivered: beyond the limits of ", animation::maxEventsPerAdvance,
                                             " per channel and ", maxPendingAnimationEvents, " in all"));
    }
    droppedAnimationEvents_ = 0;
    // Handlers are only started here (they run in the script update): nothing below changes
    // the entities, so each record resolves as it was recorded.
    std::vector<AnimationEventRecord> events = std::move(animationEvents_);
    animationEvents_.clear();
    for (const AnimationEventRecord& record : events) {
        Entity target;
        if (record.item) {
            target.item = inventory_ != nullptr ? inventory_->find(record.entity) : nullptr;
            script::CompletionRef completion;
            if (target.item != nullptr) (void)dispatchEvent(target, record.event, {}, completion);
            continue;
        }
        if (record.scene != nullptr) {
            target = {.object = record.scene->object(record.entity), .scene = record.scene};
        } else if (room_ != nullptr && record.actor) {
            target.actor = room_->actor(record.entity);
        } else if (room_ != nullptr) {
            target.object = room_->object(record.entity);
        }
        if (target.actor == nullptr && target.object == nullptr) continue;
        // Handlers take no arguments; one that declares parameters fails to start (logged by
        // the script host), like any event dispatched without its arguments.
        script::CompletionRef completion;
        (void)dispatchEvent(target, record.event, {}, completion);
    }
}

Result<ItemInstance*> AdventureContext::resolveItem(const Value& reference) const
{
    if (inventory_ == nullptr) return makeError(ErrorCode::InvalidState, "there is no game-session inventory");
    return inventory_->resolve(reference);
}

Result<AdventureContext::Entity> AdventureContext::resolve(const Value& reference, bool layers) const
{
    if (reference.is(script::ScriptType::Layer) && !layers) {
        return makeError(ErrorCode::InvalidArgument,
                         "scenery layers do not support this operation: they are not interactive (use an object)");
    }
    if (reference.is(script::ScriptType::Item)) {
        auto item = resolveItem(reference);
        if (!item) return std::unexpected(item.error());
        return Entity{.item = *item};
    }
    if (reference.is(script::ScriptType::Object) && interfaces_ != nullptr && !reference.asReference().isNull()) {
        for (const auto& scene : *interfaces_) {
            if (auto* object = scene->object(reference.asReference())) return Entity{.object = object, .scene = scene.get()};
        }
    }
    if (reference.is(script::ScriptType::Layer)) return resolveLayer(reference);
    return resolveRoomEntity(reference);
}

Result<AdventureContext::Entity> AdventureContext::resolveLayer(const Value& reference) const
{
    const script::ObjectRef handle = reference.asReference();
    if (handle.isNull()) return makeError(ErrorCode::InvalidArgument, "the layer reference is null");
    if (interfaces_ != nullptr) {
        for (const auto& scene : *interfaces_) {
            if (auto* layer = scene->layer(handle)) return Entity{.scene = scene.get(), .layer = layer};
        }
    }
    if (room_ != nullptr) {
        if (auto* layer = room_->layer(handle)) return Entity{.layer = layer};
        return makeError(ErrorCode::NotFound,
                         concat(describe(reference), " has expired: it is not in the active room '", room_->resource().id,
                                "' or a loaded interface"));
    }
    return makeError(ErrorCode::NotFound, concat(describe(reference), " has expired: there is no active room"));
}

Result<AdventureContext::Entity> AdventureContext::resolveEventTarget(const Value& reference, bool layers) const
{
    if (!reference.is(script::ScriptType::Interface)) return resolve(reference, layers);
    auto scene = resolveInterface(reference);
    if (!scene) return std::unexpected(scene.error());
    return Entity{.scene = *scene};
}

Result<AdventureContext::Entity> AdventureContext::resolveRoomEntity(const Value& reference) const
{
    if (!reference.is(script::ScriptType::Actor) && !reference.is(script::ScriptType::Object)) {
        return makeError(ErrorCode::InvalidArgument, "this operation requires a room actor or object");
    }
    const script::ObjectRef handle = reference.asReference();
    const bool isActor = reference.is(script::ScriptType::Actor);
    if (handle.isNull()) {
        return makeError(ErrorCode::InvalidArgument, concat("the ", isActor ? "actor" : "object", " reference is null"));
    }
    if (room_ == nullptr) {
        return makeError(ErrorCode::InvalidState, concat("there is no active room (", describe(reference), ")"));
    }
    Entity entity;
    if (isActor) {
        entity.actor = room_->actor(handle);
    } else {
        entity.object = room_->object(handle);
    }
    if (entity.actor == nullptr && entity.object == nullptr) {
        return makeError(ErrorCode::NotFound,
                         concat(describe(reference), " has expired: it is not in the active room '", room_->resource().id, "'"));
    }
    return entity;
}

const room::AnimationChannels& AdventureContext::channelsOf(const Entity& entity) noexcept
{
    return entity.actor != nullptr ? entity.actor->channels()
         : entity.layer != nullptr ? entity.layer->channels()
         : entity.item != nullptr  ? entity.item->animation.channels()
                                   : entity.object->channels();
}

AdventureContext::EventHandler AdventureContext::eventHandler(const Entity& entity, std::string_view event) const
{
    const auto instance = entity.scene != nullptr ? entity.scene->behaviour(entity.object)
                         : entity.item != nullptr ? entity.item->behaviour
                         : entity.actor != nullptr ? room_->actorScript(entity.actor->id())
                                                   : room_->objectScript(entity.object->id());
    if (!instance) return {};
    const auto& program = *instance->globals()->program();
    const auto index = program.findHandler(instance->behaviour(), event);
    return index ? EventHandler{&program.module(), &program.module().functions[*index]} : EventHandler{};
}

Result<std::vector<Value>> AdventureContext::captureEventArguments(
    EventHandler handler, std::string_view event, const NativeContext& context, std::span<const Value> arguments) const
{
    if (handler.function == nullptr) return std::vector<Value>{};
    const auto& parameters = handler.function->parameters;
    if (parameters.size() != arguments.size()) {
        return makeError(ErrorCode::InvalidArgument, concat("event '", event, "' requires ", parameters.size(),
                                                            " explicit arguments, got ", arguments.size()));
    }
    if (context.argumentTypes.size() < arguments.size() || context.module == nullptr) {
        return makeError(ErrorCode::InvalidState, "dynamic event arguments require a typed script call");
    }
    const auto types = context.argumentTypes.last(arguments.size());
    const auto usesEnum = [](script::TypeRef type) {
        return type.kind == script::ScriptType::Enum || type.elementKind == script::ScriptType::Enum;
    };
    std::vector<Value> captured;
    captured.reserve(arguments.size());
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const auto from = types[i];
        const auto to = parameters[i];
        if (from.kind == script::ScriptType::Int && to.kind == script::ScriptType::Float) {
            captured.push_back(Value::fromFloat(static_cast<double>(arguments[i].asInt())));
        } else if (script::isAssignableType(from, to) && arguments[i].matches(to) &&
                   (context.module == handler.module || !usesEnum(to))) {
            captured.push_back(arguments[i]);
        } else {
            return makeError(ErrorCode::InvalidArgument,
                             concat("event '", event, "' argument ", i + 1, " expects ",
                                    script::formatType(*handler.module, to), ", got ",
                                    script::formatType(*context.module, from)));
        }
    }
    return captured;
}

Result<script::DispatchResult> AdventureContext::dispatchEvent(const Entity& target, std::string_view event,
                                                               std::vector<Value> arguments,
                                                               script::CompletionRef& completion)
{
    if (eventHandler(target, event).function == nullptr) return script::DispatchResult{};
    if (!completion) completion = script::CompletionToken::create();
    if (target.scene != nullptr) return target.scene->dispatch(target.object, event, std::move(arguments), completion);
    if (target.item != nullptr) return inventory_->dispatch(*target.item, event, std::move(arguments), completion);
    if (target.actor != nullptr) return room_->dispatchActor(target.actor->id(), event, std::move(arguments), completion);
    return room_->dispatch(target.object->id(), event, std::move(arguments), completion);
}

NativeResult AdventureContext::triggerEvent(NativeContext& context, const Value& target, std::string_view event,
                                            std::span<const Value> arguments)
{
    const auto entity = resolveEventTarget(target);
    if (!entity) return failure(entity.error());
    const auto handler = eventHandler(*entity, event);
    if (handler.function == nullptr) return NativeResult::returnValue(Value::fromBool(false));
    if (context.scheduler == nullptr) return NativeResult::error("triggering an event requires a scheduler");
    auto captured = captureEventArguments(handler, event, context, arguments);
    if (!captured) return failure(captured.error());
    script::CompletionRef completion;
    const auto dispatched = dispatchEvent(*entity, event, std::move(*captured), completion);
    if (!dispatched) return failure(dispatched.error());
    if (!dispatched->handled) return NativeResult::returnValue(Value::fromBool(false));
    return NativeResult::await(std::move(completion), true);
}

NativeResult AdventureContext::walkTo(const Value& actorValue, const Value& destinationValue)
{
    auto entity = resolveRoomEntity(actorValue);
    if (!entity) return failure(entity.error());
    room::ActorInstance& actor = *entity->actor;
    const std::optional<Vec2> destination = toVec2(destinationValue);
    if (!destination) return NativeResult::error("the destination is not a finite position");
    // Scripts always walk to the nearest reachable point; a rejected request changes nothing.
    auto request = room_->walkTo(actor, *destination, navigation::DestinationPolicy::NearestReachable);
    if (!request) return failure(request.error());
    walkStarted(actor);
    if (request->completed) return NativeResult::returnValue(); // Already there.
    return NativeResult::await(watchWalk(actor, request->id), true);
}

NativeResult AdventureContext::forceWalkTo(const Value& actorValue, const Value& destinationValue)
{
    auto entity = resolveRoomEntity(actorValue);
    if (!entity) return failure(entity.error());
    room::ActorInstance& actor = *entity->actor;
    const std::optional<Vec2> destination = toVec2(destinationValue);
    if (!destination) return NativeResult::error("the destination is not a finite position");
    // A straight line, wherever it leads; a rejected request changes nothing.
    auto request = room_->forceWalk(actor, *destination);
    if (!request) return failure(request.error());
    walkStarted(actor);
    if (request->completed) return NativeResult::returnValue(); // Already there.
    return NativeResult::await(watchWalk(actor, request->id), true);
}

script::CompletionRef AdventureContext::watchWalk(room::ActorInstance& actor, room::MovementRequestId request,
                                                   std::optional<Value> target, bool playerInteraction)
{
    auto token = script::CompletionToken::create();
    token->setAbandonHandler([this, identity = token.get()] { abandonWalk(identity); });
    walks_.push_back({actor.handle(), request, token, std::move(target), playerInteraction});
    return token;
}

void AdventureContext::abandonWalk(const script::CompletionToken* identity)
{
    const auto walk = std::find_if(walks_.begin(), walks_.end(),
                                   [identity](const Walk& entry) { return entry.token.get() == identity; });
    if (walk == walks_.end()) return;
    auto* walker = room_ != nullptr ? room_->actor(walk->actor) : nullptr;
    if (walker != nullptr && walker->isWalking() && walker->movement().request == walk->request) {
        walker->stopWalking();
    } else {
        movementEnded(walk->actor, walk->request, room::MovementOutcome::Stopped);
    }
}

AdventureContext::ApproachTarget AdventureContext::approachTarget(const Entity& target)
{
    if (target.scene != nullptr || target.item != nullptr) return {};
    Vec2 origin;
    Vec2 scale{1.0f, 1.0f};
    const room::InteractionPoint* point;
    if (target.actor != nullptr) {
        origin = target.actor->position();
        scale = target.actor->effectiveScale();
        point = &target.actor->resource().interaction[room::facingIndex(target.actor->facing())];
    } else {
        origin = target.object->position();
        point = &target.object->definition().interaction;
    }
    ApproachTarget pose{std::nullopt, point->direction};
    // An actor's interaction offset follows its effective scale, per axis (not its rotation).
    if (point->offset) pose.position = origin + room::scaledBy(*point->offset, scale);
    return pose;
}

Result<script::CompletionRef> AdventureContext::startApproach(room::ActorInstance& actor, const Value& target,
                                                              const Entity& entity, bool playerInteraction)
{
    if (entity.actor == &actor) {
        return makeError(ErrorCode::InvalidArgument, "an actor cannot approach itself");
    }
    const auto pose = approachTarget(entity);
    if (pose.position) {
        auto request = room_->walkTo(actor, *pose.position);
        if (!request) return std::unexpected(request.error());
        walkStarted(actor);
        if (!request->completed) return watchWalk(actor, request->id, target, playerInteraction);
    }
    if (pose.direction) {
        if (auto status = actor.setFacing(*pose.direction); !status) return std::unexpected(status.error());
    }
    return script::CompletionRef{};
}

NativeResult AdventureContext::walkToEntity(const Value& actor, const Value& target)
{
    const auto entity = resolveRoomEntity(actor);
    if (!entity) return failure(entity.error());
    const auto targetEntity = resolve(target);
    if (!targetEntity) return failure(targetEntity.error());
    auto operation = startApproach(*entity->actor, target, *targetEntity);
    if (!operation) return failure(operation.error());
    return *operation ? NativeResult::await(std::move(*operation), true) : NativeResult::returnValue();
}

script::CompletionRef AdventureContext::takeApproach(std::size_t index, room::ActorInstance* actor)
{
    auto walk = std::move(walks_[index]);
    walks_.erase(walks_.begin() + static_cast<std::ptrdiff_t>(index));
    if (actor != nullptr && actor->movement().request == walk.request && actor->isWalking()) actor->stopWalking();
    return std::move(walk.token);
}

void AdventureContext::refreshApproaches(bool confirmArrivals)
{
    if (room_ == nullptr) return;
    constexpr double replanDistance = 4.0; // Room pixels. Use the tighter navigation tolerance at arrival.
    for (std::size_t i = walks_.size(); i-- > 0;) {
        Walk& walk = walks_[i];
        if (!walk.target) continue;
        auto* actor = room_->actor(walk.actor);
        const auto target = resolveRoomEntity(*walk.target);
        if (actor == nullptr || !target || actor->movement().request != walk.request) {
            auto token = takeApproach(i, actor);
            token->recordCancelled(actor == nullptr || !target ? "destroyed" : "replaced");
            recorded_.push_back(std::move(token));
            continue;
        }
        // A frozen actor neither replans nor arrives; once it moves again a target that moved
        // meanwhile is caught by the replan distance below.
        if (frozen(actor->handle().id)) continue;

        const auto pose = approachTarget(*target);
        Status status;
        if (pose.position) {
            const double threshold = actor->isWalking() ? replanDistance : geometryTolerance;
            if (distance(*pose.position, actor->movement().requested) > threshold) {
                // An ended route already reported arrival to the room. Give the new route its
                // own ID and keep the approach token that the script is waiting for.
                auto replanned = actor->isWalking() ? room_->replanWalk(*actor, walk.request, *pose.position)
                                                    : room_->walkTo(*actor, *pose.position);
                if (replanned) {
                    walkStarted(*actor);
                    walk.request = replanned->id;
                } else {
                    status = std::unexpected(replanned.error());
                }
            }
            if (status && (!confirmArrivals || actor->isWalking())) continue;
        }

        const bool playerInteraction = walk.playerInteraction;
        auto token = takeApproach(i, actor);
        if (status && pose.direction) status = actor->setFacing(*pose.direction);
        if (status) {
            if (playerInteraction) interactionArrived(token.get(), pose, *actor);
            token->recordCompleted();
        } else {
            script::ScriptError error;
            error.kind = script::ScriptErrorKind::Native;
            error.message = concat(playerInteraction ? "interact(): " : "walk_to_entity(): ", describe(status.error()));
            token->recordFailed(std::move(error));
        }
        recorded_.push_back(std::move(token));
    }
}

void AdventureContext::prepareApproaches()
{
    refreshApproaches(false);
}

NativeResult AdventureContext::playAnimation(const Value& entityValue, std::string_view name, std::string_view channel)
{
    auto entity = resolve(entityValue, true);
    if (!entity) return failure(entity.error());
    ItemInstance* item = entity->item;
    if (item != nullptr && !item->isAnimated()) {
        // A static item: the documented no-op, an operation that has already completed.
        auto completed = script::CompletionToken::create();
        completed->complete();
        return NativeResult::returnValue(Value::fromOperation(completed));
    }
    const Status status = entity->actor != nullptr ? entity->actor->playAnimation(name, channel)
                        : entity->layer != nullptr ? entity->layer->playAnimation(name, channel)
                        : item != nullptr ? item->animation.play(name, channel, inventory_->reporter(*item), describeItem(*item))
                                          : entity->object->playAnimation(name, channel);
    if (!status) return failure(status.error());
    const room::AnimationChannels& channels = channelsOf(*entity);
    const std::size_t index = *channels.find(channel); // It played, so the channel exists.
    const animation::AnimationPlayer& player = channels.channel(index).player;
    const std::uint64_t generation = player.playbackGeneration();
    const script::ObjectRef handle = entityValue.asReference();
    const bool isActor = entity->actor != nullptr;
    // The same playback continues (the clip was already playing): the same operation.
    for (const Playback& playback : playbacks_) {
        if (playback.entity == handle && playback.actor == isActor && playback.channel == index &&
            playback.generation == generation && playback.token->isPending()) {
            return NativeResult::returnValue(Value::fromOperation(playback.token));
        }
    }
    script::CompletionRef token = script::CompletionToken::create();
    if (player.hasClip() && player.clip().loop()) {
        token->setNotAwaitable(concat("animation '", name, "' loops, so its playback never completes; "
                                      "wait for a non-looping animation, or wait(seconds)"));
    }
    // Interface objects' and items' playbacks outlive the room.
    playbacks_.push_back({handle, isActor, entity->scene != nullptr || item != nullptr, index, generation, token});
    return NativeResult::returnValue(Value::fromOperation(token));
}

void AdventureContext::publish()
{
    refreshApproaches(true);
    publishInteractions();
    // Animation events before the outcomes: an event at the end of a clip comes before the end
    // of its playback (Animation.md, "Animation events").
    publishAnimationEvents();
    // Outcomes were recorded when they happened; this only tells the waiters. Delivering may
    // cancel coroutines, whose abandon handlers can report new events: take the list first.
    std::vector<script::CompletionRef> recorded = std::move(recorded_);
    recorded_.clear();
    for (const script::CompletionRef& token : recorded) token->deliver();
    // A playback nobody can observe (no script value, no waiter) needs no record.
    std::erase_if(playbacks_, [](const Playback& playback) { return playback.token->referenceCount() == 1; });
}

Status AdventureContext::bind(script::NativeRegistry& registry)
{
    return registry.bind(adventureInterface(), implementations());
}

void AdventureContext::setCursorGame(const GameResource* game) noexcept
{
    cursorGame_ = game;
    cursor_.reset();
    cursorItem_ = {};
    cursorPlayer_ = {};
    selectCursor(game != nullptr ? game->defaultCursor : std::nullopt, {});
    cursorVisible_ = true;
}

void AdventureContext::selectCursor(std::optional<std::size_t> cursor, script::ObjectRef item) noexcept
{
    const bool same = cursor == cursor_ && item == cursorItem_ && (cursor || !item.isNull());
    cursor_ = cursor;
    cursorItem_ = item;
    if (same) return;
    const CursorDefinition* definition = cursor && cursorGame_ != nullptr ? &cursorGame_->cursors[*cursor] : nullptr;
    // From its start: a stopped player plays its clip from the beginning; no clip clears it.
    cursorPlayer_.stop();
    (void)cursorPlayer_.play(definition != nullptr && definition->isAnimated() ? definition->resolved
                                                                             : animation::AnimationClipRef{});
}

void AdventureContext::advanceCursor(std::uint64_t flicks) noexcept
{
    // A cursor has no behaviour: nothing is reported (no events, no operations).
    if (cursorPlayer_.hasClip()) (void)cursorPlayer_.advance(flicks);
}

const animation::AnimationPlayer* AdventureContext::cursorPlayback() const noexcept
{
    return cursor_ && cursorPlayer_.hasClip() ? &cursorPlayer_ : nullptr;
}

std::unordered_map<std::string, script::NativeImplementation> AdventureContext::implementations()
{
    using Arguments = std::span<const Value>;
    std::unordered_map<std::string, script::NativeImplementation> natives;
    const auto entityOrFail = [this](const Value& value) { return resolveRoomEntity(value); };
    addInventoryNatives(natives);
    addTextNatives(natives);
    addSpeechNatives(natives);
    addAudioNatives(natives);
    addRoomNatives(natives);
    addFadeNatives(natives);
    addCameraNatives(natives);
    addOperationNatives(natives);
    addInterfaceNatives(natives);
    addPauseNatives(natives);
    addCaptureNatives(natives);
    addAppearanceNatives(natives);
    addEnvironmentNatives(natives);
    addImageNatives(natives);
    addSaveNatives(natives);


    // --- Lookup ---
    natives["get_actor"] = [this](NativeContext&, Arguments a) {
        const room::ActorInstance* actor = room_ != nullptr ? room_->actor(a[0].asString()) : nullptr;
        return NativeResult::returnValue(Value::fromActor(actor != nullptr ? actor->handle() : script::ObjectRef{}));
    };
    natives["get_object"] = [this](NativeContext&, Arguments a) {
        const room::RoomObject* object = room_ != nullptr ? room_->object(a[0].asString()) : nullptr;
        return NativeResult::returnValue(Value::fromObject(object != nullptr ? object->handle() : script::ObjectRef{}));
    };
    natives["get_layer"] = [this](NativeContext&, Arguments a) {
        const room::SceneryLayer* layer = room_ != nullptr ? room_->layer(a[0].asString()) : nullptr;
        return NativeResult::returnValue(Value::fromLayer(layer != nullptr ? layer->handle() : script::ObjectRef{}));
    };
    natives["set_blocks_picking"] = [this](NativeContext&, Arguments a) {
        auto e = resolve(a[0], true);
        if (!e) return failure(e.error());
        e->layer->setBlocksPicking(a[1].asBool());
        return NativeResult::returnValue();
    };
    natives["blocks_picking"] = [this](NativeContext&, Arguments a) {
        auto e = resolve(a[0], true);
        if (!e) return failure(e.error());
        return NativeResult::returnValue(Value::fromBool(e->layer->blocksPicking()));
    };
    // Depth (Rooms.md, "Depth"): room actors, objects and layers only.
    const auto depthEntity = [this](const Value& reference) -> Result<Entity> {
        auto e = resolve(reference, true);
        if (!e) return e;
        if (e->item != nullptr || e->scene != nullptr) {
            return makeError(ErrorCode::InvalidArgument,
                             "depth belongs to room actors, objects and layers: interface scenes and items are ordered by y");
        }
        return e;
    };
    natives["get_depth"] = [depthEntity](NativeContext&, Arguments a) {
        auto e = depthEntity(a[0]);
        if (!e) return failure(e.error());
        const float depth = e->actor != nullptr ? e->actor->depth() : e->layer != nullptr ? e->layer->depth() : e->object->depth();
        return NativeResult::returnValue(Value::fromFloat(static_cast<double>(depth)));
    };
    natives["set_depth"] = [depthEntity](NativeContext&, Arguments a) {
        auto e = depthEntity(a[0]);
        if (!e) return failure(e.error());
        const double requested = a[1].asFloat();
        if (!std::isfinite(requested) || std::fabs(requested) > static_cast<double>(room::maxEntityDepth)) {
            return NativeResult::error(concat("the depth must be finite and within ", static_cast<double>(room::maxEntityDepth),
                                              ", not ", requested));
        }
        const auto depth = static_cast<float>(requested);
        const Status status = e->actor != nullptr ? e->actor->setDepth(depth)
                            : e->layer != nullptr ? e->layer->setDepth(depth)
                                                  : e->object->setDepth(depth);
        return status ? NativeResult::returnValue() : failure(status.error());
    };
    natives["is_valid"] = [this](NativeContext&, Arguments a) {
        const bool valid = a[0].is(script::ScriptType::Room)        ? findRoom(a[0].asReference()) != nullptr
                           : a[0].is(script::ScriptType::Interface) ? resolveInterface(a[0]).has_value()
                                                                    : resolve(a[0], true).has_value();
        return NativeResult::returnValue(Value::fromBool(valid));
    };

    natives["get_entity_at"] = [this](NativeContext&, Arguments a) {
        const auto position = toVec2(a[0]);
        if (!position) return NativeResult::error("the position is not finite");
        // The room point as the room's normal projection shows it: entities with another
        // parallax or zoom factor are picked where they are seen there.
        return NativeResult::returnValue(room_ != nullptr ? room_->entityAt(roomToScreen(*position), sceneView())
                                                          : Value::fromObject({}));
    };

    natives["get_entity_at_screen"] = [this](NativeContext&, Arguments a) {
        const auto position = toVec2(a[0]);
        if (!position) return NativeResult::error("the position is not finite");
        return NativeResult::returnValue(entityAtScreen(*position));
    };

    natives["get_mouse_position"] = [this](NativeContext&, Arguments) {
        const auto position = input_.screenPosition();
        return NativeResult::returnValue(vec2Value(room_ != nullptr && position ? screenToRoom(*position) : Vec2{}));
    };
    natives["get_mouse_screen_position"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(vec2Value(input_.screenPosition().value_or(Vec2{})));
    };
    const auto convertPosition = [this](bool toRoom) {
        return [this, toRoom](NativeContext&, Arguments a) {
            const auto position = toVec2(a[0]);
            if (!position) return NativeResult::error("the position is not finite");
            return NativeResult::returnValue(vec2Value(toRoom ? screenToRoom(*position) : roomToScreen(*position)));
        };
    };
    natives["screen_to_room"] = convertPosition(true);
    natives["room_to_screen"] = convertPosition(false);
    natives["get_mouse_over"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(mouseOver());
    };
    natives["is_mouse_down"] = [this](NativeContext&, Arguments a) {
        return NativeResult::returnValue(Value::fromBool(input_.isDown(static_cast<MouseButton>(a[0].enumOrdinal()))));
    };
    natives["is_key_down"] = [this](NativeContext&, Arguments a) {
        return NativeResult::returnValue(Value::fromBool(input_.isDown(static_cast<Key>(a[0].enumOrdinal()))));
    };

    natives["set_cursor"] = [this](NativeContext&, Arguments a) {
        if (a[0].is(script::ScriptType::Item)) {
            const auto item = resolveItem(a[0]);
            if (!item) return failure(item.error());
            if (cursorTextureCache_ != nullptr) {
                if (auto status = (*item)->prepareTexture(*cursorTextureCache_); !status) return failure(status.error());
            }
            selectCursor(std::nullopt, (*item)->handle);
            return NativeResult::returnValue();
        }
        const auto id = a[0].asString();
        std::optional<std::size_t> found;
        if (!id.empty()) {
            found = cursorGame_ != nullptr ? cursorGame_->findCursor(id) : std::nullopt;
            if (!found) return NativeResult::error(concat("unknown cursor '", id, "'"));
        }
        selectCursor(found, {});
        return NativeResult::returnValue();
    };
    natives["get_cursor_item"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(Value::fromItem(cursorItem_));
    };
    natives["get_cursor"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(Value::fromString(cursor_ ? cursorGame_->cursors[*cursor_].id : ""));
    };
    natives["set_cursor_visible"] = [this](NativeContext&, Arguments a) {
        cursorVisible_ = a[0].asBool();
        return NativeResult::returnValue();
    };
    natives["is_cursor_visible"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(Value::fromBool(cursorVisible_));
    };

    // --- Entity events ---
    natives["has_event"] = [this](NativeContext&, Arguments a) {
        const auto entity = resolveEventTarget(a[0]);
        if (!entity) return failure(entity.error());
        return NativeResult::returnValue(Value::fromBool(eventHandler(*entity, a[1].asString()).function != nullptr));
    };
    natives["trigger_event"] = [this](NativeContext& context, Arguments a) {
        return triggerEvent(context, a[0], a[1].asString(), a.subspan(2));
    };

    natives["interact"] = [this](NativeContext& context, Arguments a) {
        return interact(context, a[0], a[1], a[2].asString(), a.subspan(3));
    };
    const auto interactionQuery = [this, entityOrFail](bool executing) {
        return [this, entityOrFail, executing](NativeContext&, Arguments a) {
            const auto entity = entityOrFail(a[0]);
            if (!entity) return failure(entity.error());
            return NativeResult::returnValue(Value::fromBool(interactionActive(entity->actor->handle(), executing)));
        };
    };
    natives["is_approaching"] = interactionQuery(false);
    natives["is_interacting"] = interactionQuery(true);
    natives["cancel_interaction"] = [this, entityOrFail](NativeContext&, Arguments a) {
        const auto entity = entityOrFail(a[0]);
        if (!entity) return failure(entity.error());
        cancelInteractions(entity->actor->handle(), InteractionSelection::AllForActor, "cancelled");
        return NativeResult::returnValue();
    };

    // --- Position, visibility and interactivity ---
    natives["get_position"] = [this](NativeContext&, Arguments a) {
        if (a[0].is(script::ScriptType::Interface)) {
            const auto scene = resolveInterface(a[0]);
            return scene ? NativeResult::returnValue(vec2Value((*scene)->position())) : failure(scene.error());
        }
        auto e = resolve(a[0], true);
        if (!e) return failure(e.error());
        if (e->item != nullptr) return NativeResult::returnValue(vec2Value(e->item->position));
        if (e->layer != nullptr) return NativeResult::returnValue(vec2Value(e->layer->position()));
        return NativeResult::returnValue(vec2Value(e->actor != nullptr ? e->actor->position() : e->object->position()));
    };
    natives["set_position"] = [this](NativeContext&, Arguments a) {
        const std::optional<Vec2> position = toVec2(a[1]);
        if (!position) return NativeResult::error("the position is not finite");
        if (a[0].is(script::ScriptType::Interface)) {
            const auto scene = resolveInterface(a[0]);
            if (!scene) return failure(scene.error());
            const auto status = (*scene)->setPosition(*position);
            if (!status) return failure(status.error());
            cancelPropertyOperation(a[0].asReference(), AnimatedProperty::Position, "replaced");
            return NativeResult::returnValue();
        }
        auto e = resolve(a[0], true);
        if (!e) return failure(e.error());
        if (e->item != nullptr) {
            if (std::fabs(position->x) > room::maxActorCoordinate || std::fabs(position->y) > room::maxActorCoordinate) {
                return NativeResult::error("item position exceeds the coordinate range");
            }
            e->item->position = *position;
            cancelPropertyOperation(a[0].asReference(), AnimatedProperty::Position, "replaced");
            return NativeResult::returnValue();
        }
        const Status status = e->actor != nullptr ? e->actor->setPosition(*position)
                            : e->layer != nullptr ? e->layer->setPosition(*position)
                                                  : e->object->setPosition(*position);
        if (!status) return failure(status.error());
        // An explicit position ends the position's operation (move_to).
        cancelPropertyOperation(a[0].asReference(), AnimatedProperty::Position, "replaced");
        return NativeResult::returnValue();
    };
    natives["is_visible"] = [this](NativeContext&, Arguments a) {
        if (a[0].is(script::ScriptType::Interface)) {
            const auto scene = resolveInterface(a[0]);
            if (!scene) return failure(scene.error());
            return NativeResult::returnValue(Value::fromBool((*scene)->visible()));
        }
        auto e = resolve(a[0], true);
        if (!e) return failure(e.error());
        const bool visible = e->item != nullptr    ? e->item->visible
                             : e->layer != nullptr ? e->layer->visible()
                             : e->actor != nullptr ? e->actor->visible()
                                                   : e->object->visible();
        return NativeResult::returnValue(Value::fromBool(visible));
    };
    natives["set_visible"] = [this](NativeContext&, Arguments a) {
        if (a[0].is(script::ScriptType::Interface)) {
            const auto scene = resolveInterface(a[0]);
            if (!scene) return failure(scene.error());
            // An explicit visibility wins over a fade in progress, and shows the scene opaque.
            cancelPropertyOperation(a[0].asReference(), AnimatedProperty::Opacity, "replaced by set_visible()");
            (*scene)->setOpacity(1.0f);
            (*scene)->setVisible(a[1].asBool());
            return NativeResult::returnValue();
        }
        auto e = resolve(a[0], true);
        if (!e) return failure(e.error());
        if (e->item != nullptr) {
            e->item->visible = a[1].asBool();
        } else if (e->layer != nullptr) {
            e->layer->setVisible(a[1].asBool());
        } else if (e->actor != nullptr) {
            e->actor->setVisible(a[1].asBool());
        } else {
            e->object->setVisible(a[1].asBool());
        }
        return NativeResult::returnValue();
    };

    natives["is_interactive"] = [this](NativeContext&, Arguments a) {
        auto e = resolve(a[0]);
        if (!e) return failure(e.error());
        const bool interactive = e->item != nullptr ? e->item->interactive
                                 : e->actor != nullptr ? e->actor->interactive() : e->object->interactive();
        return NativeResult::returnValue(Value::fromBool(interactive));
    };
    natives["set_interactive"] = [this](NativeContext&, Arguments a) {
        auto e = resolve(a[0]);
        if (!e) return failure(e.error());
        if (e->item != nullptr) {
            e->item->interactive = a[1].asBool();
        } else if (e->actor != nullptr) {
            e->actor->setInteractive(a[1].asBool());
        } else {
            e->object->setInteractive(a[1].asBool());
        }
        return NativeResult::returnValue();
    };

    enum class Measurement { Width, Height, Size, Hotspot };
    const auto measurement = [](Extent2D size, Vec2 hotspot, Measurement field) {
        switch (field) {
        case Measurement::Width: return Value::fromInt(size.width);
        case Measurement::Height: return Value::fromInt(size.height);
        case Measurement::Size: return vec2Value({static_cast<float>(size.width), static_cast<float>(size.height)});
        case Measurement::Hotspot: return vec2Value(hotspot);
        }
        return Value{};
    };
    const auto artwork = [this, measurement](Measurement field) {
        return [this, measurement, field](NativeContext&, Arguments args) {
            const auto entity = resolve(args[0], true);
            if (!entity) return failure(entity.error());
            Extent2D size;
            Vec2 hotspot;
            // Objects' and layers' image sizes: their interface's or the room's (items belong to
            // neither, and a session may have no room).
            const auto imageSizes = [&]() -> const auto& {
                return entity->scene != nullptr ? entity->scene->imageSizes() : room_->imageSizes();
            };
            if (const room::ImageOverride* image = entity->object != nullptr ? entity->object->imageOverride() : nullptr) {
                // The image as shown: its display size (whole pixels for the width and height) and
                // the hotspot that keeps the artwork's anchor.
                const Vec2 shown = entity->object->imageHotspot(imageSizes());
                if (field == Measurement::Size) return NativeResult::returnValue(vec2Value(image->size));
                size = {static_cast<int>(std::lround(image->size.x)), static_cast<int>(std::lround(image->size.y))};
                hotspot = shown;
            } else if (entity->item != nullptr && !entity->item->isAnimated()) {
                size = entity->item->resource->size;
                hotspot = entity->item->resource->hotspot;
            } else if (entity->object != nullptr && entity->object->hasText()) {
                // The laid-out text, outline included, rounded up to whole pixels; the hotspot is
                // the object's position within it.
                auto* fonts = entity->scene != nullptr ? entity->scene->textMetrics() : room_->textMetrics();
                if (const auto bounds = entity->object->textBounds(fonts, entity->object->position())) {
                    // Too large to be measured in whole pixels: measured as nothing.
                    const auto width = checkedCeilToInt(static_cast<double>(bounds->width));
                    const auto height = checkedCeilToInt(static_cast<double>(bounds->height));
                    if (width && height) {
                        size = {*width, *height};
                        hotspot = entity->object->position() - Vec2{bounds->x, bounds->y};
                    }
                }
            } else if (entity->actor != nullptr && entity->actor->isRigged()) {
                // Every drawn node sprite in rig space, mirrored as shown (not scaled); the hotspot
                // is the rig's origin within them.
                const float mirror = entity->actor->flipX() ? -1.0f : 1.0f;
                // The pose's limits (Pose.h) keep these well within an int; a size that still
                // could not be represented is measured as nothing, never converted.
                if (const auto bounds = entity->actor->pose().bounds(Transform2D::scaling(mirror, 1.0f))) {
                    const auto width = checkedCeilToInt(static_cast<double>(bounds->width));
                    const auto height = checkedCeilToInt(static_cast<double>(bounds->height));
                    if (width && height && std::isfinite(bounds->x) && std::isfinite(bounds->y)) {
                        size = {*width, *height};
                        hotspot = {-bounds->x, -bounds->y};
                    }
                }
            } else if (const auto shown = channelsOf(*entity).shown()) {
                const auto& frame = *shown->sprite;
                size = {frame.source.width, frame.source.height};
                hotspot = frame.pivot;
            } else if (entity->object != nullptr && entity->object->definition().sprite) {
                const auto& definition = entity->object->definition();
                const auto& sizes = imageSizes();
                if (const auto found = sizes.find(*definition.sprite); found != sizes.end()) size = found->second;
                hotspot = definition.pivot;
            } else if (entity->layer != nullptr && entity->layer->definition().sprite) {
                const auto& definition = entity->layer->definition();
                const auto& sizes = imageSizes();
                if (const auto found = sizes.find(*definition.sprite); found != sizes.end()) size = found->second;
                hotspot = definition.pivot;
            }
            return NativeResult::returnValue(measurement(size, hotspot, field));
        };
    };
    const auto screen = [this, measurement](Measurement field) {
        return [this, measurement, field](NativeContext&, Arguments) {
            return NativeResult::returnValue(measurement(input_.screenSize(), {}, field));
        };
    };
    natives["get_width"] = artwork(Measurement::Width);
    natives["get_height"] = artwork(Measurement::Height);
    natives["get_size"] = artwork(Measurement::Size);
    natives["get_hotspot"] = artwork(Measurement::Hotspot);
    natives["get_screen_width"] = screen(Measurement::Width);
    natives["get_screen_height"] = screen(Measurement::Height);
    natives["get_screen_size"] = screen(Measurement::Size);

    // --- Direction ---
    natives["get_direction"] = [entityOrFail](NativeContext&, Arguments a) {
        auto e = entityOrFail(a[0]);
        if (!e) return failure(e.error());
        return NativeResult::returnValue(Value::fromEnum(0, directionFromFacing(e->actor->facing())));
    };
    natives["set_direction"] = [entityOrFail](NativeContext&, Arguments a) {
        auto e = entityOrFail(a[0]);
        if (!e) return failure(e.error());
        const Status status = e->actor->setFacing(facingFromDirection(a[1].enumOrdinal()));
        return status ? NativeResult::returnValue() : failure(status.error());
    };

    // --- Animation ---
    // The channel is the optional last argument (overloads, AdventureInterface.cpp): without it, base.
    const auto channelArgument = [](Arguments a, std::size_t index) -> std::string_view {
        return a.size() > index ? a[index].asString() : room::baseChannel;
    };
    natives["get_animation"] = [this, channelArgument](NativeContext&, Arguments a) {
        auto e = resolve(a[0], true);
        if (!e) return failure(e.error());
        if (e->item != nullptr && !e->item->isAnimated()) return NativeResult::returnValue(Value::fromString(""));
        if (e->layer != nullptr && !e->layer->isAnimated()) {
            return NativeResult::error(concat("layer '", e->layer->id(), "' has no animations"));
        }
        if (e->object != nullptr && !e->object->isAnimated()) {
            return NativeResult::error(concat("object '", e->object->id(), "' has no animations"));
        }
        const room::AnimationChannels& channels = channelsOf(*e);
        const std::string what = e->actor != nullptr ? concat("actor '", e->actor->id(), "'")
                               : e->layer != nullptr ? concat("layer '", e->layer->id(), "'")
                               : e->item != nullptr  ? describeItem(*e->item)
                                                     : concat("object '", e->object->id(), "'");
        auto index = channels.require(channelArgument(a, 1), what);
        if (!index) return failure(index.error());
        return NativeResult::returnValue(Value::fromString(channels.channel(*index).animation));
    };
    natives["play_animation"] = [this, channelArgument](NativeContext&, Arguments a) {
        return playAnimation(a[0], a[1].asString(), channelArgument(a, 2));
    };
    // Playback controls: stop ends the playback (its waiters are cancelled at the next publish);
    // pause and resume keep it, and none of them affects walking.
    // A static item keeps its documented no-op; an animated one is controlled like an object.
    using Control = Status (*)(const Entity&, std::string_view, const AdventureContext&);
    const auto control = [this, channelArgument](Control apply) {
        return [this, channelArgument, apply](NativeContext&, Arguments a) {
            auto e = resolve(a[0], true);
            if (!e) return failure(e.error());
            if (e->item != nullptr && !e->item->isAnimated()) return NativeResult::returnValue();
            const Status status = apply(*e, channelArgument(a, 1), *this);
            return status ? NativeResult::returnValue() : failure(status.error());
        };
    };
    natives["stop_animation"] = control([](const Entity& e, std::string_view channel, const AdventureContext& self) {
        return e.actor != nullptr ? e.actor->stopAnimation(channel)
             : e.layer != nullptr ? e.layer->stopAnimation(channel)
             : e.item != nullptr  ? e.item->animation.stop(channel, self.inventory_->reporter(*e.item), describeItem(*e.item))
                                  : e.object->stopAnimation(channel);
    });
    natives["pause_animation"] = control([](const Entity& e, std::string_view channel, const AdventureContext&) {
        return e.actor != nullptr ? e.actor->pauseAnimation(channel)
             : e.layer != nullptr ? e.layer->pauseAnimation(channel)
             : e.item != nullptr  ? e.item->animation.pause(channel, describeItem(*e.item))
                                  : e.object->pauseAnimation(channel);
    });
    natives["resume_animation"] = control([](const Entity& e, std::string_view channel, const AdventureContext&) {
        return e.actor != nullptr ? e.actor->resumeAnimation(channel)
             : e.layer != nullptr ? e.layer->resumeAnimation(channel)
             : e.item != nullptr  ? e.item->animation.resume(channel, describeItem(*e.item))
                                  : e.object->resumeAnimation(channel);
    });

    // Playback speed: like the controls, on base or a named channel; a static item keeps its
    // documented no-op (Adventure.md, "Item presentation and layout").
    natives["get_animation_speed"] = [this, channelArgument](NativeContext&, Arguments a) {
        auto e = resolve(a[0], true);
        if (!e) return failure(e.error());
        if (e->item != nullptr && !e->item->isAnimated()) return NativeResult::returnValue(Value::fromFloat(1.0));
        const std::string_view channel = channelArgument(a, 1);
        const Result<std::uint32_t> units = e->actor != nullptr ? e->actor->animationSpeed(channel)
                                          : e->layer != nullptr ? e->layer->animationSpeed(channel)
                                          : e->item != nullptr  ? e->item->animation.speed(channel, describeItem(*e->item))
                                                                : e->object->animationSpeed(channel);
        if (!units) return failure(units.error());
        return NativeResult::returnValue(Value::fromFloat(animation::playbackSpeedValue(*units)));
    };
    natives["set_animation_speed"] = [this, channelArgument](NativeContext&, Arguments a) {
        auto e = resolve(a[0], true);
        if (!e) return failure(e.error());
        const double speed = a[1].asFloat();
        const auto units = animation::playbackSpeedUnits(speed);
        if (!units) {
            return NativeResult::error(concat("the animation speed must be a finite number from ", animation::minPlaybackSpeed,
                                              " to ", animation::maxPlaybackSpeed, ", not ", speed,
                                              " (pause_animation pauses)"));
        }
        if (e->item != nullptr && !e->item->isAnimated()) return NativeResult::returnValue();
        const std::string_view channel = channelArgument(a, 2);
        const Status status = e->actor != nullptr ? e->actor->setAnimationSpeed(channel, *units)
                            : e->layer != nullptr ? e->layer->setAnimationSpeed(channel, *units)
                            : e->item != nullptr  ? e->item->animation.setSpeed(channel, *units, describeItem(*e->item))
                                                  : e->object->setAnimationSpeed(channel, *units);
        return status ? NativeResult::returnValue() : failure(status.error());
    };

    // --- Movement ---
    natives["walk_to"] = [this](NativeContext&, Arguments a) { return walkTo(a[0], a[1]); };
    natives["force_walk_to"] = [this](NativeContext&, Arguments a) { return forceWalkTo(a[0], a[1]); };
    natives["walk_to_entity"] = [this](NativeContext&, Arguments a) { return walkToEntity(a[0], a[1]); };
    natives["stop_walking"] = [this, entityOrFail](NativeContext&, Arguments a) {
        auto e = entityOrFail(a[0]);
        if (!e) return failure(e.error());
        e->actor->stopWalking();
        cancelInteractions(e->actor->handle(), InteractionSelection::PendingForActor, "stopped");
        return NativeResult::returnValue();
    };
    natives["is_walking"] = [entityOrFail](NativeContext&, Arguments a) {
        auto e = entityOrFail(a[0]);
        if (!e) return failure(e.error());
        return NativeResult::returnValue(Value::fromBool(e->actor->isWalking()));
    };

    // --- Scale and speed ---
    const auto actorFloat = [entityOrFail](float (room::ActorInstance::*getter)() const noexcept) {
        return [entityOrFail, getter](NativeContext&, Arguments a) {
            auto e = entityOrFail(a[0]);
            if (!e) return failure(e.error());
            return NativeResult::returnValue(Value::fromFloat(static_cast<double>((e->actor->*getter)())));
        };
    };
    const auto setActorFloat = [entityOrFail](Status (room::ActorInstance::*setter)(float)) {
        return [entityOrFail, setter](NativeContext&, Arguments a) {
            auto e = entityOrFail(a[0]);
            if (!e) return failure(e.error());
            const std::optional<float> value = toFloat(a[1].asFloat());
            if (!value) return NativeResult::error(concat("the value ", script::formatFloat(a[1].asFloat()), " is not valid"));
            const Status status = (e->actor->*setter)(*value);
            return status ? NativeResult::returnValue() : failure(status.error());
        };
    };
    // get_scale, set_scale: AppearanceNatives.cpp; get_effective_scale: EnvironmentNatives.cpp.
    natives["get_walk_speed"] = actorFloat(&room::ActorInstance::walkSpeed);
    natives["set_walk_speed"] = setActorFloat(&room::ActorInstance::setWalkSpeed);

    // Camera: CameraNatives.cpp.
    return natives;
}

} // namespace schuimm::adventure

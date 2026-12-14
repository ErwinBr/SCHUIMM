#include "Room/RoomInstance.h"

#include "Core/Common/Assert.h"
#include "Core/Image/Image.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Common/GeometryPredicates.h"
#include "Room/RoomScript.h"
#include "Room/EntityProjection.h"
#include "Room/SceneComposition.h"
#include "Script/Runtime/EntityHandles.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace schuimm::room {

bool sceneAreaCovers(const HitArea& area, Vec2 point, Vec2 origin, Vec2 scale)
{
    // Scales are positive (validated), so the division is safe; a huge point may still give an
    // infinite local one, which covers nothing.
    const Vec2 local{(point.x - origin.x) / scale.x, (point.y - origin.y) / scale.y};
    if (!std::isfinite(local.x) || !std::isfinite(local.y)) return false;
    if (const auto* rectangle = std::get_if<RectF>(&area)) {
        const auto x = static_cast<double>(local.x) - static_cast<double>(rectangle->x);
        const auto y = static_cast<double>(local.y) - static_cast<double>(rectangle->y);
        return x >= 0.0 && y >= 0.0 && x <= static_cast<double>(rectangle->width) && y <= static_cast<double>(rectangle->height);
    }
    return locatePoint(local, std::get<std::vector<Vec2>>(area)) != PointLocation::Outside;
}

namespace {

// The room's scale map, ready to evaluate (checked to be loaded by create()).
Perspective perspectiveOf(const LoadedRoom& room) noexcept
{
    const auto& map = room.resource->scaleMap;
    if (!map) return {};
    if (map->type == ScaleMap::Type::Linear) return Perspective::linear(*map);
    return Perspective::texture(room.scaleMap, room.resource->size, map->minScale, map->maxScale);
}

} // namespace

Result<std::unique_ptr<RoomInstance>> RoomInstance::create(LoadedRoom room, script::ScriptHost& host,
                                                           std::shared_ptr<script::GlobalState> globals)
{
    if (!room.resource) return makeError(ErrorCode::InvalidArgument, "RoomInstance::create: no room resource");
    if (globals && (!room.script || globals->program() != room.script)) {
        return makeError(ErrorCode::InvalidArgument,
                         concat("room '", room.resource->id, "': the global state belongs to another script"));
    }
    if (room.script && !globals) {
        globals = script::GlobalState::create(room.script);
    }
    if (auto status = validateRoomScript(*room.resource, room.script.get()); !status) {
        return std::unexpected(status.error());
    }
    if (auto status = validateRoomActors(room); !status) {
        return makeError(status.error().code, concat("room '", room.resource->id, "': ", status.error().message));
    }
    // Animated objects need their resolved animations (RoomLibrary::load provides them).
    const auto& definitions = room.resource->objects;
    if (!room.objectAnimations.empty() && room.objectAnimations.size() != definitions.size()) {
        return makeError(ErrorCode::InvalidArgument, concat("room '", room.resource->id, "': ", definitions.size(),
                                                            " objects but ", room.objectAnimations.size(),
                                                            " object animation sets"));
    }
    for (std::size_t i = 0; i < definitions.size(); ++i) {
        const bool resolved = i < room.objectAnimations.size() && room.objectAnimations[i] != nullptr;
        if (definitions[i].animation.has_value() != resolved) {
            return makeError(ErrorCode::InvalidArgument,
                             concat("room '", room.resource->id, "': objects[", i, "] ('", definitions[i].id, "'): ",
                                    resolved ? "animations for a static object" : "the animations are not resolved"));
        }
    }
    const auto& layerDefinitions = room.resource->layers;
    if (!room.layerAnimations.empty() && room.layerAnimations.size() != layerDefinitions.size()) {
        return makeError(ErrorCode::InvalidArgument, concat("room '", room.resource->id, "': ", layerDefinitions.size(),
                                                            " layers but ", room.layerAnimations.size(), " layer animation sets"));
    }
    for (std::size_t i = 0; i < layerDefinitions.size(); ++i) {
        const bool resolved = i < room.layerAnimations.size() && room.layerAnimations[i] != nullptr;
        if (layerDefinitions[i].animation.has_value() != resolved) {
            return makeError(ErrorCode::InvalidArgument,
                             concat("room '", room.resource->id, "': layers[", i, "] ('", layerDefinitions[i].id, "'): ",
                                    resolved ? "animations for a static layer" : "the animations are not resolved"));
        }
    }
    for (const auto& [name, image] : room.resource->lightMaps) {
        const auto map = room.lightMaps.find(name);
        if (map == room.lightMaps.end() || map->second == nullptr || map->second->channels() != EnvironmentMap::Channels::Rgb) {
            return makeError(ErrorCode::InvalidArgument,
                             concat("room '", room.resource->id, "': light map '", name, "' is not loaded"));
        }
    }
    if (const auto& scale = room.resource->scaleMap; scale && scale->type == ScaleMap::Type::Texture &&
        (room.scaleMap == nullptr || room.scaleMap->channels() != EnvironmentMap::Channels::Grey)) {
        return makeError(ErrorCode::InvalidArgument, concat("room '", room.resource->id, "': the scale map image is not loaded"));
    }
    // Every actor is created before the instance exists: a failure publishes nothing.
    const auto& placements = room.resource->actors;
    std::vector<std::unique_ptr<ActorInstance>> actors;
    actors.reserve(placements.size());
    for (std::size_t i = 0; i < placements.size(); ++i) {
        auto actor = ActorInstance::create(placements[i].id, room.actors[i],
                                           placementConfiguration(placements[i], *room.actors[i]),
                                           perspectiveOf(room));
        if (!actor) {
            return makeError(actor.error().code, concat("room '", room.resource->id, "': ", actor.error().message));
        }
        (*actor)->depth_ = EntityDepth::authored(placements[i].depth, false, placements[i].position.y);
        // The placement's appearance, with the manual scale its configuration already gave it.
        const Vec2 scale = (*actor)->appearance_.scale;
        (*actor)->appearance_ = placements[i].appearance;
        (*actor)->appearance_.scale = scale;
        actors.push_back(std::move(*actor));
    }
    return std::unique_ptr<RoomInstance>(new RoomInstance(std::move(room), host, std::move(globals), std::move(actors)));
}

RoomInstance::RoomInstance(LoadedRoom room, script::ScriptHost& host, std::shared_ptr<script::GlobalState> globals,
                           std::vector<std::unique_ptr<ActorInstance>> actors)
    : room_(std::move(room))
    , host_(host)
    , owner_(host.createOwner())
    , pauseKey_(script::allocateEntityHandle().id)
    , pauseable_(room_.resource->pauseable)
    , actors_(std::move(actors))
    , globals_(std::move(globals))
{
    perspective_ = perspectiveOf(room_);
    if (room_.resource->lightMap) {
        [[maybe_unused]] const Status selected = setLightMap(*room_.resource->lightMap);
        SCHUIMM_ASSERT(selected.has_value(), "the loader checked the initial light map");
    }
    const auto& layers = room_.resource->layers;
    layers_.reserve(layers.size());
    for (std::size_t i = 0; i < layers.size(); ++i) {
        layers_.push_back(SceneryLayer::create(layers[i], i < room_.layerAnimations.size() ? room_.layerAnimations[i] : nullptr));
        layers_.back().setPlaybackEventSink(&events_);
    }
    const auto& definitions = room_.resource->objects;
    objects_.reserve(definitions.size());
    for (std::size_t i = 0; i < definitions.size(); ++i) {
        objects_.push_back(RoomObject::create(definitions[i],
                                              i < room_.objectAnimations.size() ? room_.objectAnimations[i] : nullptr));
        objects_.back().setPlaybackEventSink(&events_); // After the copy into the vector (copies report nothing).
    }
    objectScripts_.resize(objects_.size());
    actorScripts_.resize(actors_.size());
    for (std::size_t i = 0; i < actors_.size(); ++i) {
        actorOwners_.push_back(host_.createOwner());
    }
    if (room_.script && room_.resource->script) {
        const std::string_view source = room_.resource->script->view();
        if (const auto behaviour = room_.script->findBehaviour(script::BehaviourKind::Room, source)) {
            auto instance = script::BehaviourInstance::create(globals_, *behaviour);
            SCHUIMM_ASSERT(instance.has_value(), "the room behaviour instance of the room's own script");
            if (instance) roomScript_ = std::move(*instance);
        }
        for (std::size_t i = 0; i < objects_.size(); ++i) {
            const auto behaviour = room_.script->findBehaviour(script::BehaviourKind::Object, source, objects_[i].id());
            if (!behaviour) continue;
            auto instance = script::BehaviourInstance::create(globals_, *behaviour, script::Value::fromObject(objects_[i].handle()));
            SCHUIMM_ASSERT(instance.has_value(), "an object behaviour instance of the room's own script");
            if (instance) objectScripts_[i] = std::move(*instance);
        }
    }
    // Each actor runs its actor resource's "actor:" behaviour, as itself: its own instance
    // variables, its own execution owner.
    for (std::size_t i = 0; i < actors_.size() && room_.script; ++i) {
        const ActorResource& resource = *room_.actors[i];
        if (!resource.script) continue;
        const auto behaviour = room_.script->findBehaviour(script::BehaviourKind::Actor, resource.script->view());
        if (!behaviour) continue; // An actor script without an "actor:" declaration.
        auto instance = script::BehaviourInstance::create(globals_, *behaviour, script::Value::fromActor(actors_[i]->handle()));
        SCHUIMM_ASSERT(instance.has_value(), "an actor behaviour instance of the actor's own script");
        if (instance) actorScripts_[i] = std::move(*instance);
    }
    for (const std::unique_ptr<ActorInstance>& actor : actors_) actor->events_ = &events_;
}

RoomInstance::~RoomInstance()
{
    // Checked in every build: a native of this room's script may be running, and it would go on
    // using a room that no longer exists.
    SCHUIMM_VERIFY(!host_.isUpdating(), "a RoomInstance must not be destroyed while the ScriptHost updates");
    // Listeners learn of the destruction while the room and its entities still exist.
    if (RoomEventListener* listener = events_.listener) {
        events_.listener = nullptr;
        listener->roomDestroyed();
    }
    // Everything the room started, and everything those coroutines spawned.
    host_.cancelOwner(owner_);
    for (const script::ExecutionOwner owner : actorOwners_) host_.cancelOwner(owner);
    for (const std::shared_ptr<script::BehaviourInstance>& instance : actorScripts_) {
        if (instance) instance->expire();
    }
    for (const std::shared_ptr<script::BehaviourInstance>& instance : objectScripts_) {
        if (instance) instance->expire();
    }
    if (roomScript_) roomScript_->expire();
}

std::shared_ptr<script::BehaviourInstance> RoomInstance::objectScript(std::string_view objectId) const
{
    for (std::size_t i = 0; i < objects_.size(); ++i) {
        if (objects_[i].id() == objectId) return objectScripts_[i];
    }
    return nullptr;
}

RoomObject RoomObject::create(const RoomObjectDefinition& definition,
                              std::shared_ptr<const ObjectAnimationSet> animations)
{
    return RoomObject(definition, script::allocateEntityHandle(), std::move(animations));
}

RoomObject::RoomObject(const RoomObjectDefinition& definition, script::ObjectRef handle,
                       std::shared_ptr<const ObjectAnimationSet> animations)
    : name_(definition.name.value_or(definition.id))
    , definition_(&definition)
    , handle_(handle)
    , position_(definition.position)
    , interactive_(definition.interactive)
    , pauseable_(definition.pauseable)
    , depth_(EntityDepth::authored(definition.depth, !definition.depthLine.empty(), definition.position.y))
    , appearance_(definition.appearance)
    , lightMapEnabled_(definition.lightMapEnabled)
    , perspectiveScaling_(definition.perspectiveScale)
    , artwork_(std::move(animations))
    , text_(definition.text)
{
}

AppearanceCapabilities RoomObject::appearanceCapabilities() const noexcept
{
    return {.projection = true, .rotation = true, .flip = !text_.has_value()};
}

Status RoomObject::setAppearance(const Appearance& appearance)
{
    if (auto status = checkAppearance(appearance, appearanceCapabilities(), what()); !status) {
        return makeError(ErrorCode::InvalidArgument, status.error().message);
    }
    appearance_ = appearance;
    return {};
}

std::string RoomObject::what() const
{
    return concat("object '", id(), "'");
}

RoomObject::RoomObject(const RoomObject& other)
    : flags(other.flags)
    , name_(other.name_)
    , definition_(other.definition_)
    , handle_(other.handle_)
    , position_(other.position_)
    , visible_(other.visible_)
    , interactive_(other.interactive_)
    , pauseable_(other.pauseable_)
    , depth_(other.depth_)
    , appearance_(other.appearance_)
    , lightMapEnabled_(other.lightMapEnabled_)
    , perspectiveScaling_(other.perspectiveScaling_)
    , artwork_(other.artwork_)
    , text_(other.text_)
    , image_(other.image_)
{
}

Status RoomObject::setText(TextAppearance text)
{
    if (!text_) return makeError(ErrorCode::InvalidState, concat("object '", id(), "' has no text appearance"));
    if (*text_ == text) return {};
    text_ = std::move(text);
    layout_.reset();
    return {};
}

const TextBlock* RoomObject::textBlock(TextMetricsProvider* fonts) const
{
    if (!text_ || fonts == nullptr) return nullptr;
    if (layout_ && layoutFonts_ == fonts) return &*layout_;
    GlyphMetrics* metrics = fonts->metrics(text_->font);
    if (metrics == nullptr) return nullptr;
    layout_ = layoutTextBlock(*metrics, text_->value, layoutSettings(*text_));
    layoutFonts_ = fonts;
    return &*layout_;
}

std::optional<RectF> RoomObject::textBounds(TextMetricsProvider* fonts, Vec2 anchor) const
{
    const TextBlock* block = textBlock(fonts);
    if (block == nullptr) return std::nullopt;
    const Vec2 topLeft = alignBlock(anchor, block->size, text_->horizontal, text_->vertical);
    return RectF{topLeft.x, topLeft.y, block->size.x, block->size.y};
}

Status RoomObject::setPosition(Vec2 position)
{
    const auto valid = [](float c) { return std::isfinite(c) && std::fabs(c) <= maxActorCoordinate; };
    if (!valid(position.x) || !valid(position.y)) {
        return makeError(ErrorCode::InvalidArgument,
                         concat("object '", id(), "': position (", position.x, ", ", position.y, ") must be finite and within ",
                                static_cast<double>(maxActorCoordinate), " pixels of the origin"));
    }
    position_ = position;
    return {};
}

RoomObject::State RoomObject::captureState() const
{
    State state;
    state.name = name_;
    state.position = position_;
    state.visible = visible_;
    state.interactive = interactive_;
    state.pauseable = pauseable_;
    state.depth = depth_.state();
    state.appearance = appearance_;
    state.lightMapEnabled = lightMapEnabled_;
    state.perspectiveScaling = perspectiveScaling_;
    for (const auto& [flag, value] : flags) state.flags.emplace_back(flag, value);
    state.text = text_;
    state.artwork = artwork_.captureState();
    return state;
}

Status RoomObject::restoreState(const State& state)
{
    const auto fail = [&](std::string_view message) {
        return makeError(ErrorCode::InvalidData, concat("object '", id(), "': ", message));
    };
    const auto valid = [](float c) { return std::isfinite(c) && std::fabs(c) <= maxActorCoordinate; };
    if (!valid(state.position.x) || !valid(state.position.y)) return fail("invalid position");
    if (state.text.has_value() != text_.has_value()) return fail("the text appearance does not match the object");
    if (!EntityDepth::valid(state.depth, !depthLine().empty(), state.position.y)) return fail("invalid depth");
    AppearanceCapabilities allowed = appearanceCapabilities();
    allowed.flip = !state.text.has_value();
    if (auto status = checkAppearance(state.appearance, allowed, what()); !status) return status;
    auto artwork = artwork_.restored(state.artwork, what());
    if (!artwork) return std::unexpected(artwork.error());
    std::map<std::string, bool, std::less<>> restoredFlags;
    for (const auto& [flag, value] : state.flags) {
        if (!restoredFlags.emplace(flag, value).second) return fail(concat("flag '", flag, "' twice"));
    }
    name_ = state.name;
    position_ = state.position;
    visible_ = state.visible;
    interactive_ = state.interactive;
    pauseable_ = state.pauseable;
    depth_.restore(state.depth);
    appearance_ = state.appearance;
    lightMapEnabled_ = state.lightMapEnabled;
    perspectiveScaling_ = state.perspectiveScaling;
    flags = std::move(restoredFlags);
    if (text_ != state.text) {
        text_ = state.text;
        layout_.reset();
    }
    artwork_ = std::move(*artwork);
    return {};
}

Status RoomObject::playAnimation(std::string_view name, std::string_view channel)
{
    return artwork_.play(name, channel, reporter(), what());
}

Status RoomObject::restartAnimation(std::string_view channel)
{
    return artwork_.restart(channel, reporter(), what());
}

Status RoomObject::pauseAnimation(std::string_view channel)
{
    return artwork_.pause(channel, what());
}

Status RoomObject::resumeAnimation(std::string_view channel)
{
    return artwork_.resume(channel, what());
}

Status RoomObject::stopAnimation(std::string_view channel)
{
    return artwork_.stop(channel, reporter(), what());
}

RoomObject* RoomInstance::object(std::string_view id) noexcept
{
    const auto found = std::find_if(objects_.begin(), objects_.end(), [id](const RoomObject& o) { return o.id() == id; });
    return found == objects_.end() ? nullptr : &*found;
}

const RoomObject* RoomInstance::object(std::string_view id) const noexcept
{
    return const_cast<RoomInstance*>(this)->object(id);
}

RoomObject* RoomInstance::object(script::ObjectRef handle) noexcept
{
    if (handle.isNull()) return nullptr;
    const auto found =
        std::find_if(objects_.begin(), objects_.end(), [handle](const RoomObject& o) { return o.handle() == handle; });
    return found == objects_.end() ? nullptr : &*found;
}

const RoomObject* RoomInstance::object(script::ObjectRef handle) const noexcept
{
    return const_cast<RoomInstance*>(this)->object(handle);
}

SceneryLayer* RoomInstance::layer(std::string_view id) noexcept
{
    const auto found = std::ranges::find_if(layers_, [id](const SceneryLayer& l) { return l.id() == id; });
    return found == layers_.end() ? nullptr : &*found;
}

SceneryLayer* RoomInstance::layer(script::ObjectRef handle) noexcept
{
    if (handle.isNull()) return nullptr;
    const auto found = std::ranges::find(layers_, handle, &SceneryLayer::handle);
    return found == layers_.end() ? nullptr : &*found;
}

const SceneryLayer* RoomInstance::layer(script::ObjectRef handle) const noexcept
{
    return const_cast<RoomInstance*>(this)->layer(handle);
}

ActorInstance* RoomInstance::actor(std::string_view id) noexcept
{
    const auto found = std::find_if(actors_.begin(), actors_.end(),
                                    [id](const std::unique_ptr<ActorInstance>& a) { return a->id() == id; });
    return found == actors_.end() ? nullptr : found->get();
}

const ActorInstance* RoomInstance::actor(std::string_view id) const noexcept
{
    return const_cast<RoomInstance*>(this)->actor(id);
}

ActorInstance* RoomInstance::actor(script::ObjectRef handle) noexcept
{
    if (handle.isNull()) return nullptr;
    const auto found = std::find_if(actors_.begin(), actors_.end(),
                                    [handle](const std::unique_ptr<ActorInstance>& a) { return a->handle() == handle; });
    return found == actors_.end() ? nullptr : found->get();
}

const ActorInstance* RoomInstance::actor(script::ObjectRef handle) const noexcept
{
    return const_cast<RoomInstance*>(this)->actor(handle);
}

void RoomInstance::update(double deltaSeconds, bool gamePaused)
{
    // Movement first (positions, facing, walk/idle), then animation: an actor that arrives during
    // this update plays its idle clip for this update's time. Each is advanced exactly once.
    // A frozen actor or object is not advanced at all: its movement, sprite and exact playback
    // position stay as they are.
    // An idle still pending from the last update (a host without the adventure layer's settling
    // after the scripts) is selected first, before anything advances.
    settlePendingIdles();
    if (std::isfinite(deltaSeconds) && deltaSeconds > 0.0) {
        for (const std::unique_ptr<ActorInstance>& actor : actors_) {
            if (!(gamePaused && actor->pauseable())) actor->advanceMovement(deltaSeconds);
        }
    }
    for (const std::unique_ptr<ActorInstance>& actor : actors_) {
        if (!(gamePaused && actor->pauseable())) actor->advanceAnimation(deltaSeconds);
    }
    for (RoomObject& object : objects_) {
        if (!(gamePaused && isPauseable(object))) object.advanceAnimation(deltaSeconds);
    }
    for (SceneryLayer& layer : layers_) {
        if (!(gamePaused && isPauseable(layer))) layer.advanceAnimation(deltaSeconds);
    }
}

Result<MovementRequest> RoomInstance::walkTo(ActorInstance& actor, Vec2 destination, navigation::DestinationPolicy policy)
{
    return planWalk(actor, destination, policy, 0);
}

bool RoomInstance::hasPendingIdles() const noexcept
{
    return std::ranges::any_of(actors_, [](const std::unique_ptr<ActorInstance>& actor) { return actor->pendingIdle(); });
}

void RoomInstance::settlePendingIdles() noexcept
{
    for (const std::unique_ptr<ActorInstance>& actor : actors_) actor->settleIdle();
}

Result<MovementRequest> RoomInstance::forceWalk(ActorInstance& actor, Vec2 destination)
{
    const auto fail = [&actor](ErrorCode code, std::string_view reason) {
        return makeError(code, concat("actor '", actor.id(), "': ", reason));
    };
    if (this->actor(actor.handle()) != &actor) {
        return makeError(ErrorCode::InvalidArgument, concat("actor '", actor.id(), "' is not in room '", resource().id, "'"));
    }
    const auto within = [](float value) {
        return std::isfinite(static_cast<double>(value)) && std::fabs(value) <= maxActorCoordinate;
    };
    if (!within(destination.x) || !within(destination.y)) {
        return fail(ErrorCode::InvalidArgument,
                    concat("the destination is not a finite position within +/-", maxActorCoordinate));
    }
    if (!actor.resource().movement) {
        return fail(ErrorCode::InvalidState, concat("actor resource '", actor.resource().id, "' has no movement configuration"));
    }
    const ActorMovementConfig& config = *actor.resource().movement;
    const ActorResource& resource = actor.resource();
    const Vec2 from = actor.position();
    const MovementRequestId request = allocateMovementRequest();
    const auto facing = facingFromDirection(destination - from);
    if (distance(from, destination) <= geometryTolerance || !facing) {
        if (actor.isWalking()) {
            if (auto idle = resource.resolve(config.idleAnimation, actor.facing()); !idle) {
                return fail(idle.error().code, idle.error().message);
            }
        }
        actor.completeWalk(request, destination, destination, MovementMode::Forced);
        return MovementRequest{request, destination, destination, true};
    }
    // Checked before anything changes: a refused request leaves any walk in progress alone.
    if (auto walk = resource.resolve(config.walkAnimation, *facing); !walk) return fail(walk.error().code, walk.error().message);
    if (auto idle = resource.resolve(config.idleAnimation, *facing); !idle) return fail(idle.error().code, idle.error().message);
    actor.beginWalk(request, destination, destination, {from, destination}, *facing, MovementMode::Forced);
    return MovementRequest{request, destination, destination, false};
}

Result<MovementRequest> RoomInstance::replanWalk(ActorInstance& actor, MovementRequestId request, Vec2 destination)
{
    const auto& movement = actor.movement();
    if (request == 0 || movement.request != request || !actor.isWalking()) {
        return makeError(ErrorCode::InvalidState, concat("actor '", actor.id(), "': the movement request is no longer current"));
    }
    if (movement.mode == MovementMode::Forced) {
        return makeError(ErrorCode::InvalidState, concat("actor '", actor.id(), "': a forced walk is never replanned"));
    }
    return planWalk(actor, destination, navigation::DestinationPolicy::NearestReachable, request);
}

Result<MovementRequest> RoomInstance::planWalk(ActorInstance& actor, Vec2 destination,
                                                navigation::DestinationPolicy policy, MovementRequestId request)
{
    const auto fail = [&actor](ErrorCode code, std::string_view reason) {
        return makeError(code, concat("actor '", actor.id(), "': ", reason));
    };
    if (this->actor(actor.handle()) != &actor) {
        return makeError(ErrorCode::InvalidArgument, concat("actor '", actor.id(), "' is not in room '", resource().id, "'"));
    }
    if (!std::isfinite(static_cast<double>(destination.x)) || !std::isfinite(static_cast<double>(destination.y))) {
        return fail(ErrorCode::InvalidArgument, "the destination is not finite");
    }
    if (!actor.resource().movement) {
        return fail(ErrorCode::InvalidState, concat("actor resource '", actor.resource().id, "' has no movement configuration"));
    }
    const ActorMovementConfig& config = *actor.resource().movement;
    if (!room_.navigation) return fail(ErrorCode::InvalidState, concat("room '", resource().id, "' has no walkable areas"));
    const navigation::NavigationMap& map = *room_.navigation;
    const Vec2 from = actor.position();
    if (!map.contains(from)) {
        return fail(ErrorCode::NotFound,
                    concat("it is at (", from.x, ", ", from.y, "), outside the walkable area, and cannot walk from there"));
    }
    auto resolved = map.resolveDestination(from, destination, policy);
    if (!resolved) return fail(resolved.error().code, resolved.error().message);

    // Everything is checked before anything changes: a failed request leaves the actor (and any
    // walk in progress) as it was.
    const ActorResource& resource = actor.resource();
    const auto idleFacing = [&](Facing facing) -> Status {
        if (auto idle = resource.resolve(config.idleAnimation, facing); !idle) return std::unexpected(idle.error());
        return {};
    };
    const bool replanning = request != 0;
    if (!replanning) request = allocateMovementRequest();
    if (distance(from, *resolved) <= geometryTolerance) {
        if (actor.isWalking()) {
            if (auto status = idleFacing(actor.facing()); !status) return fail(status.error().code, status.error().message);
        }
        actor.completeWalk(request, destination, *resolved);
        return MovementRequest{request, destination, *resolved, true};
    }
    if (replanning && distance(*resolved, actor.movement().resolved) <= geometryTolerance) {
        actor.movement_.updateRequestedDestination(destination);
        return MovementRequest{request, destination, actor.movement().resolved, false};
    }
    auto path = map.findPath(from, *resolved);
    if (!path) return fail(path.error().code, path.error().message);
    std::vector<Facing> facings;
    for (std::size_t i = 1; i < path->waypoints.size(); ++i) {
        if (const auto facing = facingFromDirection(path->waypoints[i] - path->waypoints[i - 1])) facings.push_back(*facing);
    }
    if (facings.empty()) {
        actor.completeWalk(request, destination, *resolved);
        return MovementRequest{request, destination, *resolved, true};
    }
    for (const Facing facing : facings) {
        if (auto walk = resource.resolve(config.walkAnimation, facing); !walk) return fail(walk.error().code, walk.error().message);
        if (auto status = idleFacing(facing); !status) return fail(status.error().code, status.error().message);
    }
    actor.beginWalk(request, destination, *resolved, std::move(path->waypoints), facings.front());
    return MovementRequest{request, destination, *resolved, false};
}


std::vector<ScenePlacement> scenePlacements(std::span<const SceneryLayer> layers, std::span<const RoomObject> objects,
                                             std::size_t additional)
{
    std::vector<ScenePlacement> order;
    order.reserve(layers.size() + objects.size() + additional);
    for (std::size_t i = 0; i < layers.size(); ++i) {
        if (layers[i].visible()) order.push_back({RoomDrawKind::Layer, layers[i].depth(), i, i});
    }
    for (std::size_t i = 0; i < objects.size(); ++i) {
        if (objects[i].visible()) {
            order.push_back({RoomDrawKind::Object, objects[i].depth(), layers.size() + i, i});
        }
    }
    return order;
}

void sortScenePlacements(std::vector<ScenePlacement>& placements)
{
    std::ranges::sort(placements, [](const ScenePlacement& a, const ScenePlacement& b) {
        return sceneDepthBefore(a.depth, a.sequence, b.depth, b.sequence);
    });
}

namespace {

std::optional<RectF> unite(const std::optional<RectF>& a, const std::optional<RectF>& b)
{
    if (!a) return b;
    if (!b) return a;
    const float left = std::min(a->x, b->x);
    const float top = std::min(a->y, b->y);
    const float right = std::max(a->x + a->width, b->x + b->width);
    const float bottom = std::max(a->y + a->height, b->y + b->height);
    return RectF{left, top, right - left, bottom - top};
}

// The bounds of a custom hit area under `transform`: the box of its transformed corners (a
// polygon's points), so a turned area is bounded as tightly as it is drawn.
RectF areaBounds(const HitArea& area, const Transform2D& transform)
{
    std::vector<Vec2> corners;
    if (const auto* rectangle = std::get_if<RectF>(&area)) {
        const float right = rectangle->x + rectangle->width;
        const float bottom = rectangle->y + rectangle->height;
        corners = {{rectangle->x, rectangle->y}, {right, rectangle->y}, {right, bottom}, {rectangle->x, bottom}};
    } else {
        corners = std::get<std::vector<Vec2>>(area);
    }
    Vec2 low = transform.apply(corners.front());
    Vec2 high = low;
    for (const Vec2 corner : corners) {
        const Vec2 p = transform.apply(corner);
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    return {low.x, low.y, high.x - low.x, high.y - low.y};
}


const char* kindName(RoomDrawKind kind) noexcept
{
    switch (kind) {
    case RoomDrawKind::Layer: return "layer";
    case RoomDrawKind::Object: return "object";
    case RoomDrawKind::Actor: return "actor";
    case RoomDrawKind::Item: return "item";
    }
    return "entity";
}

} // namespace

const Appearance& RoomInstance::appearanceOf(const ScenePlacement& item) const noexcept
{
    if (item.kind == RoomDrawKind::Layer) return layers_[item.index].appearance();
    if (item.kind == RoomDrawKind::Object) return objects_[item.index].appearance();
    return actors_[item.index]->appearance();
}

Vec2 RoomInstance::anchorOf(const ScenePlacement& item) const noexcept
{
    if (item.kind == RoomDrawKind::Layer) return layers_[item.index].position();
    if (item.kind == RoomDrawKind::Object) return objects_[item.index].position();
    return actors_[item.index]->position();
}

Transform2D RoomInstance::artworkTransform(const ScenePlacement& item, const SceneView& view) const noexcept
{
    const Appearance& appearance = appearanceOf(item);
    return projectionOf(appearance, view) * rotationAbout(anchorOf(item), appearance.rotation);
}

namespace {

// An object's hit area is local to its position and scales, turns and mirrors with its artwork:
// local -> room-space artwork (before rotation, which artworkTransform adds). `scale` is the
// object's effective scale (manual x perspective, per axis).
Transform2D objectAreaTransform(const RoomObject& object, Vec2 scale) noexcept
{
    const Appearance& a = object.appearance();
    return Transform2D::translation(object.position()) *
           Transform2D::scaling(a.flipX ? -scale.x : scale.x, a.flipY ? -scale.y : scale.y);
}

// The inverse of objectAreaTransform (scales are positive; a mirror is its own inverse).
Vec2 objectAreaLocal(const RoomObject& object, Vec2 point, Vec2 scale) noexcept
{
    const Appearance& a = object.appearance();
    const Vec2 local{(point.x - object.position().x) / scale.x, (point.y - object.position().y) / scale.y};
    return {a.flipX ? -local.x : local.x, a.flipY ? -local.y : local.y};
}

std::optional<RectF> transformed(const Transform2D& transform, const std::optional<RectF>& bounds)
{
    if (!bounds) return std::nullopt;
    return transformedBounds(transform, *bounds);
}

} // namespace

std::optional<RectF> RoomInstance::compositionBounds(const ScenePlacement& item, const SceneView& view) const
{
    const Transform2D toScreen = artworkTransform(item, view);
    // A fully transparent entity is neither drawn nor picked, so it constrains nothing; an object
    // without artwork (a hit-area region) is picked at any opacity and keeps its bounds.
    const bool transparent = appearanceOf(item).opacity <= 0.0f;
    switch (item.kind) {
    case RoomDrawKind::Layer: {
        if (transparent) return std::nullopt;
        const auto sprite = spriteFor(item);
        return sprite ? std::optional<RectF>(transformedBounds(toScreen, sprite->destination)) : std::nullopt;
    }
    case RoomDrawKind::Object: {
        const RoomObject& object = objects_[item.index];
        const auto& area = object.definition().hitArea;
        std::optional<RectF> artwork;
        if (object.showsText()) artwork = objectTextBounds(object);
        else if (const auto sprite = spriteFor(item)) artwork = sprite->destination;
        if (transparent && (artwork || object.showsText())) return std::nullopt;
        const auto areaRect = area ? std::optional<RectF>(areaBounds(*area, toScreen * objectAreaTransform(object, effectiveScale(object))))
                                   : std::nullopt;
        return unite(transformed(toScreen, artwork), areaRect);
    }
    case RoomDrawKind::Actor: {
        if (transparent) return std::nullopt;
        return screenFootprint(*actors_[item.index], view);
    }
    case RoomDrawKind::Item: return std::nullopt;
    }
    return std::nullopt;
}

std::span<const Vec2> RoomInstance::depthLineOf(const ScenePlacement& item) const noexcept
{
    if (item.kind == RoomDrawKind::Layer) return layers_[item.index].depthLine();
    if (item.kind == RoomDrawKind::Object) return objects_[item.index].depthLine();
    return {};
}

std::string RoomInstance::describePlacement(const ScenePlacement& item) const
{
    std::string_view id;
    if (item.kind == RoomDrawKind::Layer) id = layers_[item.index].id();
    else if (item.kind == RoomDrawKind::Object) id = objects_[item.index].id();
    else if (item.kind == RoomDrawKind::Actor) id = actors_[item.index]->id();
    return concat(kindName(item.kind), " '", id, "'");
}

std::vector<ScenePlacement> RoomInstance::sceneOrder(const SceneView& view) const
{
    auto order = scenePlacements(layers_, objects_, actors_.size());
    const auto firstActor = layers_.size() + objects_.size();
    for (std::size_t i = 0; i < actors_.size(); ++i) {
        if (actors_[i]->visible()) order.push_back({RoomDrawKind::Actor, actors_[i]->depth(), firstActor + i, i});
    }
    const bool lines = std::ranges::any_of(order, [this](const ScenePlacement& item) { return !depthLineOf(item).empty(); });
    if (!lines) {
        sortScenePlacements(order); // The ordinary path: no constraints to build.
        return order;
    }

    std::vector<SceneEntry> entries;
    entries.reserve(order.size());
    for (const ScenePlacement& item : order) {
        SceneEntry entry;
        entry.depth = item.depth;
        entry.sequence = item.sequence;
        entry.line = depthLineOf(item);
        const Vec2 position = anchorOf(item);
        const Transform2D projection = projectionOf(appearanceOf(item), view);
        entry.lineOriginX = position.x;
        entry.screenScale = projection.a;
        entry.screenOffset = projection.tx;
        entry.sampleX = projection.apply(position).x;
        entry.bounds = compositionBounds(item, view);
        entries.push_back(entry);
    }
    const SceneComposition composed = composeScene(entries);
    for (const auto& cycle : composed.cycles) {
        std::vector<std::string> names;
        for (std::size_t member : cycle) names.push_back(describePlacement(order[member]));
        std::ranges::sort(names);
        std::string list;
        for (const std::string& name : names) list += (list.empty() ? "" : ", ") + name;
        if (reportedDepthCycles_.insert(list).second) {
            host_.logger().warning("room", concat("room '", resource().id, "': the depth lines of ", list,
                                                  " contradict each other; they are drawn in a fallback order (split the "
                                                  "artwork into more layers to avoid it)"));
        }
    }
    std::vector<ScenePlacement> sorted;
    sorted.reserve(order.size());
    for (std::size_t index : composed.order) sorted.push_back(order[index]);
    return sorted;
}

std::optional<RoomSprite> RoomInstance::sizedSprite(const AssetPath& image, Vec2 position, Vec2 pivot) const
{
    return makeStaticSceneSprite(room_.imageSizes, image, position, pivot);
}

std::optional<RoomSprite> makeStaticSceneSprite(const std::map<AssetPath, Extent2D>& sizes,
                                                const AssetPath& image, Vec2 position, Vec2 pivot)
{
    const auto size = sizes.find(image);
    if (size == sizes.end()) return std::nullopt; // Not loaded through the library.
    const Extent2D extent = size->second;
    return RoomSprite{image, RectI{0, 0, extent.width, extent.height},
                      RectF{position.x - pivot.x, position.y - pivot.y, static_cast<float>(extent.width),
                            static_cast<float>(extent.height)}, false, nullptr};
}

std::optional<RoomSprite> RoomObject::sprite(const std::map<AssetPath, Extent2D>& sizes) const
{
    if (!image_) return artworkSprite(sizes);
    const Vec2 topLeft = position() - imageHotspot(sizes);
    return RoomSprite{std::nullopt, RectI{0, 0, image_->image->width(), image_->image->height()},
                      RectF{topLeft.x, topLeft.y, image_->size.x, image_->size.y}, false, image_->image};
}

void RoomObject::setImage(std::shared_ptr<const Image> image, Vec2 size)
{
    image_ = ImageOverride{std::move(image), size};
}

Vec2 RoomObject::imageHotspot(const std::map<AssetPath, Extent2D>& sizes) const
{
    if (!image_) return {};
    const auto artwork = artworkSprite(sizes);
    if (!artwork || artwork->destination.width <= 0.0f || artwork->destination.height <= 0.0f) return {};
    // The pivot within the authored artwork (the perspective scale and the flips apply to the
    // override as they do to the artwork, about the position).
    const Vec2 pivot = position() - Vec2{artwork->destination.x, artwork->destination.y};
    return {pivot.x * image_->size.x / artwork->destination.width, pivot.y * image_->size.y / artwork->destination.height};
}

std::optional<RoomSprite> RoomObject::artworkSprite(const std::map<AssetPath, Extent2D>& sizes) const
{
    if (auto frame = artwork_.frameSprite(position())) return frame;
    if (definition().sprite) return makeStaticSceneSprite(sizes, *definition().sprite, position(), definition().pivot);
    return std::nullopt;
}

RoomSprite flippedSprite(RoomSprite sprite, Vec2 anchor, bool flipX, bool flipY) noexcept
{
    sprite.destination = mirrored(sprite.destination, anchor, flipX, flipY);
    sprite.flipX = sprite.flipX != flipX;
    sprite.flipY = sprite.flipY != flipY;
    return sprite;
}

std::optional<RoomSprite> RoomInstance::spriteFor(const ScenePlacement& item) const
{
    const auto flipped = [](std::optional<RoomSprite> sprite, Vec2 anchor, const Appearance& a) {
        if (sprite && (a.flipX || a.flipY)) sprite = flippedSprite(std::move(*sprite), anchor, a.flipX, a.flipY);
        return sprite;
    };
    // Scaled about the anchor (the position), then mirrored around it.
    const auto scaled = [](std::optional<RoomSprite> sprite, Vec2 anchor, Vec2 scale) {
        if (sprite) sprite->destination = scaledAbout(sprite->destination, anchor, scale);
        return sprite;
    };
    switch (item.kind) {
    case RoomDrawKind::Layer: {
        const SceneryLayer& layer = layers_[item.index];
        return flipped(scaled(layer.sprite(room_.imageSizes), layer.position(), effectiveScale(layer)), layer.position(),
                       layer.appearance());
    }
    case RoomDrawKind::Object: return objectSprite(objects_[item.index]);
    case RoomDrawKind::Actor: {
        const ActorInstance& actor = *actors_[item.index];
        if (actor.isRigged()) return std::nullopt; // Its node sprites: rigParts.
        return frameSprite(actor.renderState());
    }
    case RoomDrawKind::Item: return std::nullopt;
    }
    return std::nullopt;
}

std::vector<RoomSprite> rigParts(const ActorInstance& actor)
{
    std::vector<RoomSprite> parts;
    if (!actor.isRigged()) return parts;
    const animation::Pose& pose = actor.pose();
    const Transform2D toRoom = actor.rigTransform();
    const auto nodes = pose.nodes();
    parts.reserve(pose.drawOrder().size());
    for (const std::size_t index : pose.drawOrder()) {
        const animation::EvaluatedNode& node = nodes[index];
        const animation::SpriteDefinition& sprite = *node.local.sprite;
        RoomSprite part;
        part.image = sprite.image;
        part.source = sprite.source;
        part.destination = RectF{0.0f, 0.0f, static_cast<float>(sprite.source.width), static_cast<float>(sprite.source.height)};
        part.transform = toRoom * pose.spriteTransform(index);
        part.opacity = node.opacity;
        part.tint = node.tint;
        parts.push_back(std::move(part));
    }
    return parts;
}

Extent2D RoomInstance::imageSize(const AssetPath& path) const noexcept
{
    const auto size = room_.imageSizes.find(path);
    return size != room_.imageSizes.end() ? size->second : Extent2D{};
}

std::optional<RectF> RoomInstance::artworkBounds(const ActorInstance& actor) const
{
    if (actor.isRigged()) return actor.rigBounds();
    if (!actor.channels().shown()) return std::nullopt;
    return frameSprite(actor.renderState()).destination;
}

std::optional<RoomSprite> RoomInstance::objectSprite(const RoomObject& object) const
{
    auto sprite = object.sprite(room_.imageSizes);
    if (!sprite) return sprite;
    sprite->destination = scaledAbout(sprite->destination, object.position(), effectiveScale(object));
    const Appearance& a = object.appearance();
    if (a.flipX || a.flipY) return flippedSprite(std::move(*sprite), object.position(), a.flipX, a.flipY);
    return sprite;
}

std::optional<RectF> RoomInstance::objectTextBounds(const RoomObject& object) const
{
    const auto bounds = object.textBounds(textMetrics_, object.position());
    if (!bounds) return bounds;
    return scaledAbout(*bounds, object.position(), effectiveScale(object));
}

std::optional<RectF> RoomInstance::artworkBounds(const RoomObject& object) const
{
    if (object.showsText()) return objectTextBounds(object);
    if (const auto sprite = objectSprite(object)) return sprite->destination;
    return std::nullopt;
}

namespace {

Vec2 timesPerspective(Vec2 manual, float perspective) noexcept
{
    // Both within [0.001, 1000] (validated): each product is finite and positive.
    return {static_cast<float>(static_cast<double>(manual.x) * static_cast<double>(perspective)),
            static_cast<float>(static_cast<double>(manual.y) * static_cast<double>(perspective))};
}

} // namespace

Vec2 RoomInstance::effectiveScale(const RoomObject& object) const noexcept
{
    return timesPerspective(object.appearance().scale, object.perspectiveScaling() ? perspective_.scale(object.position()) : 1.0f);
}

Vec2 RoomInstance::effectiveScale(const SceneryLayer& layer) const noexcept
{
    return timesPerspective(layer.appearance().scale, layer.perspectiveScaling() ? perspective_.scale(layer.position()) : 1.0f);
}

std::optional<RectF> RoomInstance::turnedArtworkBounds(const ActorInstance& actor) const
{
    // Turned about the ground point like the drawing. A rig is boxed after turning, part by part
    // (Pose::bounds of every sprite corner under the whole transform): boxing it first and
    // turning the box would be larger at any angle that is not a right angle. The projection
    // that follows has no rotation, so the box stays tight.
    const Appearance& a = actor.appearance();
    const Transform2D turn = rotationAbout(actor.position(), a.rotation);
    if (actor.isRigged()) return actor.pose().bounds(turn * actor.rigTransform());
    return transformed(turn, artworkBounds(actor)); // One rectangle: its turned box is exact.
}

std::optional<RectF> RoomInstance::artworkScreenBounds(const ActorInstance& actor, const SceneView& view) const
{
    return transformed(projectionOf(actor.appearance(), view), turnedArtworkBounds(actor));
}

std::optional<RectF> RoomInstance::screenFootprint(const ActorInstance& actor, const SceneView& view) const
{
    // The turned artwork and the turned hit area, each boxed after turning (a box turned after
    // boxing would be larger at any angle that is not a right angle).
    const auto index = static_cast<std::size_t>(std::ranges::find_if(actors_, [&](const auto& a) { return a.get() == &actor; }) -
                                                actors_.begin());
    if (index >= actors_.size()) return std::nullopt;
    const auto& placement = resource().actors[index];
    const auto& area = placement.hitArea ? placement.hitArea : room_.actors[index]->hitArea;
    const Appearance& a = actor.appearance();
    const Vec2 scale = actor.effectiveScale();
    const auto areaRect = area ? std::optional<RectF>(areaBounds(*area, projectionOf(a, view) * rotationAbout(actor.position(), a.rotation) *
                                                                             Transform2D::translation(actor.position()) *
                                                                             Transform2D::scaling(scale.x, scale.y)))
                               : std::nullopt;
    return unite(artworkScreenBounds(actor, view), areaRect);
}

std::optional<RectF> RoomInstance::artworkScreenBounds(const RoomObject& object, const SceneView& view) const
{
    const Appearance& a = object.appearance();
    const Transform2D toScreen = projectionOf(a, view) * rotationAbout(object.position(), a.rotation);
    return transformed(toScreen, artworkBounds(object));
}

Status RoomInstance::setLightMap(std::string_view name)
{
    if (name.empty()) {
        lightMap_.clear();
        activeLightMap_ = nullptr;
        return {};
    }
    const auto found = room_.lightMaps.find(name);
    if (found == room_.lightMaps.end() || !resource().lightMaps.contains(name)) {
        std::string known;
        for (const auto& [declared, image] : resource().lightMaps) known += concat(known.empty() ? "" : ", ", declared);
        return makeError(ErrorCode::NotFound, concat("room '", resource().id, "' has no light map '", name, "'",
                                                     known.empty() ? std::string(" (it declares none)")
                                                                   : concat(" (it declares ", known, ")")));
    }
    lightMap_ = found->first;
    activeLightMap_ = found->second.get();
    return {};
}

LightColor RoomInstance::lightAt(Vec2 position) const noexcept
{
    if (activeLightMap_ == nullptr) return neutralLight;
    return activeLightMap_->sample(resource().size, position);
}

LightColor RoomInstance::lightOf(const ScenePlacement& item) const noexcept
{
    bool enabled = false;
    switch (item.kind) {
    case RoomDrawKind::Layer: enabled = layers_[item.index].lightMapEnabled(); break;
    case RoomDrawKind::Object: enabled = objects_[item.index].lightMapEnabled(); break;
    case RoomDrawKind::Actor: enabled = actors_[item.index]->lightMapEnabled(); break;
    case RoomDrawKind::Item: break;
    }
    return enabled ? lightAt(anchorOf(item)) : neutralLight;
}

RoomDrawList RoomInstance::drawList(const SceneView& view) const
{
    RoomDrawList list;
    const auto order = sceneOrder(view);
    list.items.reserve(order.size());
    const auto styled = [&](RoomDrawItem drawn, const ScenePlacement& item) {
        const Appearance& a = appearanceOf(item);
        if (!a.defaultProjection()) drawn.projection = projectionOf(a, view);
        drawn.anchor = anchorOf(item);
        drawn.rotation = a.rotation;
        drawn.opacity = a.opacity;
        drawn.tint = a.tint;
        drawn.light = lightOf(item);
        if (drawn.text) drawn.textScale = effectiveScale(objects_[item.index]);
        return drawn;
    };
    for (const ScenePlacement& item : order) {
        if (appearanceOf(item).opacity <= 0.0f) continue;
        if (item.kind == RoomDrawKind::Object && objects_[item.index].showsText()) {
            const RoomObject& object = objects_[item.index];
            const TextBlock* block = object.textBlock(textMetrics_);
            const TextAppearance* appearance = object.text();
            if (block == nullptr || appearance == nullptr || block->glyphs.empty()) continue;
            const TextAppearance& text = *appearance;
            RoomDrawItem drawn;
            drawn.kind = item.kind;
            drawn.depth = item.depth;
            drawn.sequence = item.sequence;
            drawn.index = item.index;
            drawn.text = RoomText{&text, block, alignBlock(object.position(), block->size, text.horizontal, text.vertical)};
            list.items.push_back(styled(std::move(drawn), item));
            continue;
        }
        if (item.kind == RoomDrawKind::Actor && actors_[item.index]->isRigged()) {
            auto parts = rigParts(*actors_[item.index]);
            if (parts.empty()) continue;
            RoomDrawItem drawn;
            drawn.kind = item.kind;
            drawn.depth = item.depth;
            drawn.sequence = item.sequence;
            drawn.index = item.index;
            drawn.parts = std::move(parts);
            list.items.push_back(styled(std::move(drawn), item));
            continue;
        }
        if (auto sprite = spriteFor(item)) {
            list.items.push_back(styled({item.kind, item.depth, item.sequence, item.index, std::move(*sprite)}, item));
        }
    }
    return list;
}

bool textCovers(const std::optional<RectF>& bounds, Vec2 point) noexcept
{
    return bounds && bounds->width > 0.0f && bounds->height > 0.0f && point.x >= bounds->x && point.y >= bounds->y &&
           point.x < bounds->x + bounds->width && point.y < bounds->y + bounds->height;
}

namespace {

// Whether `point` falls on a covered pixel of the sprite's source region, as drawn.
template <typename Covers>
bool spriteCovers(const RoomSprite& sprite, Vec2 position, Covers covers)
{
    // Every value is checked before it is converted: a non-finite point or destination, an empty
    // destination or source covers nothing (NaN compares false, so a range test alone lets it in).
    const auto& destination = sprite.destination;
    const auto& source = sprite.source;
    const auto width = static_cast<double>(destination.width);
    const auto height = static_cast<double>(destination.height);
    const auto x = static_cast<double>(position.x) - static_cast<double>(destination.x);
    const auto y = static_cast<double>(position.y) - static_cast<double>(destination.y);
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height)) return false;
    if (!(width > 0.0) || !(height > 0.0) || source.width <= 0 || source.height <= 0) return false;
    if (!(x >= 0.0 && y >= 0.0 && x < width && y < height)) return false;

    // In [0, source size): x / width < 1 (and the products are exact enough), so the conversions
    // are in range; the clamp covers rounding up to the size itself.
    const double columnAt = x / width * source.width;
    const double rowAt = y / height * source.height;
    if (!(columnAt >= 0.0 && columnAt < static_cast<double>(source.width) + 1.0) ||
        !(rowAt >= 0.0 && rowAt < static_cast<double>(source.height) + 1.0)) {
        return false;
    }
    const int column = std::min(static_cast<int>(columnAt), source.width - 1);
    const int row = std::min(static_cast<int>(rowAt), source.height - 1);
    return covers(source.x + (sprite.flipX ? source.width - 1 - column : column),
                  source.y + (sprite.flipY ? source.height - 1 - row : row));
}

} // namespace

bool sceneSpriteCovers(const RoomSprite& sprite, Vec2 position,
                       const std::map<AssetPath, std::shared_ptr<const AlphaMask>>& masks)
{
    if (sprite.dynamic) {
        // A run-time image: its own pixels, with the alpha mask's rule (any alpha covers).
        const Image& image = *sprite.dynamic;
        return spriteCovers(sprite, position, [&image](int x, int y) {
            return x >= 0 && y >= 0 && x < image.width() && y < image.height() && image.pixel(x, y)[3] > 0;
        });
    }
    if (!sprite.image) return false;
    const auto mask = masks.find(*sprite.image);
    return mask != masks.end() && sceneSpriteCovers(sprite, position, *mask->second);
}

bool sceneSpriteCovers(const RoomSprite& sprite, Vec2 position, const AlphaMask& mask)
{
    return spriteCovers(sprite, position, [&mask](int x, int y) { return mask.covers(x, y); });
}

script::Value RoomInstance::entityAt(Vec2 screen, const SceneView& view) const
{
    if (!std::isfinite(screen.x) || !std::isfinite(screen.y)) return script::Value::fromObject({});
    const auto order = sceneOrder(view);
    for (auto entry = order.rbegin(); entry != order.rend(); ++entry) {
        const ScenePlacement& item = *entry;
        const Appearance& appearance = appearanceOf(item);
        // The point in the item's room-space artwork (before rotation and projection).
        const auto inverse = artworkTransform(item, view).inverse();
        if (!inverse) continue;
        const auto mapped = inverse->applyChecked(screen);
        if (!mapped) continue;
        const Vec2 position = *mapped;
        const auto spriteHits = [&] {
            const auto sprite = spriteFor(item);
            return sprite && sceneSpriteCovers(*sprite, position, room_.alphaMasks);
        };
        const bool transparent = appearance.opacity <= 0.0f;
        if (item.kind == RoomDrawKind::Actor) {
            const ActorInstance& actor = *actors_[item.index];
            const auto& placement = resource().actors[item.index];
            const auto& area = placement.hitArea ? placement.hitArea : room_.actors[item.index]->hitArea;
            if (!actor.interactive() || transparent) continue;
            const auto rigHits = [&] {
                // Front to back: the point in each node sprite's pixels (a singular transform,
                // or a point its inverse cannot map to a finite one, covers nothing).
                const auto parts = rigParts(actor);
                for (auto part = parts.rbegin(); part != parts.rend(); ++part) {
                    const auto toSprite = part->transform->inverse();
                    const auto inSprite = toSprite ? toSprite->applyChecked(position) : std::nullopt;
                    if (inSprite && sceneSpriteCovers(*part, *inSprite, room_.alphaMasks)) return true;
                }
                return false;
            };
            if (area ? sceneAreaCovers(*area, position, actor.position(), actor.effectiveScale())
                     : actor.isRigged() ? rigHits() : spriteHits()) {
                return script::Value::fromActor(actor.handle());
            }
        } else if (item.kind == RoomDrawKind::Object) {
            const RoomObject& object = objects_[item.index];
            if (!object.interactive()) continue;
            // An artwork-free region has nothing to make transparent.
            const bool artwork = object.showsText() || object.sprite(room_.imageSizes).has_value();
            if (transparent && artwork) continue;
            const auto& area = object.definition().hitArea;
            if (!area && object.showsText()) {
                // A text object without a hit area: the rectangle of its laid-out text.
                if (textCovers(objectTextBounds(object), position)) {
                    return script::Value::fromObject(object.handle());
                }
                continue;
            }
            const bool hit = area ? sceneAreaCovers(*area, objectAreaLocal(object, position, effectiveScale(object)), {}, Vec2{1.0f, 1.0f})
                                  : spriteHits();
            if (hit) return script::Value::fromObject(object.handle());
        } else if (item.kind == RoomDrawKind::Layer && layers_[item.index].blocksPicking() && !transparent && spriteHits()) {
            break; // Everything behind this layer is occluded at this position.
        }
    }
    return script::Value::fromObject({});
}

Result<script::DispatchResult> RoomInstance::dispatch(std::string_view objectId, std::string_view event,
                                                      std::vector<script::Value> arguments, script::CompletionRef completion)
{
    const RoomObject* target = object(objectId);
    if (target == nullptr) {
        return makeError(ErrorCode::NotFound, concat("room '", resource().id, "' has no object '", objectId, "'"));
    }
    const std::shared_ptr<script::BehaviourInstance> instance = objectScript(objectId);
    if (!instance) return script::DispatchResult{};
    return host_.dispatch(instance, event, std::move(arguments), owner_, std::move(completion), target->handle().id);
}

Result<script::DispatchResult> RoomInstance::dispatchRoom(std::string_view event, std::vector<script::Value> arguments,
                                                          script::CompletionRef completion)
{
    if (!roomScript_) return script::DispatchResult{};
    return host_.dispatch(roomScript_, event, std::move(arguments), owner_, std::move(completion), pauseKey_);
}

Result<script::InvokeResult> RoomInstance::invokeRoom(std::string_view event)
{
    if (!roomScript_) return script::InvokeResult{};
    return host_.invokeNow(roomScript_, event, owner_, pauseKey_);
}

Result<script::CoroutineHandle> RoomInstance::start(std::string_view function, std::vector<script::Value> arguments)
{
    if (!room_.script) {
        return makeError(ErrorCode::NotFound, concat("room '", resource().id, "' has no script (cannot start '", function, "')"));
    }
    return host_.start(globals_, function, std::move(arguments), owner_, script::Suspension::Allowed, {}, pauseKey_);
}

std::size_t RoomInstance::activeCoroutineCount() const
{
    std::size_t count = host_.activeCount(owner_);
    for (const script::ExecutionOwner owner : actorOwners_) count += host_.activeCount(owner);
    return count;
}

std::shared_ptr<script::BehaviourInstance> RoomInstance::actorScript(std::string_view actorId) const
{
    for (std::size_t i = 0; i < actors_.size(); ++i) {
        if (actors_[i]->id() == actorId) return actorScripts_[i];
    }
    return nullptr;
}

script::ExecutionOwner RoomInstance::actorOwner(std::string_view actorId) const
{
    for (std::size_t i = 0; i < actors_.size(); ++i) {
        if (actors_[i]->id() == actorId) return actorOwners_[i];
    }
    return script::noExecutionOwner;
}

Result<script::DispatchResult> RoomInstance::dispatchActor(std::string_view actorId, std::string_view event,
                                                           std::vector<script::Value> arguments, script::CompletionRef completion)
{
    for (std::size_t i = 0; i < actors_.size(); ++i) {
        if (actors_[i]->id() != actorId) continue;
        if (!actorScripts_[i]) return script::DispatchResult{};
        return host_.dispatch(actorScripts_[i], event, std::move(arguments), actorOwners_[i], std::move(completion),
                              actors_[i]->handle().id);
    }
    return makeError(ErrorCode::NotFound, concat("room '", resource().id, "' has no actor '", actorId, "'"));
}

} // namespace schuimm::room

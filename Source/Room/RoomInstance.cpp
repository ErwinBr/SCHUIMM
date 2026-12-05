#include "Room/RoomInstance.h"

#include "Core/Common/Assert.h"
#include "Core/Image/Image.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Common/GeometryPredicates.h"
#include "Room/RoomScript.h"
#include "Script/Runtime/EntityHandles.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace schuimm::room {

bool sceneAreaCovers(const HitArea& area, Vec2 point, Vec2 origin, float scale)
{
    const Vec2 local = (point - origin) / scale;
    if (const auto* rectangle = std::get_if<RectF>(&area)) {
        const auto x = static_cast<double>(local.x) - static_cast<double>(rectangle->x);
        const auto y = static_cast<double>(local.y) - static_cast<double>(rectangle->y);
        return x >= 0.0 && y >= 0.0 && x <= static_cast<double>(rectangle->width) && y <= static_cast<double>(rectangle->height);
    }
    if (!std::isfinite(local.x) || !std::isfinite(local.y)) return false;
    return locatePoint(local, std::get<std::vector<Vec2>>(area)) != PointLocation::Outside;
}

namespace {

RoomSprite frameSprite(ActorRenderState state)
{
    return {std::move(state.image), state.source, state.destination, state.flipX, nullptr};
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
    // Every actor is created before the instance exists: a failure publishes nothing.
    const auto& placements = room.resource->actors;
    std::vector<std::unique_ptr<ActorInstance>> actors;
    actors.reserve(placements.size());
    for (std::size_t i = 0; i < placements.size(); ++i) {
        auto actor = ActorInstance::create(placements[i].id, room.actors[i],
                                           placementConfiguration(placements[i], *room.actors[i]),
                                           room.resource->scaleMap ? &*room.resource->scaleMap : nullptr);
        if (!actor) {
            return makeError(actor.error().code, concat("room '", room.resource->id, "': ", actor.error().message));
        }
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
    , animations_(std::move(animations))
    , text_(definition.text)
{
    if (animations_) {
        // Validated when loading: the default animation exists.
        animation_ = animations_->defaultAnimation;
        const animation::AnimationClipRef* clip = animations_->find(animation_);
        SCHUIMM_ASSERT(clip != nullptr, "the default animation is validated when the room is loaded");
        if (clip != nullptr) player_.play(*clip);
    }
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
    , animations_(other.animations_)
    , animation_(other.animation_)
    , player_(other.player_)
    , clock_(other.clock_)
    , reportedGeneration_(other.reportedGeneration_)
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

void RoomObject::reportPlaybackChange(std::uint64_t before) noexcept
{
    if (player_.playbackGeneration() == before || reportedGeneration_ == before) return;
    reportedGeneration_ = before;
    if (events_ != nullptr) events_->playbackEnded(handle_, false, before, PlaybackOutcome::Replaced);
}

animation::AdvanceResult RoomObject::update(std::uint64_t ticks) noexcept
{
    const animation::AdvanceResult result = player_.advance(ticks);
    if (result.finished) {
        reportedGeneration_ = player_.playbackGeneration();
        if (events_ != nullptr) {
            events_->playbackEnded(handle_, false, player_.playbackGeneration(), PlaybackOutcome::Finished);
        }
    }
    return result;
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
    for (const auto& [flag, value] : flags) state.flags.emplace_back(flag, value);
    state.text = text_;
    state.animation = animation_;
    state.playback = player_.state();
    state.clockRemainder = clock_.remainder();
    state.reportedGeneration = reportedGeneration_;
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
    animation::AnimationClipRef clip;
    if (animations_) {
        if (state.playback.hasClip || !state.animation.empty()) {
            const animation::AnimationClipRef* found = animations_->find(state.animation);
            if (found == nullptr) return fail(concat("no animation '", state.animation, "'"));
            if (state.playback.hasClip) clip = *found;
        }
    } else if (!state.animation.empty() || state.playback != animation::AnimationPlayer::State{} || state.reportedGeneration != 0) {
        // (Its clock runs with the room all the same: the remainder is kept.)
        return fail("a static object has no animation state");
    }
    animation::AnimationClock clock;
    if (!clock.restoreRemainder(state.clockRemainder)) return fail("invalid animation clock");
    animation::AnimationPlayer player;
    if (!player.restoreState(clip, state.playback)) return fail("the animation state does not fit its clip");
    std::map<std::string, bool, std::less<>> restoredFlags;
    for (const auto& [flag, value] : state.flags) {
        if (!restoredFlags.emplace(flag, value).second) return fail(concat("flag '", flag, "' twice"));
    }
    name_ = state.name;
    position_ = state.position;
    visible_ = state.visible;
    interactive_ = state.interactive;
    pauseable_ = state.pauseable;
    flags = std::move(restoredFlags);
    if (text_ != state.text) {
        text_ = state.text;
        layout_.reset();
    }
    animation_ = state.animation;
    player_ = std::move(player);
    clock_ = clock;
    reportedGeneration_ = state.reportedGeneration;
    return {};
}

Status RoomObject::requireAnimated(std::string_view operation) const
{
    if (animations_) return {};
    return makeError(ErrorCode::InvalidState,
                     concat("object '", id(), "' has no animations (", operation, " needs an animated object)"));
}

Status RoomObject::playAnimation(std::string_view name)
{
    if (auto status = requireAnimated("playing an animation"); !status) return status;
    const animation::AnimationClipRef* clip = animations_->find(name);
    if (clip == nullptr) {
        return makeError(ErrorCode::NotFound, concat("object '", id(), "' has no animation '", name, "'"));
    }
    const std::uint64_t before = player_.playbackGeneration();
    player_.play(*clip);
    reportPlaybackChange(before);
    animation_ = std::string(name);
    return {};
}

Status RoomObject::restartAnimation()
{
    if (auto status = requireAnimated("restarting an animation"); !status) return status;
    const std::uint64_t before = player_.playbackGeneration();
    player_.restart();
    reportPlaybackChange(before);
    return {};
}

Status RoomObject::pauseAnimation()
{
    if (auto status = requireAnimated("pausing an animation"); !status) return status;
    player_.pause();
    return {};
}

Status RoomObject::resumeAnimation()
{
    if (auto status = requireAnimated("resuming an animation"); !status) return status;
    player_.resume();
    return {};
}

Status RoomObject::stopAnimation()
{
    if (auto status = requireAnimated("stopping an animation"); !status) return status;
    const std::uint64_t before = player_.playbackGeneration();
    player_.stop();
    reportPlaybackChange(before);
    return {};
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
    // this update plays its idle clip for this update's ticks. Each is advanced exactly once.
    // A frozen actor or object is not advanced at all: its movement, frame and the fraction of a
    // tick on its animation clock stay as they are.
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
}

Result<MovementRequest> RoomInstance::walkTo(ActorInstance& actor, Vec2 destination, navigation::DestinationPolicy policy)
{
    return planWalk(actor, destination, policy, 0);
}

Result<MovementRequest> RoomInstance::replanWalk(ActorInstance& actor, MovementRequestId request, Vec2 destination)
{
    const auto& movement = actor.movement();
    if (request == 0 || movement.request != request || !actor.isWalking()) {
        return makeError(ErrorCode::InvalidState, concat("actor '", actor.id(), "': the movement request is no longer current"));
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


std::vector<ScenePlacement> scenePlacements(std::span<const RoomProp> props, std::span<const RoomObject> objects,
                                             std::size_t additional)
{
    std::vector<ScenePlacement> order;
    order.reserve(props.size() + objects.size() + additional);
    for (std::size_t i = 0; i < props.size(); ++i) {
        order.push_back({RoomDrawKind::Prop, props[i].position.y, i, i});
    }
    for (std::size_t i = 0; i < objects.size(); ++i) {
        if (objects[i].visible()) {
            order.push_back({RoomDrawKind::Object, objects[i].position().y, props.size() + i, i});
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

std::vector<ScenePlacement> RoomInstance::sceneOrder() const
{
    auto order = scenePlacements(resource().props, objects_, actors_.size());
    const auto firstActor = resource().props.size() + objects_.size();
    for (std::size_t i = 0; i < actors_.size(); ++i) {
        if (actors_[i]->visible()) order.push_back({RoomDrawKind::Actor, actors_[i]->position().y, firstActor + i, i});
    }
    sortScenePlacements(order);
    return order;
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
    // The pivot within the artwork as drawn (objects are not scaled or flipped).
    const Vec2 pivot = position() - Vec2{artwork->destination.x, artwork->destination.y};
    return {pivot.x * image_->size.x / artwork->destination.width, pivot.y * image_->size.y / artwork->destination.height};
}

std::optional<RoomSprite> RoomObject::artworkSprite(const std::map<AssetPath, Extent2D>& sizes) const
{
    if (player().hasClip()) {
        return frameSprite(makeActorRenderState(player().currentFrame(), position(), 1.0f, false));
    }
    if (definition().sprite) return makeStaticSceneSprite(sizes, *definition().sprite, position(), definition().pivot);
    return std::nullopt;
}

std::optional<RoomSprite> RoomInstance::spriteFor(const ScenePlacement& item) const
{
    switch (item.kind) {
    case RoomDrawKind::Prop: {
        const RoomProp& prop = resource().props[item.index];
        return sizedSprite(prop.sprite, prop.position, prop.pivot);
    }
    case RoomDrawKind::Object: return objects_[item.index].sprite(room_.imageSizes);
    case RoomDrawKind::Actor: return frameSprite(actors_[item.index]->renderState());
    case RoomDrawKind::Item: return std::nullopt;
    }
    return std::nullopt;
}

Extent2D RoomInstance::imageSize(const AssetPath& path) const noexcept
{
    const auto size = room_.imageSizes.find(path);
    return size != room_.imageSizes.end() ? size->second : Extent2D{};
}

std::optional<RectF> RoomInstance::artworkBounds(const ActorInstance& actor) const
{
    if (!actor.player().hasClip()) return std::nullopt;
    return frameSprite(actor.renderState()).destination;
}

std::optional<RectF> RoomInstance::artworkBounds(const RoomObject& object) const
{
    if (object.showsText()) return object.textBounds(textMetrics_, object.position());
    if (const auto sprite = object.sprite(room_.imageSizes)) return sprite->destination;
    return std::nullopt;
}

RoomDrawList RoomInstance::drawList() const
{
    RoomDrawList list;
    if (resource().background) list.background = sizedSprite(*resource().background, {0, 0}, {0, 0});
    const auto order = sceneOrder();
    list.items.reserve(order.size());
    for (const ScenePlacement& item : order) {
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
            list.items.push_back(std::move(drawn));
            continue;
        }
        if (auto sprite = spriteFor(item)) {
            list.items.push_back({item.kind, item.depth, item.sequence, item.index, std::move(*sprite)});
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
    const auto& destination = sprite.destination;
    const auto width = static_cast<double>(destination.width);
    const auto height = static_cast<double>(destination.height);
    const auto x = static_cast<double>(position.x) - static_cast<double>(destination.x);
    const auto y = static_cast<double>(position.y) - static_cast<double>(destination.y);
    if (x < 0.0 || y < 0.0 || x >= width || y >= height) return false;

    const auto& source = sprite.source;
    const int column = std::min(static_cast<int>(x / width * source.width), source.width - 1);
    const int row = std::min(static_cast<int>(y / height * source.height), source.height - 1);
    return covers(source.x + (sprite.flipX ? source.width - 1 - column : column), source.y + row);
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

script::Value RoomInstance::entityAt(Vec2 position) const
{
    if (!std::isfinite(position.x) || !std::isfinite(position.y)) return script::Value::fromObject({});
    const auto spriteHits = [&](const ScenePlacement& item) {
        const auto sprite = spriteFor(item);
        return sprite && sceneSpriteCovers(*sprite, position, room_.alphaMasks);
    };
    const auto hits = [&](const ScenePlacement& item, const std::optional<HitArea>& area, Vec2 origin, float scale) {
        return area ? sceneAreaCovers(*area, position, origin, scale) : spriteHits(item);
    };

    const auto order = sceneOrder();
    for (auto entry = order.rbegin(); entry != order.rend(); ++entry) {
        const ScenePlacement& item = *entry;
        if (item.kind == RoomDrawKind::Actor) {
            const ActorInstance& actor = *actors_[item.index];
            const auto& placement = resource().actors[item.index];
            const auto& area = placement.hitArea ? placement.hitArea : room_.actors[item.index]->hitArea;
            if (actor.interactive() && hits(item, area, actor.position(), actor.effectiveScale())) {
                return script::Value::fromActor(actor.handle());
            }
        } else if (item.kind == RoomDrawKind::Object) {
            const RoomObject& object = objects_[item.index];
            if (object.interactive() && !object.definition().hitArea && object.showsText()) {
                // A text object without a hit area: the rectangle of its laid-out text.
                if (textCovers(object.textBounds(textMetrics_, object.position()), position)) {
                    return script::Value::fromObject(object.handle());
                }
                continue;
            }
            if (object.interactive() && hits(item, object.definition().hitArea, object.position(), 1.0f)) {
                return script::Value::fromObject(object.handle());
            }
        } else if (resource().props[item.index].blocksPicking && spriteHits(item)) {
            break; // Everything behind this prop is occluded at this position.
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

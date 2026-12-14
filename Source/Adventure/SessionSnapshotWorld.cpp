// Session snapshots of the adventure layer (Snapshots.md, "World state"): capturing the world of
// a running session together with its script state, checking a snapshot against the session's
// content, and rebuilding it in a fresh runtime without running any lifecycle handler.

#include "Adventure/AdventureRuntime.h"
#include "Adventure/SaveContainer.h"
#include "Core/Common/Assert.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Text/Utf8.h"
#include "Room/RoomScript.h"
#include "Script/Runtime/EntityHandles.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <unordered_map>

namespace schuimm::adventure {

namespace {

namespace snap = script::snapshot;
using snap::Domain;
using snap::Reference;
using snap::SnapshotId;

constexpr std::size_t index(Domain domain) noexcept { return static_cast<std::size_t>(domain); }

Error ineligible(std::string message)
{
    return snap::toError(snap::Diagnostic{snap::DiagnosticKind::Ineligible, "session", {}, {}, std::move(message)});
}

Error worldInvalid(std::string record, std::string field, std::string message)
{
    return snap::invalid("world", std::move(record), std::move(field), std::move(message));
}

// The domains the host's identities live in (the script's own are the script snapshot's).
constexpr std::array hostDomains{Domain::Actor, Domain::Object,   Domain::Item,  Domain::Interface,       Domain::Sound,
                                 Domain::Room,  Domain::PauseKey, Domain::Owner, Domain::MovementRequest, Domain::Layer};

constexpr bool isEntityDomain(Domain domain) noexcept
{
    return domain == Domain::Actor || domain == Domain::Object || domain == Domain::Item || domain == Domain::Interface;
}

// --- capture ------------------------------------------------------------------------------------

// The live entities of the session by handle, and the pause keys and owners as they are found.
class WorldCaptureMapper final : public snap::CaptureMapper {
public:
    void addLive(Domain domain, std::uint64_t key)
    {
        auto& table = live_[index(domain)];
        table.emplace(key, static_cast<SnapshotId>(table.size()));
    }
    void addOwner(script::ExecutionOwner owner, OwnerRecord record)
    {
        if (owner != script::noExecutionOwner) ownerKinds_.emplace(owner, record);
    }
    void setRoomPauseKey(script::PauseKey key) { roomPauseKey_ = key; }

    // A reference of `domain` to `handle`: null, live (an entity of the session) or stale.
    [[nodiscard]] Reference entity(Domain domain, script::ObjectRef handle)
    {
        if (handle.isNull()) return Reference::null(domain);
        const auto& table = live_[index(domain)];
        if (const auto found = table.find(handle.id); found != table.end()) return Reference::live(domain, found->second);
        return identities_.stale(domain, handle.id);
    }
    [[nodiscard]] bool isLive(Domain domain, std::uint64_t key) const { return live_[index(domain)].contains(key); }
    // The live entity of any domain with `key` as handle, if there is one.
    [[nodiscard]] std::optional<Reference> anyEntity(std::uint64_t key) const
    {
        for (const Domain domain : {Domain::Actor, Domain::Object, Domain::Item, Domain::Interface}) {
            const auto& table = live_[index(domain)];
            if (const auto found = table.find(key); found != table.end()) return Reference::live(domain, found->second);
        }
        return std::nullopt;
    }

    Result<Reference> captureReference(script::ScriptType kind, script::ObjectRef reference) override
    {
        const auto domain = snap::referenceDomain(kind);
        if (!domain) return makeError(ErrorCode::InvalidArgument, "not a reference type");
        return entity(*domain, reference);
    }
    Result<Reference> capturePauseKey(script::PauseKey key) override
    {
        std::optional<PauseKeyRecord> record;
        if (roomPauseKey_ && key == *roomPauseKey_) {
            record = PauseKeyRecord{PauseKeyRecord::Kind::Room, Reference::null(Domain::Actor)};
        } else if (const auto entity = anyEntity(key)) {
            record = PauseKeyRecord{PauseKeyRecord::Kind::Entity, *entity};
        }
        // A destroyed entity's key: it is pauseable and nothing else has it.
        if (!record) return identities_.stale(Domain::PauseKey, key);
        bool created = false;
        const Reference reference = identities_.live(Domain::PauseKey, key, &created);
        if (created) pauseKeys.push_back(*record);
        return reference;
    }
    Result<Reference> captureOwner(script::ExecutionOwner owner) override
    {
        const auto found = ownerKinds_.find(owner);
        if (found == ownerKinds_.end()) return identities_.stale(Domain::Owner, owner);
        bool created = false;
        const Reference reference = identities_.live(Domain::Owner, owner, &created);
        if (created) owners.push_back(found->second);
        return reference;
    }

    // A pause context of the engine (a speech line's): its key as a coroutine's would be.
    [[nodiscard]] Result<snap::PauseRecord> pause(const script::PauseContext& context)
    {
        snap::PauseRecord record;
        record.override = context.override;
        if (context.key == script::pauseKeyGlobal) {
            record.key = snap::PauseRecord::Key::Global;
        } else if (context.key == script::pauseKeyGlobalUnpauseable) {
            record.key = snap::PauseRecord::Key::GlobalUnpauseable;
        } else {
            record.key = snap::PauseRecord::Key::Host;
            auto key = capturePauseKey(context.key);
            if (!key) return std::unexpected(key.error());
            record.hostKey = *key;
        }
        return record;
    }

    [[nodiscard]] std::uint32_t staleCount(Domain domain) const
    {
        return static_cast<std::uint32_t>(identities_.staleCount(domain));
    }

    std::vector<PauseKeyRecord> pauseKeys;
    std::vector<OwnerRecord> owners;

private:
    std::array<std::unordered_map<std::uint64_t, SnapshotId>, snap::domainCount> live_;
    std::unordered_map<script::ExecutionOwner, OwnerRecord> ownerKinds_;
    std::optional<script::PauseKey> roomPauseKey_;
    snap::CaptureIdentities identities_;
};

// --- restoration ---------------------------------------------------------------------------------

// The new session's handles of the snapshot's entities, pause keys and owners. Stale identities
// get fresh handles (and owners) that nothing has.
class WorldRestoreMapper final : public snap::RestoreMapper {
public:
    WorldRestoreMapper(const std::array<std::size_t, snap::domainCount>& live, const std::array<std::size_t, snap::domainCount>& stale,
                       script::ScriptHost& host)
        : identities_(live, stale)
    {
        for (const Domain domain : {Domain::Actor, Domain::Object, Domain::Item, Domain::Interface, Domain::Sound, Domain::Room,
                                    Domain::PauseKey, Domain::Layer}) {
            identities_.setStaleAllocator(domain, [](SnapshotId) { return script::allocateEntityHandle().id; });
        }
        identities_.setStaleAllocator(Domain::MovementRequest, [](SnapshotId) { return room::allocateMovementRequest(); });
        identities_.setStaleAllocator(Domain::Owner, [&host](SnapshotId) { return host.createOwner(); });
    }

    [[nodiscard]] Status bind(Domain domain, SnapshotId id, std::uint64_t key) { return identities_.bindLive(domain, id, key); }
    [[nodiscard]] Status complete() const { return identities_.checkComplete(); }

    [[nodiscard]] Result<script::ObjectRef> handle(const Reference& reference, Domain domain)
    {
        if (reference.isNull()) return script::ObjectRef{};
        auto key = identities_.resolve(reference, domain);
        if (!key) return std::unexpected(key.error());
        return script::ObjectRef{*key};
    }

    Result<script::ObjectRef> restoreReference(script::ScriptType kind, const Reference& reference) override
    {
        const auto domain = snap::referenceDomain(kind);
        if (!domain) return makeError(ErrorCode::InvalidArgument, "not a reference type");
        return handle(reference, *domain);
    }
    Result<script::PauseKey> restorePauseKey(const Reference& reference) override
    {
        return identities_.resolve(reference, Domain::PauseKey);
    }
    Result<script::ExecutionOwner> restoreOwner(const Reference& reference) override
    {
        return identities_.resolve(reference, Domain::Owner);
    }

private:
    snap::RestoreIdentities identities_;
};

// The live and stale counts of every domain a world refers to: the host's from the world, the
// script's own from the script snapshot (its stale coroutines are its own).
snap::ReferenceShape shapeOf(const SessionSnapshot& snapshot)
{
    const WorldSnapshot& world = snapshot.world;
    snap::ReferenceShape shape;
    std::size_t objects = 0;
    std::size_t layers = 0;
    if (world.room) {
        shape.live[index(Domain::Actor)] = world.room->actors.size();
        objects = world.room->objects.size();
        layers = world.room->layers.size();
        for (const ActorRecord& actor : world.room->actors) {
            if (!actor.movementRequest.isNull()) ++shape.live[index(Domain::MovementRequest)];
        }
    }
    for (const InterfaceRecord& scene : world.interfaces) {
        objects += scene.objects.size();
        layers += scene.layers.size();
    }
    shape.live[index(Domain::Object)] = objects;
    shape.live[index(Domain::Layer)] = layers;
    shape.live[index(Domain::Interface)] = world.interfaces.size();
    shape.live[index(Domain::Item)] = world.items.size();
    shape.live[index(Domain::Room)] = world.rooms.size();
    shape.live[index(Domain::Sound)] = snapshot.audio.sounds.size();
    shape.live[index(Domain::PauseKey)] = world.pauseKeys.size();
    shape.live[index(Domain::Owner)] = world.owners.size();
    shape.live[index(Domain::Array)] = snapshot.script.arrays.size();
    shape.live[index(Domain::Image)] = snapshot.script.images.size();
    shape.live[index(Domain::Token)] = snapshot.script.tokens.size();
    shape.live[index(Domain::Behaviour)] = snapshot.script.behaviours.size();
    shape.live[index(Domain::Coroutine)] = snapshot.script.coroutines.size();
    for (const Domain domain : hostDomains) {
        shape.stale[index(domain)] = world.stale[index(domain)];
    }
    shape.stale[index(Domain::Coroutine)] = snapshot.script.staleCoroutines;
    return shape;
}

bool finite(Vec2 v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y); }

// Whether a fade (room, interface, music) can arrive: settled, or moving at no less than a fade
// of maxFadeSeconds would (the rate is fixed when it starts and the distance only shrinks).
bool progresses(float value, float target, double rate) noexcept
{
    if (value == target) return true;
    const double distance = std::fabs(static_cast<double>(target) - static_cast<double>(value));
    return std::isfinite(rate) && rate >= distance / maxFadeSeconds * (1.0 - 1e-6);
}

bool isUnitTarget(float target) noexcept { return target == 0.0f || target == 1.0f; }

Status checkText(const room::TextAppearance& text, const GameFonts& fonts, const std::string& record)
{
    if (!fonts.contains(text.font)) return std::unexpected(worldInvalid(record, "text.font", concat("unknown font '", text.font, "'")));
    const auto length = [](float value, float maximum) { return std::isfinite(value) && value >= 0.0f && value <= maximum; };
    if (text.outlineWidth < 0 || text.outlineWidth > room::maxTextOutlineWidth || !length(text.maxWidth, room::maxTextWidth) ||
        !length(text.lineSpacing, room::maxLineSpacing) || static_cast<int>(text.horizontal) > 2 ||
        static_cast<int>(text.vertical) > 2) {
        return std::unexpected(worldInvalid(record, "text", "out of range"));
    }
    return {};
}

// How far a saved camera operation value (a coordinate or a zoom) may lie from the value
// validation computes for it (cameraPositionAt / cameraZoomAt) and still be the same value. Both
// compute start + (destination - start) * ease(t) in double from float endpoints and round the
// result to float. In double, each step (the subtraction, the product, the sum, and ease()'s own
// few ulps times |destination - start|) errs by at most a few units of DBL_EPSILON times
// |start| + |destination|, and a compiler that contracts the expression (FMA) changes only that;
// 16 of them is generous and still under 1e-5 pixels at coordinates of 1e9. This
// term is taken from the endpoints, not the result, so it also covers cancellation (a movement
// from -1e9 to 1e9 passes 0 with an error of that size). Each machine then rounds to float, by
// at most half a float spacing: one spacing at the larger of the two values covers both. It
// uses only this one component's values, so a large coordinate never loosens another axis.
double interpolationTolerance(float saved, float expected, float start, float destination) noexcept
{
    const double magnitude = std::max(std::fabs(static_cast<double>(saved)), std::fabs(static_cast<double>(expected)));
    const double spacing = static_cast<double>(std::nextafter(static_cast<float>(magnitude), std::numeric_limits<float>::infinity())) - magnitude;
    const double endpoints = std::fabs(static_cast<double>(start)) + std::fabs(static_cast<double>(destination));
    return spacing + 16.0 * std::numeric_limits<double>::epsilon() * endpoints;
}

} // namespace

// --- eligibility ------------------------------------------------------------------------------------

std::optional<std::string> AdventureRuntime::snapshotIneligibility(bool forSave) const
{
    const AdventureContext& context = natives_.context();
    if (host_.isUpdating()) return "the scripts are running (capture between frames)";
    if (failure_ || pendingFailure_) return "the game session has stopped";
    if (context.sessionRequest_ != AdventureContext::SessionRequest::None) return "a restart or quit is pending";
    // A waiting request has no record: only its own controlled capture may see it.
    if (context.loadRequest_) return "a saved game is waiting to be loaded";
    if (context.saveRequest_ && !forSave) return "the game is waiting to be saved";
    if (!interfacesInitialized_) return "the persistent interfaces have not been initialised yet";
    for (const auto& scene : interfaces_) {
        if (scene->lifecycle() != InterfaceScene::Lifecycle::Ready) {
            return concat("the interface '", scene->id(), "' is being initialised or unloaded");
        }
    }
    if (context.inRoomInit_) return "a room's init() is running";
    if (transition_ || context.transitioning_ || context.roomFade_.transitionOwned) return "a room transition is in progress";
    if (!pendingUnloads_.empty() || destroyingTemporaryScenes_) return "interfaces are being unloaded";
    if (!context.captures_.empty()) return "a thumbnail capture is pending";
    // Recorded and published in the same update (never at a boundary).
    if (!context.animationEvents_.empty()) return "animation events are waiting to be delivered";
    // Settled after the scripts of the frame of an arrival (never at a boundary).
    if (room_ && room_->hasPendingIdles()) return "an actor's idle animation is pending";
    // Settled after the scripts of the frame a line ended in (never at a boundary).
    if (!context.talkingReleases_.empty()) return "a talking animation is waiting to be released";
    for (const auto& interaction : context.interactions_) {
        // Queued dispatches run after the script update that queued them (never at a boundary).
        if (interaction.dispatchQueued && interaction.completion->isPending()) return "an interaction is being dispatched";
    }
    return host_.scheduler().snapshotIneligibility();
}

// --- capture -----------------------------------------------------------------------------------------

namespace {

// The captured playback channels of a live actor, object, layer or animated item (null if the id
// names none).
const room::AnimationChannels::State* channelsOf(const WorldSnapshot& world, Domain domain, SnapshotId id)
{
    std::size_t index = static_cast<std::size_t>(id);
    if (domain == Domain::Item) {
        if (index >= world.items.size() || !world.items[index].animation) return nullptr;
        return &world.items[index].animation->channels;
    }
    if (domain == Domain::Actor) {
        if (!world.room || index >= world.room->actors.size()) return nullptr;
        return &world.room->actors[index].state.channels;
    }
    if (domain == Domain::Object) {
        if (world.room) {
            if (index < world.room->objects.size()) return &world.room->objects[index].state.artwork.channels;
            index -= world.room->objects.size();
        }
        for (const InterfaceRecord& scene : world.interfaces) {
            if (index < scene.objects.size()) return &scene.objects[index].state.artwork.channels;
            index -= scene.objects.size();
        }
        return nullptr;
    }
    if (domain != Domain::Layer) return nullptr;
    if (world.room) {
        if (index < world.room->layers.size()) return &world.room->layers[index].state.artwork.channels;
        index -= world.room->layers.size();
    }
    for (const InterfaceRecord& scene : world.interfaces) {
        if (index < scene.layers.size()) return &scene.layers[index].state.artwork.channels;
        index -= scene.layers.size();
    }
    return nullptr;
}

// The index of `name` among the channels (nullopt if there is none of that name).
std::optional<std::size_t> channelIndex(const room::AnimationChannels::State& channels, std::string_view name)
{
    for (std::size_t i = 0; i < channels.channels.size(); ++i) {
        if (channels.channels[i].name == name) return i;
    }
    return std::nullopt;
}

} // namespace

Result<SessionSnapshot> AdventureRuntime::captureSnapshot() { return captureWith(nullptr); }

Result<SessionSnapshot> AdventureRuntime::captureSaveSnapshot()
{
    const auto& request = natives_.context().saveRequest_;
    if (!request) return std::unexpected(ineligible("no save is waiting"));
    return captureWith(request->token.get());
}

Result<SessionSnapshot> AdventureRuntime::captureWith(const script::CompletionToken* saveToken)
{
    if (auto reason = snapshotIneligibility(saveToken != nullptr)) return std::unexpected(ineligible(std::move(*reason)));
    AdventureContext& context = natives_.context();
    SessionSnapshot snapshot;
    WorldSnapshot& world = snapshot.world;

    // The live entities, in the order of their records.
    WorldCaptureMapper mapper;
    for (const auto& room : context.rooms_) {
        mapper.addLive(Domain::Room, room.handle.id);
        world.rooms.push_back(room.id);
    }
    mapper.addOwner(owner_, {OwnerRecord::Kind::Session, 0});
    if (room_) {
        mapper.setRoomPauseKey(room_->pauseKey());
        mapper.addOwner(room_->owner(), {OwnerRecord::Kind::Room, 0});
        const auto actors = room_->actors();
        for (std::size_t i = 0; i < actors.size(); ++i) {
            mapper.addLive(Domain::Actor, actors[i].handle().id);
            if (actors[i].movement().request != 0) mapper.addLive(Domain::MovementRequest, actors[i].movement().request);
            mapper.addOwner(room_->actorOwner(actors[i].id()), {OwnerRecord::Kind::Actor, static_cast<std::uint32_t>(i)});
        }
        for (const room::RoomObject& object : room_->objects()) mapper.addLive(Domain::Object, object.handle().id);
        for (const room::SceneryLayer& layer : room_->layers()) mapper.addLive(Domain::Layer, layer.handle().id);
    }
    for (std::size_t i = 0; i < interfaces_.size(); ++i) {
        const InterfaceScene& scene = *interfaces_[i];
        mapper.addLive(Domain::Interface, scene.handle().id);
        mapper.addOwner(scene.owner(), {OwnerRecord::Kind::Interface, static_cast<std::uint32_t>(i)});
        for (const room::RoomObject& object : scene.objects()) mapper.addLive(Domain::Object, object.handle().id);
        for (const room::SceneryLayer& layer : scene.layers()) mapper.addLive(Domain::Layer, layer.handle().id);
    }
    for (const ItemInstance& item : inventory_.items()) mapper.addLive(Domain::Item, item.handle.id);
    const std::vector<GameAudio::Saved> sounds = audio_->capture();
    for (const GameAudio::Saved& sound : sounds) mapper.addLive(Domain::Sound, sound.handle.id);

    script::snapshot::ScriptCapture capture(host_.scheduler(), globals_, mapper);
    if (!capture.status()) return std::unexpected(capture.status().error());
    const auto behaviour = [&](const std::shared_ptr<script::BehaviourInstance>& instance) -> Result<Reference> {
        if (!instance) return Reference::null(Domain::Behaviour);
        return capture.behaviour(instance);
    };
    const auto token = [&](const script::CompletionRef& completion) { return capture.token(completion.get()); };
    const auto object = [&](const room::RoomObject& entity,
                            const std::shared_ptr<script::BehaviourInstance>& instance) -> Result<ObjectRecord> {
        ObjectRecord record;
        record.id = entity.id();
        record.state = entity.captureState();
        if (const room::ImageOverride* image = entity.imageOverride()) {
            auto reference = capture.image(image->image);
            if (!reference) return std::unexpected(reference.error());
            record.image = *reference;
            record.imageSize = image->size;
        }
        auto reference = behaviour(instance);
        if (!reference) return std::unexpected(reference.error());
        record.behaviour = *reference;
        return record;
    };

    if (room_) {
        RoomRecord room;
        room.id = room_->resource().id;
        room.pauseable = room_->pauseable();
        room.lightMap = room_->lightMap();
        auto own = behaviour(room_->roomScript());
        if (!own) return std::unexpected(own.error());
        room.behaviour = *own;
        for (const room::ActorInstance& actor : room_->actors()) {
            auto reference = behaviour(room_->actorScript(actor.id()));
            if (!reference) return std::unexpected(reference.error());
            ActorRecord record{actor.id(), actor.captureState(), {}, *reference};
            record.movementRequest = mapper.entity(Domain::MovementRequest, script::ObjectRef{record.state.movement.request});
            record.state.movement.request = 0;
            room.actors.push_back(std::move(record));
        }
        for (const room::SceneryLayer& layer : room_->layers()) room.layers.push_back({layer.id(), layer.captureState()});
        for (const room::RoomObject& entity : room_->objects()) {
            auto record = object(entity, room_->objectScript(entity.id()));
            if (!record) return std::unexpected(record.error());
            room.objects.push_back(std::move(*record));
        }
        world.room = std::move(room);
    }
    world.currentRoom = mapper.entity(Domain::Room, context.currentRoom_);
    world.previousRoom = mapper.entity(Domain::Room, context.previousRoom_);
    world.entryObject = mapper.entity(Domain::Object, context.entryObject_);

    for (const auto& scene : interfaces_) {
        const InterfaceScene::State state = scene->captureState();
        InterfaceRecord record;
        record.id = scene->id();
        record.position = state.position;
        record.visible = state.visible;
        record.modal = state.modal;
        record.order = state.order;
        record.pauseable = state.pauseable;
        record.opacity = state.opacity;
        auto own = behaviour(scene->script());
        if (!own) return std::unexpected(own.error());
        record.behaviour = *own;
        for (const room::SceneryLayer& layer : scene->layers()) record.layers.push_back({layer.id(), layer.captureState()});
        for (const room::RoomObject& entity : scene->objects()) {
            auto objectRecord = object(entity, scene->behaviour(&entity));
            if (!objectRecord) return std::unexpected(objectRecord.error());
            record.objects.push_back(std::move(*objectRecord));
        }
        world.interfaces.push_back(std::move(record));
    }

    for (const ItemInstance& item : inventory_.items()) {
        auto reference = behaviour(item.behaviour);
        if (!reference) return std::unexpected(reference.error());
        world.items.push_back({item.resource->id, item.name, item.visible, item.interactive, item.pauseable, item.position,
                               mapper.entity(Domain::Interface, item.scene), *reference, item.appearance,
                               item.isAnimated() ? std::optional(item.animation.captureState()) : std::nullopt});
    }
    for (const script::ObjectRef handle : inventory_.contents()) world.inventory.push_back(mapper.entity(Domain::Item, handle));
    world.inventoryChanged = inventory_.changePending();

    if (const Camera2D* camera = context.camera()) {
        world.camera = CameraRecord{camera->position(), camera->requestedPosition(), camera->zoom()};
    }
    const AdventureContext::CameraDirection& direction = context.cameraDirection_;
    world.cameraTarget = mapper.entity(Domain::Actor, direction.target);
    world.cameraDirection.smoothing = direction.smoothing;
    world.cameraDirection.deadZone = direction.deadZone;
    if (direction.move) {
        const AdventureContext::CameraMove& move = *direction.move;
        auto moveToken = token(move.token);
        if (!moveToken) return std::unexpected(moveToken.error());
        world.cameraDirection.move = CameraMoveRecord{move.start, move.destination, move.duration, move.elapsed,
                                                      static_cast<std::uint8_t>(move.easing), *moveToken};
    }
    if (direction.zoom) {
        const AdventureContext::CameraZoom& zoom = *direction.zoom;
        auto zoomToken = token(zoom.token);
        if (!zoomToken) return std::unexpected(zoomToken.error());
        world.cameraDirection.zoom = CameraZoomRecord{zoom.start, zoom.destination, zoom.duration, zoom.elapsed,
                                                      static_cast<std::uint8_t>(zoom.easing), *zoomToken};
    }
    if (context.cursor_) world.cursor = static_cast<std::uint32_t>(*context.cursor_);
    if (const animation::AnimationPlayer* cursor = context.cursorPlayback()) world.cursorPlayback = cursor->state();
    world.cursorItem = mapper.entity(Domain::Item, context.cursorItem_);
    world.cursorVisible = context.cursorVisible_;

    const AdventureContext::RoomFade& fade = context.roomFade_;
    auto fadeToken = token(fade.token);
    if (!fadeToken) return std::unexpected(fadeToken.error());
    world.roomFade = {fade.amount, fade.target, fade.rate, fade.color, *fadeToken};

    // Overrides of entities that no longer exist can never apply again (handles are never
    // reused): they are left out. Sorted, so equal sessions give equal snapshots.
    for (const auto& [key, override] : context.speechOverrides_) {
        const auto entity = mapper.anyEntity(key);
        if (!entity) continue;
        SpeechOverrideRecord record;
        record.entity = *entity;
        record.font = override.font;
        record.color = override.color;
        record.outlineColor = override.outlineColor;
        record.outlineWidth = override.outlineWidth;
        record.offsetMode = static_cast<std::uint8_t>(override.offsetMode);
        record.offset = override.offset;
        if (override.anchor) record.anchor = SpeechAnchorRecord{override.anchor->position, static_cast<std::uint8_t>(override.anchor->space)};
        world.speechOverrides.push_back(std::move(record));
    }
    std::ranges::sort(world.speechOverrides, [](const SpeechOverrideRecord& a, const SpeechOverrideRecord& b) {
        return std::pair{a.entity.domain, a.entity.id} < std::pair{b.entity.domain, b.entity.id};
    });
    if (context.narrationAnchor_) {
        world.narrationAnchor = SpeechAnchorRecord{context.narrationAnchor_->position, static_cast<std::uint8_t>(context.narrationAnchor_->space)};
    }

    snapshot.lifecycle.started = started_;
    snapshot.playtimeNanoseconds = playtime_;
    auto startOutcome = token(startOutcome_);
    if (!startOutcome) return std::unexpected(startOutcome.error());
    snapshot.lifecycle.startOutcome = *startOutcome;
    auto ready = token(ready_);
    if (!ready) return std::unexpected(ready.error());
    snapshot.lifecycle.ready = *ready;

    // Operations in progress: what the engine does on behalf of waiting coroutines.
    OperationsSnapshot& operations = snapshot.operations;
    for (const auto& walk : context.walks_) {
        WalkRecord record;
        record.actor = mapper.entity(Domain::Actor, walk.actor);
        record.request = mapper.entity(Domain::MovementRequest, script::ObjectRef{walk.request});
        auto walkToken = token(walk.token);
        if (!walkToken) return std::unexpected(walkToken.error());
        record.token = *walkToken;
        if (walk.target) {
            auto target = capture.value(*walk.target);
            if (!target) return std::unexpected(target.error());
            record.target = std::move(*target);
        }
        record.playerInteraction = walk.playerInteraction;
        operations.walks.push_back(std::move(record));
    }
    for (const auto& interaction : context.interactions_) {
        InteractionRecord record;
        record.actor = mapper.entity(Domain::Actor, interaction.actor);
        auto target = capture.value(interaction.target);
        if (!target) return std::unexpected(target.error());
        record.target = std::move(*target);
        record.event = interaction.event;
        for (const script::Value& argument : interaction.arguments) {
            auto value = capture.value(argument);
            if (!value) return std::unexpected(value.error());
            record.arguments.push_back(std::move(*value));
        }
        record.roomTarget = interaction.roomTarget;
        auto completion = token(interaction.completion);
        auto approach = token(interaction.approach);
        if (!completion) return std::unexpected(completion.error());
        if (!approach) return std::unexpected(approach.error());
        record.completion = *completion;
        record.approach = *approach;
        record.arrivalPosition = interaction.arrival.position;
        if (interaction.arrival.direction) record.arrivalDirection = static_cast<std::uint8_t>(*interaction.arrival.direction);
        record.arrivalRequest = mapper.entity(Domain::MovementRequest, script::ObjectRef{interaction.arrivalRequest});
        record.arrivalActorPosition = interaction.arrivalActorPosition;
        if (interaction.handler.isValid()) record.handler = capture.coroutine(interaction.handler);
        operations.interactions.push_back(std::move(record));
    }
    for (const auto& playback : context.playbacks_) {
        auto playbackToken = token(playback.token);
        if (!playbackToken) return std::unexpected(playbackToken.error());
        const Domain domain = playback.actor                                   ? Domain::Actor
                              : mapper.isLive(Domain::Layer, playback.entity.id) ? Domain::Layer
                              : mapper.isLive(Domain::Item, playback.entity.id)  ? Domain::Item
                                                                                 : Domain::Object;
        PlaybackRecord record{mapper.entity(domain, playback.entity), playback.persistent, {}, playback.generation,
                              *playbackToken};
        // The channel by name (an expired entity's is unknown and never checked).
        if (record.entity.state == Reference::State::Live) {
            if (const auto* channels = channelsOf(world, domain, record.entity.id);
                channels != nullptr && playback.channel < channels->channels.size()) {
                record.channel = channels->channels[playback.channel].name;
            }
        }
        operations.playbacks.push_back(std::move(record));
    }
    for (const PropertyOperation& operation : context.propertyOperations_) {
        auto operationToken = token(operation.token);
        if (!operationToken) return std::unexpected(operationToken.error());
        const auto domain = snap::referenceDomain(operation.target.type());
        if (!domain) return makeError(ErrorCode::InvalidState, "an animated property of something that is not an entity");
        PropertyOperationRecord record;
        record.target = mapper.entity(*domain, operation.target.asReference());
        record.persistent = operation.persistent;
        record.property = static_cast<std::uint8_t>(operation.property);
        record.change = operation.change;
        record.duration = operation.duration;
        record.elapsed = operation.elapsed;
        record.easing = static_cast<std::uint8_t>(operation.easing);
        record.token = *operationToken;
        record.hideOnCompletion = operation.hideOnCompletion;
        operations.propertyOperations.push_back(std::move(record));
    }
    for (const auto& line : context.speech_) {
        SpeechLineRecord record;
        record.id = line.id;
        if (!line.speaker.isNull()) {
            auto speaker = capture.value(line.speakerValue);
            if (!speaker) return std::unexpected(speaker.error());
            record.speaker = std::move(*speaker);
        }
        record.text = line.text;
        record.remaining = line.remaining;
        record.timed = line.timed;
        auto lineToken = token(line.token);
        if (!lineToken) return std::unexpected(lineToken.error());
        record.token = *lineToken;
        record.font = line.font;
        record.color = line.color;
        record.outlineColor = line.outlineColor;
        record.outlineWidth = line.outlineWidth;
        record.showText = line.showText;
        record.voice = mapper.entity(Domain::Sound, line.voice);
        auto pause = mapper.pause(line.pause);
        if (!pause) return std::unexpected(pause.error());
        record.pause = *pause;
        record.talking = line.talking;
        record.talkingChannel = line.talkingChannel;
        operations.speech.push_back(std::move(record));
    }
    operations.nextSpeechLine = context.nextSpeechLine_;
    for (const script::CompletionRef& recorded : context.recorded_) {
        auto reference = token(recorded);
        if (!reference) return std::unexpected(reference.error());
        operations.recorded.push_back(*reference);
    }
    // Save errors of the coroutines still running. The save's continuation starts without one:
    // its save worked.
    for (const AdventureContext::SaveError& error : context.saveErrors_) {
        const auto state = host_.scheduler().state(error.coroutine);
        if (!state || script::isTerminal(*state)) continue;
        if (saveToken != nullptr && error.coroutine == context.saveRequest_->requester) continue;
        operations.saveErrors.push_back({capture.coroutine(error.coroutine), error.message});
    }

    // Audio: the playbacks in the order they were started, and the music player.
    AudioSnapshot& audio = snapshot.audio;
    for (const GameAudio::Saved& sound : sounds) {
        SoundRecord record;
        record.recording = sound.recording;
        if (sound.owner != script::noExecutionOwner) {
            auto owner = mapper.captureOwner(sound.owner);
            if (!owner) return std::unexpected(owner.error());
            record.owner = *owner;
        }
        record.bus = sound.bus;
        record.loop = sound.loop;
        record.stream = sound.stream;
        record.paused = sound.paused;
        record.ended = sound.ended;
        record.volume = sound.volume;
        record.pan = sound.pan;
        record.position = sound.position;
        if (sound.pause) {
            auto pause = mapper.pause(*sound.pause);
            if (!pause) return std::unexpected(pause.error());
            record.pause = *pause;
        }
        auto soundToken = token(sound.token);
        if (!soundToken) return std::unexpected(soundToken.error());
        record.token = *soundToken;
        audio.sounds.push_back(std::move(record));
    }
    const MusicPlayer::Saved music = music_->capture();
    audio.music.track = music.track;
    audio.music.paused = music.paused;
    for (std::size_t i = 0; i < music.voices.size(); ++i) {
        const MusicPlayer::SavedVoice& voice = music.voices[i];
        audio.music.voices[i] = {voice.active, voice.track, mapper.entity(Domain::Sound, voice.sound), voice.gain, voice.target, voice.rate};
    }

    // The script state last: it records every coroutine, global and object reached so far.
    auto script = capture.finish();
    if (!script) return std::unexpected(script.error());
    snapshot.script = std::move(*script);
    // The save's continuation: its caller (if anything still waits on it) hears True at the
    // first update after a restore, delivered like every other recorded outcome.
    if (saveToken != nullptr) {
        if (const auto id = capture.capturedToken(saveToken)) {
            script::snapshot::TokenRecord& record = snapshot.script.tokens[*id];
            record.state = script::CompletionToken::State::Completed;
            record.delivered = false;
            record.result = script::snapshot::boolRecord(true);
            record.error.reset();
            record.cancelReason.clear();
            snapshot.operations.recorded.push_back(Reference::live(Domain::Token, *id));
        }
    }
    world.pauseKeys = std::move(mapper.pauseKeys);
    world.owners = std::move(mapper.owners);
    for (const Domain domain : hostDomains) {
        world.stale[index(domain)] = mapper.staleCount(domain);
    }
    return snapshot;
}

// --- validation --------------------------------------------------------------------------------------

Status AdventureRuntime::validateSnapshot(const SessionSnapshot& snapshot)
{
    const WorldSnapshot& world = snapshot.world;
    const AdventureContext& context = natives_.context();
    const snap::ReferenceShape shape = shapeOf(snapshot);
    for (std::size_t d = 0; d < snap::domainCount; ++d) {
        if (auto status = snap::checkCount("world", snap::toString(static_cast<Domain>(d)), shape.live[d]); !status) return status;
        if (auto status = snap::checkCount("world", snap::toString(static_cast<Domain>(d)), world.stale[d]); !status) return status;
        const auto domain = static_cast<Domain>(d);
        if (world.stale[d] != 0 && std::ranges::find(hostDomains, domain) == hostDomains.end()) {
            return std::unexpected(worldInvalid({}, "stale", concat("no stale identities of ", snap::toString(domain))));
        }
    }
    if (auto status = snap::validateScriptSnapshot(snapshot.script, *program_, shape, host_.scheduler().settings()); !status) {
        return status;
    }
    const auto reference = [&](const Reference& ref, Domain domain, bool nullAllowed, std::string_view record,
                               std::string_view field) {
        return snap::checkReference(shape, ref, domain, nullAllowed, "world", record, field);
    };
    const auto liveOnly = [&](const Reference& ref, Domain domain, std::string_view record, std::string_view field) -> Status {
        if (auto status = reference(ref, domain, false, record, field); !status) return status;
        if (ref.state != Reference::State::Live) {
            return std::unexpected(worldInvalid(std::string(record), std::string(field), "must refer to a live entity"));
        }
        return {};
    };
    // Every behaviour record belongs to exactly one entity, which must have one of its kind.
    std::set<SnapshotId> boundBehaviours;
    const auto behaviourOf = [&](const Reference& ref, const std::shared_ptr<script::BehaviourInstance>& instance,
                                 const snap::ValueRecord* expectedSelf, const std::string& record) -> Status {
        if (auto status = reference(ref, Domain::Behaviour, true, record, "behaviour"); !status) return status;
        if (ref.isNull() != (instance == nullptr)) {
            return std::unexpected(worldInvalid(record, "behaviour", "does not match the entity's script"));
        }
        if (ref.isNull()) return {};
        const snap::BehaviourRecord& behaviour = snapshot.script.behaviours[ref.id];
        if (behaviour.behaviour != instance->behaviour() || behaviour.expired) {
            return std::unexpected(worldInvalid(record, "behaviour", "does not match the entity's script"));
        }
        if (expectedSelf != nullptr &&
            (behaviour.self.type != expectedSelf->type || behaviour.self.reference != expectedSelf->reference)) {
            return std::unexpected(worldInvalid(record, "behaviour", "runs for another entity"));
        }
        if (!boundBehaviours.insert(ref.id).second) {
            return std::unexpected(worldInvalid(record, "behaviour", "belongs to two entities"));
        }
        return {};
    };
    const auto self = [](script::ScriptType type, Domain domain, std::size_t id) {
        snap::ValueRecord record;
        record.type = type;
        record.reference = Reference::live(domain, static_cast<SnapshotId>(id));
        return record;
    };
    // Each restored entity's channels: whether their clips loop (for the animation operations).
    ChannelLoops loops;
    const auto noteLoops = [&loops](const room::AnimationChannels::State& saved, const room::AnimationChannels& restored) {
        std::vector<std::optional<bool>> flags;
        for (std::size_t c = 0; c < restored.size(); ++c) {
            const animation::AnimationPlayer& player = restored.channel(c).player;
            flags.push_back(player.hasClip() ? std::optional<bool>(player.clip().loop()) : std::nullopt);
        }
        loops[&saved] = std::move(flags);
    };
    std::size_t objectId = 0;
    // An object record against an object of the same definition (a scratch instance, so the
    // session does not change).
    const auto checkObject = [&](const ObjectRecord& record, room::RoomObject& scratch,
                                 const std::shared_ptr<script::BehaviourInstance>& instance, const std::string& owner) -> Status {
        const std::string name = concat(owner, " object '", record.id, "'");
        if (record.id != scratch.id()) return std::unexpected(worldInvalid(name, "id", concat("expected '", scratch.id(), "'")));
        if (record.state.text) {
            if (auto status = checkText(*record.state.text, *fonts_, name); !status) return status;
        }
        if (auto status = scratch.restoreState(record.state); !status) {
            return std::unexpected(worldInvalid(name, "state", status.error().message));
        }
        noteLoops(record.state.artwork.channels, scratch.channels());
        if (auto status = reference(record.image, Domain::Image, true, name, "image"); !status) return status;
        if (!record.image.isNull()) {
            const auto size = [](float s) { return std::isfinite(s) && s > 0.0f && s <= room::maxImageDisplaySize; };
            if (!size(record.imageSize.x) || !size(record.imageSize.y)) {
                return std::unexpected(worldInvalid(name, "imageSize", "out of range"));
            }
        }
        const snap::ValueRecord expected = self(script::ScriptType::Object, Domain::Object, objectId++);
        return behaviourOf(record.behaviour, instance, &expected, name);
    };

    // A layer record against a layer of the same definition (a scratch instance).
    const auto checkLayer = [&](const LayerRecord& record, room::SceneryLayer& scratch, const std::string& owner) -> Status {
        const std::string name = concat(owner, " layer '", record.id, "'");
        if (record.id != scratch.id()) return std::unexpected(worldInvalid(name, "id", concat("expected '", scratch.id(), "'")));
        if (auto status = scratch.restoreState(record.state); !status) {
            return std::unexpected(worldInvalid(name, "state", status.error().message));
        }
        noteLoops(record.state.artwork.channels, scratch.channels());
        return {};
    };
    const auto checkLayers = [&](std::span<const LayerRecord> records, std::span<room::SceneryLayer> layers,
                                 const std::string& owner) -> Status {
        if (records.size() != layers.size()) return std::unexpected(worldInvalid(owner, "layers", "not its layers"));
        for (std::size_t i = 0; i < layers.size(); ++i) {
            if (auto status = checkLayer(records[i], layers[i], owner); !status) return status;
        }
        return {};
    };

    std::set<SnapshotId> requests;
    // Rooms: the session's, by authored id.
    if (world.rooms.size() != context.rooms_.size()) return std::unexpected(worldInvalid({}, "rooms", "not the game's rooms"));
    for (std::size_t i = 0; i < world.rooms.size(); ++i) {
        if (world.rooms[i] != context.rooms_[i].id) {
            return std::unexpected(worldInvalid(concat("room ", i), "id", concat("expected '", context.rooms_[i].id, "'")));
        }
    }
    if (auto status = reference(world.currentRoom, Domain::Room, true, "rooms", "currentRoom"); !status) return status;
    if (auto status = reference(world.previousRoom, Domain::Room, true, "rooms", "previousRoom"); !status) return status;
    if (auto status = reference(world.entryObject, Domain::Object, true, "rooms", "entryObject"); !status) return status;
    std::optional<Extent2D> roomSize; // The active room's: the camera's bounds.
    if (world.room) {
        const RoomRecord& record = *world.room;
        const std::string name = concat("room '", record.id, "'");
        const auto found = std::ranges::find(world.rooms, record.id);
        if (found == world.rooms.end()) return std::unexpected(worldInvalid(name, "id", "not a room of the game"));
        const auto roomId = static_cast<SnapshotId>(found - world.rooms.begin());
        if (world.currentRoom != Reference::live(Domain::Room, roomId)) {
            return std::unexpected(worldInvalid(name, "currentRoom", "is not the active room"));
        }
        auto loaded = prepareRoom(context.rooms_[roomId].path);
        if (!loaded) {
            return std::unexpected(snap::toError({snap::DiagnosticKind::ResourceFailure, "world", name, {}, loaded.error().message},
                                                 loaded.error().code));
        }
        const bool scripted = loaded->script != nullptr;
        auto scratch = room::RoomInstance::create(std::move(*loaded), host_, scripted ? script::GlobalState::create(program_) : nullptr);
        if (!scratch) {
            return std::unexpected(snap::toError({snap::DiagnosticKind::ResourceFailure, "world", name, {}, scratch.error().message},
                                                 scratch.error().code));
        }
        room::RoomInstance& instance = **scratch;
        roomSize = instance.resource().size;
        if (auto status = instance.setLightMap(record.lightMap); !status) {
            return std::unexpected(worldInvalid(name, "lightMap", status.error().message));
        }
        if (auto status = behaviourOf(record.behaviour, instance.roomScript(), nullptr, name); !status) return status;
        auto actors = instance.actors();
        if (record.actors.size() != actors.size()) return std::unexpected(worldInvalid(name, "actors", "not the room's actors"));
        for (std::size_t i = 0; i < actors.size(); ++i) {
            const ActorRecord& actor = record.actors[i];
            const std::string actorName = concat("actor '", actor.id, "'");
            if (actor.id != actors[i].id()) return std::unexpected(worldInvalid(actorName, "id", concat("expected '", actors[i].id(), "'")));
            // The last walk request: present unless the actor never walked, each its own.
            if (auto status = reference(actor.movementRequest, Domain::MovementRequest, true, actorName, "movementRequest"); !status) {
                return status;
            }
            if (actor.movementRequest.isNull() != (actor.state.movement.status == room::MovementStatus::Idle) ||
                (!actor.movementRequest.isNull() && actor.movementRequest.state != Reference::State::Live) ||
                actor.state.movement.request != 0) {
                return std::unexpected(worldInvalid(actorName, "movementRequest", "does not match the movement"));
            }
            if (!actor.movementRequest.isNull() && !requests.insert(actor.movementRequest.id).second) {
                return std::unexpected(worldInvalid(actorName, "movementRequest", "belongs to two actors"));
            }
            room::ActorInstance::State state = actor.state;
            if (!actor.movementRequest.isNull()) state.movement.request = 1; // Any request: ids are remapped.
            if (auto status = actors[i].restoreState(state); !status) {
                return std::unexpected(worldInvalid(actorName, "state", status.error().message));
            }
            noteLoops(actor.state.channels, actors[i].channels());
            const snap::ValueRecord expected = self(script::ScriptType::Actor, Domain::Actor, i);
            if (auto status = behaviourOf(actor.behaviour, instance.actorScript(actor.id), &expected, actorName); !status) return status;
        }
        if (auto status = checkLayers(record.layers, instance.layers(), name); !status) return status;
        auto objects = instance.objects();
        if (record.objects.size() != objects.size()) return std::unexpected(worldInvalid(name, "objects", "not the room's objects"));
        for (std::size_t i = 0; i < objects.size(); ++i) {
            if (auto status = checkObject(record.objects[i], objects[i], instance.objectScript(objects[i].id()), name); !status) {
                return status;
            }
        }
    } else if (!world.currentRoom.isNull()) {
        return std::unexpected(worldInvalid("rooms", "currentRoom", "set without an active room"));
    }

    // Interfaces: loaded ones, each once, in load order.
    std::set<std::string> interfaceIds;
    for (std::size_t i = 0; i < world.interfaces.size(); ++i) {
        const InterfaceRecord& record = world.interfaces[i];
        const std::string name = concat("interface '", record.id, "'");
        const auto definition = std::ranges::find_if(interfaceDefinitions_, [&](const room::LoadedInterface& d) { return d.resource->id == record.id; });
        if (definition == interfaceDefinitions_.end()) return std::unexpected(worldInvalid(name, "id", "not an interface of the game"));
        if (!interfaceIds.insert(record.id).second) return std::unexpected(worldInvalid(name, "id", "loaded twice"));
        auto scratch = InterfaceScene::create(*definition, host_, script::noExecutionOwner, script::GlobalState::create(program_),
                                              game_.pixelPerfect);
        if (!scratch) return std::unexpected(worldInvalid(name, {}, scratch.error().message));
        InterfaceScene& scene = **scratch;
        // Any group opacity: its fades are opacity operations (checked with the operations).
        if (auto status = scene.restoreState({record.position, record.visible, record.modal, record.order, record.pauseable,
                                              record.opacity});
            !status) {
            return std::unexpected(worldInvalid(name, "state", status.error().message));
        }
        const snap::ValueRecord expected = self(script::ScriptType::Interface, Domain::Interface, i);
        if (auto status = behaviourOf(record.behaviour, scene.script(), &expected, name); !status) return status;
        if (auto status = checkLayers(record.layers, scene.layers(), name); !status) return status;
        auto objects = scene.objects();
        if (record.objects.size() != objects.size()) return std::unexpected(worldInvalid(name, "objects", "not the interface's objects"));
        // Interface scenes are ordered by y and not moved by the camera: their entities have no
        // depth, parallax or zoom factor.
        const auto depthless = [](const auto& entity) { return !entity.state.depth.has_value(); };
        if (!std::ranges::all_of(record.layers, depthless) || !std::ranges::all_of(record.objects, depthless)) {
            return std::unexpected(worldInvalid(name, "depth", "interface layers and objects have no depth"));
        }
        const auto unprojected = [](const auto& entity) { return entity.state.appearance.defaultProjection(); };
        if (!std::ranges::all_of(record.layers, unprojected) || !std::ranges::all_of(record.objects, unprojected)) {
            return std::unexpected(worldInvalid(name, "appearance", "interface layers and objects have no parallax or zoom factor"));
        }
        const auto unlit = [](const auto& entity) { return !entity.state.lightMapEnabled; };
        if (!std::ranges::all_of(record.layers, unlit) || !std::ranges::all_of(record.objects, unlit)) {
            return std::unexpected(worldInvalid(name, "lightMapEnabled", "interface layers and objects are not lit"));
        }
        const auto unscaled = [](const auto& entity) { return !entity.state.perspectiveScaling; };
        if (!std::ranges::all_of(record.layers, unscaled) || !std::ranges::all_of(record.objects, unscaled)) {
            return std::unexpected(worldInvalid(name, "perspectiveScaling", "interface layers and objects have no perspective"));
        }
        for (std::size_t o = 0; o < objects.size(); ++o) {
            if (auto status = checkObject(record.objects[o], objects[o], scene.behaviour(&objects[o]), name); !status) return status;
        }
    }

    // Items: the game's, in declaration order.
    const auto items = inventory_.items();
    if (world.items.size() != items.size()) return std::unexpected(worldInvalid({}, "items", "not the game's items"));
    for (std::size_t i = 0; i < items.size(); ++i) {
        const ItemRecord& record = world.items[i];
        const std::string name = concat("item '", record.id, "'");
        if (record.id != items[i].resource->id) return std::unexpected(worldInvalid(name, "id", concat("expected '", items[i].resource->id, "'")));
        if (!finite(record.position) || std::fabs(record.position.x) > room::maxActorCoordinate ||
            std::fabs(record.position.y) > room::maxActorCoordinate) {
            return std::unexpected(worldInvalid(name, "position", "out of range"));
        }
        if (auto status = reference(record.scene, Domain::Interface, true, name, "scene"); !status) return status;
        if (auto status = room::checkAppearance(record.appearance, {}, name); !status) {
            return std::unexpected(worldInvalid(name, "appearance", status.error().message));
        }
        const snap::ValueRecord expected = self(script::ScriptType::Item, Domain::Item, i);
        if (auto status = behaviourOf(record.behaviour, items[i].behaviour, &expected, name); !status) return status;
        // Its playback, against its animations (a scratch copy, so the session does not change).
        if (record.animation.has_value() != items[i].isAnimated()) {
            return std::unexpected(worldInvalid(name, "animation", items[i].isAnimated() ? "missing" : "the item is not animated"));
        }
        if (record.animation) {
            auto restored = items[i].animation.restored(*record.animation, name);
            if (!restored) return std::unexpected(worldInvalid(name, "animation", restored.error().message));
            noteLoops(record.animation->channels, restored->channels());
        }
    }
    std::set<SnapshotId> possessed;
    for (const Reference& item : world.inventory) {
        if (auto status = liveOnly(item, Domain::Item, "inventory", "item"); !status) return status;
        if (!possessed.insert(item.id).second) return std::unexpected(worldInvalid("inventory", "item", "possessed twice"));
    }

    // Presentation.
    const auto zoomInRange = [](float zoom) {
        return std::isfinite(zoom) && zoom >= room::minRoomCameraZoom && zoom <= room::maxRoomCameraZoom;
    };
    // The camera record matches this session: a session with a camera restores one, a session
    // without one (headless hosts may have none) cannot run camera operations or follow anyone.
    const Camera2D* live = context.camera();
    if (live != nullptr && !world.camera) return std::unexpected(worldInvalid("camera", {}, "the snapshot has no camera"));
    if (live == nullptr && world.camera) return std::unexpected(worldInvalid("camera", {}, "this session has no camera"));
    if (live == nullptr) {
        if (!world.cameraTarget.isNull()) return std::unexpected(worldInvalid("camera", "target", "a camera target without a camera"));
        if (world.cameraDirection.move) return std::unexpected(worldInvalid("camera movement", {}, "without a camera"));
        if (world.cameraDirection.zoom) return std::unexpected(worldInvalid("camera zoom", {}, "without a camera"));
    }
    if (world.camera) {
        const CameraRecord& camera = *world.camera;
        if (!finite(camera.position) || !finite(camera.requested) || !zoomInRange(camera.zoom)) {
            return std::unexpected(worldInvalid("camera", {}, "out of range"));
        }
    }
    if (auto status = reference(world.cameraTarget, Domain::Actor, true, "camera", "target"); !status) return status;
    if (!world.cameraTarget.isNull() && !world.room) return std::unexpected(worldInvalid("camera", "target", "without a room"));
    {
        const CameraDirectionRecord& direction = world.cameraDirection;
        const auto setting = [](float v, float maximum) { return std::isfinite(v) && v >= 0.0f && v <= maximum; };
        if (!setting(direction.smoothing, room::maxCameraSmoothing)) {
            return std::unexpected(worldInvalid("camera", "smoothing", "out of range"));
        }
        if (!setting(direction.deadZone.x, room::maxCameraDeadZone) || !setting(direction.deadZone.y, room::maxCameraDeadZone)) {
            return std::unexpected(worldInvalid("camera", "deadZone", "out of range"));
        }
        // An operation in progress: a known easing, time left, and a pending token of its own.
        const auto operation = [&](std::string_view record, double duration, double elapsed, std::uint8_t easing,
                                   const Reference& token) -> Status {
            const std::string name(record);
            if (!world.room || !world.camera) return std::unexpected(worldInvalid(name, {}, "without a room and a camera"));
            if (!validEasing(easing)) return std::unexpected(worldInvalid(name, "easing", "unknown easing"));
            if (!std::isfinite(duration) || !(duration > 0.0) || duration > AdventureContext::maxCameraSeconds) {
                return std::unexpected(worldInvalid(name, "duration", "out of range"));
            }
            if (!std::isfinite(elapsed) || elapsed < 0.0 || !(elapsed < duration)) {
                return std::unexpected(worldInvalid(name, "elapsed", "must be less than the duration"));
            }
            if (auto status = reference(token, Domain::Token, false, record, "token"); !status) return status;
            if (token.state != Reference::State::Live || snapshot.script.tokens[token.id].state != script::CompletionToken::State::Pending) {
                return std::unexpected(worldInvalid(name, "token", "must be a pending operation"));
            }
            return {};
        };
        if (direction.move) {
            const CameraMoveRecord& move = *direction.move;
            if (!finite(move.start) || !finite(move.destination)) {
                return std::unexpected(worldInvalid("camera movement", {}, "out of range"));
            }
            if (auto status = operation("camera movement", move.duration, move.elapsed, move.easing, move.token); !status) return status;
            if (!world.cameraTarget.isNull()) {
                return std::unexpected(worldInvalid("camera movement", "target", "the camera does not follow while it is moved"));
            }
        }
        if (direction.zoom) {
            const CameraZoomRecord& zoom = *direction.zoom;
            if (!zoomInRange(zoom.start) || !zoomInRange(zoom.destination)) {
                return std::unexpected(worldInvalid("camera zoom", {}, "out of range"));
            }
            if (auto status = operation("camera zoom", zoom.duration, zoom.elapsed, zoom.easing, zoom.token); !status) return status;
        }
        if (direction.move && direction.zoom && direction.move->token == direction.zoom->token) {
            return std::unexpected(worldInvalid("camera zoom", "token", "belongs to two operations"));
        }
    }
    // The camera is where its operations and its bounds put it, per axis: one coordinate's
    // magnitude never widens the other's tolerance.
    if (world.camera && live != nullptr) {
        const CameraRecord& camera = *world.camera;
        const CameraDirectionRecord& direction = world.cameraDirection;
        const auto interpolated = [](float saved, float expected, float start, float destination) {
            return std::fabs(static_cast<double>(saved) - static_cast<double>(expected)) <=
                   interpolationTolerance(saved, expected, start, destination);
        };
        if (direction.zoom) {
            const CameraZoomRecord& zoom = *direction.zoom;
            // Also at elapsed 0: the operation starts from the camera's zoom, and only
            // set_camera_zoom changes the zoom while it runs (and it ends the operation).
            const float expected = cameraZoomAt(zoom.start, zoom.destination, zoom.elapsed, zoom.duration, static_cast<Easing>(zoom.easing));
            if (!interpolated(camera.zoom, expected, zoom.start, zoom.destination)) {
                return std::unexpected(worldInvalid("camera", "zoom", "is not where the zoom operation puts it"));
            }
        }
        if (direction.move && direction.move->elapsed > 0.0) {
            // Each update of the movement sets the requested position. Before its first update
            // the camera still has the requested position it had (perhaps beyond the bounds).
            const CameraMoveRecord& move = *direction.move;
            const Vec2 expected = cameraPositionAt(move.start, move.destination, move.elapsed, move.duration, static_cast<Easing>(move.easing));
            if (!interpolated(camera.requested.x, expected.x, move.start.x, move.destination.x) ||
                !interpolated(camera.requested.y, expected.y, move.start.y, move.destination.y)) {
                return std::unexpected(worldInvalid("camera", "requested", "is not where the movement puts it"));
            }
        }
        // The effective position is the one the requested position gives with the room's bounds,
        // the viewport and the zoom: float arithmetic in Camera2D on values up to the room's
        // extent on that axis, so 8 float ulps of that extent (about 0.06 pixels in a
        // 65536-pixel room) allow for compilers that contract it differently.
        if (roomSize) {
            Camera2D expected = *live;
            const RectF bounds{0, 0, static_cast<float>(roomSize->width), static_cast<float>(roomSize->height)};
            expected.setBounds(bounds);
            expected.restore(camera.requested, camera.zoom);
            const auto bounded = [](float a, float b, float extent) {
                const float magnitude = std::max({1.0f, std::fabs(a), std::fabs(b), extent});
                return std::fabs(a - b) <= 8.0f * std::numeric_limits<float>::epsilon() * magnitude;
            };
            if (!bounded(camera.position.x, expected.position().x, bounds.width) ||
                !bounded(camera.position.y, expected.position().y, bounds.height)) {
                return std::unexpected(worldInvalid("camera", "position", "is not where the requested position puts the camera"));
            }
        }
    }
    if (world.cursor && *world.cursor >= game_.cursors.size()) return std::unexpected(worldInvalid("cursor", "cursor", "unknown cursor"));
    if (auto status = reference(world.cursorItem, Domain::Item, true, "cursor", "item"); !status) return status;
    if (world.cursor && !world.cursorItem.isNull()) return std::unexpected(worldInvalid("cursor", {}, "both a cursor and an item"));
    // An animated cursor's playback, exactly for one; a scratch player checks it against the clip.
    const CursorDefinition* animatedCursor =
        world.cursor && game_.cursors[*world.cursor].isAnimated() ? &game_.cursors[*world.cursor] : nullptr;
    if (world.cursorPlayback.has_value() != (animatedCursor != nullptr)) {
        return std::unexpected(worldInvalid("cursor", "playback", animatedCursor != nullptr ? "missing" : "the cursor is not animated"));
    }
    if (animatedCursor != nullptr) {
        animation::AnimationPlayer scratch;
        if (!world.cursorPlayback->hasClip || !scratch.restoreState(animatedCursor->resolved, *world.cursorPlayback)) {
            return std::unexpected(worldInvalid("cursor", "playback", concat("does not fit the clip of cursor '", animatedCursor->id, "'")));
        }
        // A standalone cursor is only ever selected (played from its start) and advanced at
        // speed 1: it is never paused, stopped or sped up, so its playback is playing, or
        // finished on a clip that does not loop, with no remainder and a started generation.
        const animation::AnimationPlayer::State& cursor = *world.cursorPlayback;
        const bool finishedOnce = cursor.status == animation::PlaybackStatus::Finished && !animatedCursor->resolved.loop();
        if (cursor.status != animation::PlaybackStatus::Playing && !finishedOnce) {
            return std::unexpected(worldInvalid("cursor", "playback", "an animated cursor is playing, or finished on a clip that does not loop"));
        }
        if (cursor.speed != animation::playbackSpeedOne || cursor.remainder != 0) {
            return std::unexpected(worldInvalid("cursor", "playback", "an animated cursor plays at speed 1 with no remainder"));
        }
        if (cursor.generation == 0 || cursor.generation > room::maxPlaybackCounter) {
            return std::unexpected(worldInvalid("cursor", "playback", "the playback generation is out of range"));
        }
    }
    if (!world.cursorItem.isNull() && world.cursorItem.state != Reference::State::Live) {
        return std::unexpected(worldInvalid("cursor", "item", "must refer to a live item"));
    }
    const RoomFadeRecord& fade = world.roomFade;
    const auto unit = [](float v) { return std::isfinite(v) && v >= 0.0f && v <= 1.0f; };
    if (!unit(fade.amount) || !unit(fade.target) || !std::isfinite(fade.rate) || fade.rate < 0.0) {
        return std::unexpected(worldInvalid("room fade", {}, "out of range"));
    }
    if (auto status = reference(fade.token, Domain::Token, true, "room fade", "token"); !status) return status;
    if (!isUnitTarget(fade.target) || !progresses(fade.amount, fade.target, fade.rate)) {
        return std::unexpected(worldInvalid("room fade", "rate", "the fade cannot arrive at its target"));
    }
    if (!fade.token.isNull() &&
        (fade.token.state != Reference::State::Live || snapshot.script.tokens[fade.token.id].state != script::CompletionToken::State::Pending ||
         fade.amount == fade.target)) {
        return std::unexpected(worldInvalid("room fade", "token", "only an unfinished fade has a pending token"));
    }
    const auto anchor = [&](const std::optional<SpeechAnchorRecord>& a, std::string_view record) -> Status {
        if (a && (!finite(a->position) || a->space > static_cast<std::uint8_t>(AdventureContext::SpeechSpace::Screen))) {
            return std::unexpected(worldInvalid(std::string(record), "anchor", "out of range"));
        }
        return {};
    };
    std::set<std::pair<Domain, SnapshotId>> overridden;
    for (const SpeechOverrideRecord& record : world.speechOverrides) {
        if (!isEntityDomain(record.entity.domain)) return std::unexpected(worldInvalid("speech override", "entity", "not an entity"));
        if (auto status = liveOnly(record.entity, record.entity.domain, "speech override", "entity"); !status) return status;
        if (!overridden.insert({record.entity.domain, record.entity.id}).second) {
            return std::unexpected(worldInvalid("speech override", "entity", "overridden twice"));
        }
        if (record.font && !fonts_->contains(*record.font)) return std::unexpected(worldInvalid("speech override", "font", "unknown font"));
        if ((record.outlineWidth && (*record.outlineWidth < 0 || *record.outlineWidth > room::maxTextOutlineWidth)) ||
            record.offsetMode > static_cast<std::uint8_t>(AdventureContext::SpeechOverride::Offset::Automatic) || !finite(record.offset)) {
            return std::unexpected(worldInvalid("speech override", {}, "out of range"));
        }
        if (auto status = anchor(record.anchor, "speech override"); !status) return status;
    }
    if (auto status = anchor(world.narrationAnchor, "narration"); !status) return status;

    // Identities of pause keys and owners.
    for (const PauseKeyRecord& key : world.pauseKeys) {
        if (key.kind == PauseKeyRecord::Kind::Room) {
            if (!world.room) return std::unexpected(worldInvalid("pause key", {}, "the room's key without a room"));
        } else if (key.kind == PauseKeyRecord::Kind::Entity) {
            if (!isEntityDomain(key.entity.domain)) return std::unexpected(worldInvalid("pause key", "entity", "not an entity"));
            if (auto status = liveOnly(key.entity, key.entity.domain, "pause key", "entity"); !status) return status;
        } else {
            return std::unexpected(worldInvalid("pause key", "kind", "unknown"));
        }
    }
    for (const OwnerRecord& owner : world.owners) {
        const bool valid = (owner.kind == OwnerRecord::Kind::Session) || (owner.kind == OwnerRecord::Kind::Room && world.room) ||
                           (owner.kind == OwnerRecord::Kind::Actor && world.room && owner.index < world.room->actors.size()) ||
                           (owner.kind == OwnerRecord::Kind::Interface && owner.index < world.interfaces.size());
        if (!valid) return std::unexpected(worldInvalid("owner", {}, "has no entity"));
    }

    const LifecycleSnapshot& lifecycle = snapshot.lifecycle;
    if (auto status = reference(lifecycle.startOutcome, Domain::Token, true, "lifecycle", "startOutcome"); !status) return status;
    if (auto status = reference(lifecycle.ready, Domain::Token, true, "lifecycle", "ready"); !status) return status;

    if (auto status = validateOperations(snapshot, shape, loops); !status) return status;
    if (snapshot.playtimeNanoseconds < 0) return std::unexpected(worldInvalid("session", "playtime", "negative"));
    if (!lifecycle.startOutcome.isNull() && !lifecycle.started) {
        return std::unexpected(worldInvalid("lifecycle", "startOutcome", "the game has not started"));
    }
    return {};
}

Status AdventureRuntime::validateOperations(const SessionSnapshot& snapshot, const snap::ReferenceShape& shape,
                                            const ChannelLoops& loops)
{
    const WorldSnapshot& world = snapshot.world;
    const OperationsSnapshot& operations = snapshot.operations;
    const auto& settings = host_.scheduler().settings();
    const auto reference = [&](const Reference& ref, Domain domain, bool nullAllowed, const std::string& record,
                               std::string_view field) {
        return snap::checkReference(shape, ref, domain, nullAllowed, "operations", record, field);
    };
    const auto fail = [](const std::string& record, std::string field, std::string message) -> Status {
        return std::unexpected(snap::invalid("operations", record, std::move(field), std::move(message)));
    };
    const auto value = [&](const ValueRecord& record, std::optional<script::TypeRef> declared, const std::string& name,
                           const std::string& field) {
        return snap::validateHostValue(snapshot.script, *program_, shape, settings, record, declared, name, field);
    };
    // A token the operation waits to resolve: live, and still pending.
    const auto pendingToken = [&](const Reference& ref, const std::string& record, std::string_view field) -> Status {
        if (auto status = reference(ref, Domain::Token, false, record, field); !status) return status;
        if (ref.state != Reference::State::Live || snapshot.script.tokens[ref.id].state != script::CompletionToken::State::Pending) {
            return fail(record, std::string(field), "must be a pending operation");
        }
        return {};
    };
    const auto point = [](Vec2 p) {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::fabs(p.x) <= room::maxActorCoordinate &&
               std::fabs(p.y) <= room::maxActorCoordinate;
    };
    const auto liveActor = [&](const Reference& ref, const std::string& record) -> Status {
        if (auto status = reference(ref, Domain::Actor, false, record, "actor"); !status) return status;
        if (ref.state != Reference::State::Live) return fail(record, "actor", "must be an actor of the room");
        return {};
    };
    // The behaviour record of a live entity, for its event handlers.
    std::vector<const ObjectRecord*> objects;
    if (world.room) {
        for (const ObjectRecord& object : world.room->objects) objects.push_back(&object);
    }
    for (const InterfaceRecord& scene : world.interfaces) {
        for (const ObjectRecord& object : scene.objects) objects.push_back(&object);
    }
    const auto behaviourOf = [&](const Reference& entity) -> Reference {
        if (entity.state != Reference::State::Live) return Reference::null(Domain::Behaviour);
        switch (entity.domain) {
        case Domain::Actor: return world.room->actors[entity.id].behaviour;
        case Domain::Object: return objects[entity.id]->behaviour;
        case Domain::Item: return world.items[entity.id].behaviour;
        case Domain::Interface: return world.interfaces[entity.id].behaviour;
        default: return Reference::null(Domain::Behaviour);
        }
    };

    // An engine pause context (a speech line's, a sound's).
    const auto checkPause = [&](const snap::PauseRecord& pause, const std::string& name) -> Status {
        if (pause.key > snap::PauseRecord::Key::Host) return fail(name, "pause", "unknown key");
        if (pause.key == snap::PauseRecord::Key::Host) {
            if (auto status = reference(pause.hostKey, Domain::PauseKey, false, name, "pause"); !status) return status;
        } else if (!pause.hostKey.isNull()) {
            return fail(name, "pause", "a global key has no host key");
        }
        return {};
    };
    // Who resolves each token (Snapshots.md, "Relationships"): every pending token has exactly one
    // producer. An interaction and its dispatched handler, whose invocation completion it is,
    // count as one.
    enum class Producer : std::uint8_t { Walk, Interaction, Playback, Speech, Sound, RoomFade, Invocation, CameraMove,
                                         CameraZoom, PropertyOperation };
    struct Produced {
        Producer kind;
        std::size_t index;
    };
    std::map<SnapshotId, Produced> producers;
    const auto produce = [&](const Reference& ref, Producer kind, std::size_t index, const std::string& record) -> Status {
        if (ref.isNull() || ref.state != Reference::State::Live) return {};
        if (const auto [at, inserted] = producers.emplace(ref.id, Produced{kind, index}); !inserted) {
            const bool handler = at->second.kind == Producer::Interaction && kind == Producer::Invocation &&
                                 operations.interactions[at->second.index].handler == Reference::live(Domain::Coroutine,
                                                                                                    static_cast<SnapshotId>(index));
            if (!handler) return fail(record, "token", "belongs to two operations");
        }
        return {};
    };
    const auto ownToken = [&](const Reference& ref, const std::string& record, Producer kind, std::size_t index) {
        return produce(ref, kind, index, record);
    };
    for (std::size_t i = 0; i < operations.walks.size(); ++i) {
        const WalkRecord& walk = operations.walks[i];
        const std::string name = concat("walk ", i);
        if (auto status = liveActor(walk.actor, name); !status) return status;
        if (auto status = reference(walk.request, Domain::MovementRequest, false, name, "request"); !status) return status;
        if (auto status = pendingToken(walk.token, name, "token"); !status) return status;
        if (auto status = ownToken(walk.token, name, Producer::Walk, i); !status) return status;
        // The walk follows its actor's last request, or one replaced in this update (it ends as
        // "replaced"); never another actor's.
        if (walk.request.state == Reference::State::Live && walk.actor.state == Reference::State::Live &&
            !(world.room->actors[walk.actor.id].movementRequest == walk.request)) {
            return fail(name, "request", "is not its actor's walk");
        }
        // An approach (walk_to_entity, interact) is navigated and replanned as its target moves;
        // a forced walk is a straight line that never is.
        const bool current = walk.request.state == Reference::State::Live && walk.actor.state == Reference::State::Live;
        if (current && (walk.target || walk.playerInteraction) &&
            world.room->actors[walk.actor.id].state.movement.mode == room::MovementMode::Forced) {
            return fail(name, "request", "an approach is never forced");
        }
        if (walk.target) {
            if (auto status = value(*walk.target, script::TypeRef(script::ScriptType::Entity), name, "target"); !status) return status;
        } else if (walk.playerInteraction) {
            return fail(name, "target", "an interaction's approach has a target");
        }
    }
    for (std::size_t i = 0; i < operations.interactions.size(); ++i) {
        const InteractionRecord& interaction = operations.interactions[i];
        const std::string name = concat("interaction ", i);
        if (auto status = liveActor(interaction.actor, name); !status) return status;
        if (auto status = value(interaction.target, script::TypeRef(script::ScriptType::Entity), name, "target"); !status) return status;
        if (auto status = reference(interaction.completion, Domain::Token, false, name, "completion"); !status) return status;
        if (interaction.completion.state != Reference::State::Live) return fail(name, "completion", "must be an operation");
        if (auto status = ownToken(interaction.completion, name, Producer::Interaction, i); !status) return status;
        if (auto status = reference(interaction.approach, Domain::Token, true, name, "approach"); !status) return status;
        if (auto status = reference(interaction.arrivalRequest, Domain::MovementRequest, true, name, "arrivalRequest"); !status) {
            return status;
        }
        if (auto status = reference(interaction.handler, Domain::Coroutine, true, name, "handler"); !status) return status;
        if ((interaction.arrivalPosition && !point(*interaction.arrivalPosition)) || !point(interaction.arrivalActorPosition) ||
            (interaction.arrivalDirection && *interaction.arrivalDirection >= room::facingCount)) {
            return fail(name, "arrival", "out of range");
        }
        if (interaction.event.size() > settings.limits.maxStringLength) return fail(name, "event", "too long");
        // The arguments were converted to the handler's parameters when the interaction began;
        // they go to the handler when it is dispatched (then the record has none left).
        const bool dispatchPending = interaction.handler.isNull() && snapshot.script.tokens[interaction.completion.id].state ==
                                                                          script::CompletionToken::State::Pending;
        std::optional<std::vector<script::TypeRef>> parameters;
        const Reference behaviour = behaviourOf(interaction.target.reference);
        if (dispatchPending && interaction.target.reference.state == Reference::State::Live) {
            parameters.emplace();
            if (!behaviour.isNull()) {
                const auto handler = program_->findHandler(snapshot.script.behaviours[behaviour.id].behaviour, interaction.event);
                if (handler) parameters = program_->module().functions[*handler].parameters;
            }
            if (parameters->size() != interaction.arguments.size()) {
                return fail(name, "arguments", concat(interaction.arguments.size(), " arguments for ", parameters->size(), " parameters"));
            }
        }
        for (std::size_t a = 0; a < interaction.arguments.size(); ++a) {
            const auto declared = parameters ? std::optional<script::TypeRef>((*parameters)[a]) : std::nullopt;
            if (auto status = value(interaction.arguments[a], declared, name, concat("arguments[", a, "]")); !status) return status;
        }
    }
    std::set<std::tuple<Domain, SnapshotId, std::size_t, std::uint64_t>> identities;
    for (std::size_t i = 0; i < operations.playbacks.size(); ++i) {
        const PlaybackRecord& playback = operations.playbacks[i];
        const std::string name = concat("playback ", i);
        const Domain domain = playback.entity.domain;
        if (domain != Domain::Actor && domain != Domain::Object && domain != Domain::Layer && domain != Domain::Item) {
            return fail(name, "entity", "not an actor, object, layer or item");
        }
        if (auto status = reference(playback.entity, domain, false, name, "entity"); !status) return status;
        if (playback.entity.state == Reference::State::Live) {
            const std::size_t inRoom = !world.room              ? 0
                                       : domain == Domain::Object ? world.room->objects.size()
                                       : domain == Domain::Layer  ? world.room->layers.size()
                                                                  : world.room->actors.size();
            // Items belong to the session, like interface objects.
            const bool inInterface = domain == Domain::Item || (domain != Domain::Actor && playback.entity.id >= inRoom);
            if (playback.persistent != inInterface) return fail(name, "persistent", "does not match the entity");
            // A playback's end is reported to its operation the moment it happens (and the record
            // goes), so an operation still waiting names the channel's current playback, which
            // is playing or paused and not reported yet; and it can be awaited exactly when that
            // playback's clip does not loop.
            if (const room::AnimationChannels::State* channels = channelsOf(world, domain, playback.entity.id)) {
                const auto index = channelIndex(*channels, playback.channel);
                if (!index) return fail(name, "channel", concat("the entity has no channel '", playback.channel, "'"));
                const room::AnimationChannels::ChannelState& channel = channels->channels[*index];
                const animation::AnimationPlayer::State* state = &channel.playback;
                if (playback.generation > state->generation) {
                    return fail(name, "generation", "is newer than the entity's playback");
                }
                if (playback.generation == state->generation && state->status == animation::PlaybackStatus::Stopped) {
                    return fail(name, "generation", "names a stopped playback");
                }
                const bool pending = playback.token.state == Reference::State::Live && playback.token.id < snapshot.script.tokens.size() &&
                                     snapshot.script.tokens[playback.token.id].state == script::CompletionToken::State::Pending;
                if (pending) {
                    if (playback.generation != state->generation || channel.reportedGeneration >= playback.generation ||
                        (state->status != animation::PlaybackStatus::Playing && state->status != animation::PlaybackStatus::Paused)) {
                        return fail(name, "generation", "names a playback that has ended");
                    }
                    const auto found = loops.find(channels);
                    const std::optional<bool> loop = found != loops.end() && *index < found->second.size()
                                                         ? found->second[*index]
                                                         : std::nullopt;
                    if (!loop) return fail(name, "generation", "names a playback without a clip");
                    if (snapshot.script.tokens[playback.token.id].awaitable == *loop) {
                        return fail(name, "token", "its awaitability does not match whether the animation loops");
                    }
                }
                if (!identities.insert({domain, playback.entity.id, *index, playback.generation}).second) {
                    return fail(name, "generation", "a second operation for the same playback");
                }
            }
        }
        if (auto status = reference(playback.token, Domain::Token, false, name, "token"); !status) return status;
        if (playback.token.state != Reference::State::Live) return fail(name, "token", "must be an operation");
        if (auto status = ownToken(playback.token, name, Producer::Playback, i); !status) return status;
    }
    // Animated properties: one operation per live entity and property, along its curve.
    std::vector<const LayerRecord*> layers;
    if (world.room) {
        for (const LayerRecord& layer : world.room->layers) layers.push_back(&layer);
    }
    for (const InterfaceRecord& scene : world.interfaces) {
        for (const LayerRecord& layer : scene.layers) layers.push_back(&layer);
    }
    std::set<std::tuple<Domain, SnapshotId, std::uint8_t>> animated;
    for (std::size_t i = 0; i < operations.propertyOperations.size(); ++i) {
        const PropertyOperationRecord& operation = operations.propertyOperations[i];
        const std::string name = concat("property operation ", i);
        const Domain domain = operation.target.domain;
        if (domain != Domain::Actor && domain != Domain::Object && domain != Domain::Layer && domain != Domain::Item &&
            domain != Domain::Interface) {
            return fail(name, "target", "not an actor, object, layer, item or interface");
        }
        if (auto status = reference(operation.target, domain, false, name, "target"); !status) return status;
        // Operations end with their entities, so their targets are live.
        if (operation.target.state != Reference::State::Live) return fail(name, "target", "must be a live entity");
        const SnapshotId id = operation.target.id;
        const std::size_t inRoom = !world.room              ? 0
                                   : domain == Domain::Object ? world.room->objects.size()
                                   : domain == Domain::Layer  ? world.room->layers.size()
                                                              : world.room->actors.size();
        const bool persistent = domain == Domain::Item || domain == Domain::Interface ||
                                ((domain == Domain::Object || domain == Domain::Layer) && id >= inRoom);
        if (operation.persistent != persistent) return fail(name, "persistent", "does not match the entity");
        if (operation.property >= animatedPropertyCount) return fail(name, "property", "unknown property");
        const auto property = static_cast<AnimatedProperty>(operation.property);
        if (!changeFits(property, operation.change)) return fail(name, "change", "does not fit the property");
        if (!animated.insert({domain, id, operation.property}).second) {
            return fail(name, "property", "a second operation of the same entity and property");
        }
        if (!std::isfinite(operation.duration) || !(operation.duration > 0.0) || operation.duration > maxOperationSeconds) {
            return fail(name, "duration", "out of range");
        }
        if (!std::isfinite(operation.elapsed) || operation.elapsed < 0.0 || !(operation.elapsed < operation.duration)) {
            return fail(name, "elapsed", "must be less than the duration");
        }
        if (!validEasing(operation.easing)) return fail(name, "easing", "unknown easing");
        if (operation.hideOnCompletion &&
            (domain != Domain::Interface || property != AnimatedProperty::Opacity ||
             std::get<LevelChange>(operation.change).destination != 0.0f || !world.interfaces[id].visible)) {
            return fail(name, "hideOnCompletion", "only a visible interface's fade to 0 hides it");
        }
        if (domain == Domain::Interface && property != AnimatedProperty::Position && property != AnimatedProperty::Opacity) {
            return fail(name, "property", "an interface has only a position and an opacity to animate");
        }
        if (auto status = pendingToken(operation.token, name, "token"); !status) return status;
        if (auto status = ownToken(operation.token, name, Producer::PropertyOperation, i); !status) return status;
        const auto interpolated = [](float saved, float expected, float start, float destination) {
            return std::fabs(static_cast<double>(saved) - static_cast<double>(expected)) <=
                   interpolationTolerance(saved, expected, start, destination);
        };
        switch (property) {
        case AnimatedProperty::Position: {
            const auto& change = std::get<VectorChange>(operation.change);
            if (!point(change.start) || !point(change.destination)) return fail(name, "change", "out of range");
            Vec2 saved;
            switch (domain) {
            case Domain::Actor: {
                const room::ActorInstance::State& actor = world.room->actors[id].state;
                // A walk replaces move_to() the moment it starts.
                if (actor.movement.status == room::MovementStatus::Moving) return fail(name, "target", "the actor is walking");
                saved = actor.position;
                break;
            }
            case Domain::Object: saved = objects[id]->state.position; break;
            case Domain::Layer: saved = layers[id]->state.position; break;
            case Domain::Item: saved = world.items[id].position; break;
            default: saved = world.interfaces[id].position; break;
            }
            // Each update sets the value of its elapsed time; before the first, the entity is at
            // the start, read from it (and only set_position, which ends the operation, moves it).
            const Vec2 expected = vectorAt(change, operation.elapsed, operation.duration, static_cast<Easing>(operation.easing));
            if (!interpolated(saved.x, expected.x, change.start.x, change.destination.x) ||
                !interpolated(saved.y, expected.y, change.start.y, change.destination.y)) {
                return fail(name, "elapsed", "the entity is not where the operation puts it");
            }
            break;
        }
        default: {
            // The appearance of an entity (an interface has only its group opacity).
            const room::Appearance* appearance = nullptr;
            switch (domain) {
            case Domain::Actor: appearance = &world.room->actors[id].state.appearance; break;
            case Domain::Object: appearance = &objects[id]->state.appearance; break;
            case Domain::Layer: appearance = &layers[id]->state.appearance; break;
            case Domain::Item: appearance = &world.items[id].appearance; break;
            default: break;
            }
            const auto easing = static_cast<Easing>(operation.easing);
            if (property == AnimatedProperty::Rotation) {
                const auto& change = std::get<AngleChange>(operation.change);
                if (domain == Domain::Item || appearance == nullptr) return fail(name, "property", "items cannot be rotated");
                if (!std::isfinite(change.start) || change.start < 0.0 || !(change.start < 360.0) || !std::isfinite(change.displacement) ||
                    std::fabs(change.displacement) > static_cast<double>(room::maxRotation)) {
                    return fail(name, "change", "out of range");
                }
                // Compared on the circle: 359.9999 and 0 are neighbours.
                const double difference = std::fabs(static_cast<double>(appearance->rotation) -
                                                    static_cast<double>(rotationAt(change, operation.elapsed, operation.duration, easing)));
                if (std::min(difference, 360.0 - difference) > 1e-3) {
                    return fail(name, "elapsed", "the entity is not where the operation puts it");
                }
            } else if (property == AnimatedProperty::Scale) {
                const auto& change = std::get<VectorChange>(operation.change);
                if (appearance == nullptr) return fail(name, "property", "an interface has no scale");
                if (!room::checkScale(change.start) || !room::checkScale(change.destination)) return fail(name, "change", "out of range");
                const Vec2 expected = vectorAt(change, operation.elapsed, operation.duration, easing);
                if (!interpolated(appearance->scale.x, expected.x, change.start.x, change.destination.x) ||
                    !interpolated(appearance->scale.y, expected.y, change.start.y, change.destination.y)) {
                    return fail(name, "elapsed", "the entity is not where the operation puts it");
                }
            } else if (property == AnimatedProperty::Opacity) {
                const auto& change = std::get<LevelChange>(operation.change);
                if (!room::checkOpacity(change.start) || !room::checkOpacity(change.destination)) {
                    return fail(name, "change", "out of range");
                }
                const float saved = appearance != nullptr ? appearance->opacity : world.interfaces[id].opacity;
                const float expected = levelAt(change, operation.elapsed, operation.duration, easing);
                if (!interpolated(saved, expected, change.start, change.destination)) {
                    return fail(name, "elapsed", "the entity is not where the operation puts it");
                }
            } else {
                const auto& change = std::get<ColorChange>(operation.change);
                if (appearance == nullptr) return fail(name, "property", "an interface has no tint");
                if (!room::checkTint(change.start) || !room::checkTint(change.destination)) return fail(name, "change", "out of range");
                if (appearance->tint != colorAt(change, operation.elapsed, operation.duration, easing)) {
                    return fail(name, "elapsed", "the entity is not where the operation puts it");
                }
            }
            break;
        }
        }
    }
    std::set<std::uint64_t> lines;
    std::set<std::tuple<Domain, Reference::State, SnapshotId>> speakers;
    bool narration = false;
    if (operations.nextSpeechLine == 0) return fail("speech", "nextSpeechLine", "must be positive");
    for (std::size_t i = 0; i < operations.speech.size(); ++i) {
        const SpeechLineRecord& line = operations.speech[i];
        const std::string name = concat("speech line ", i);
        if (line.id == 0 || line.id >= operations.nextSpeechLine || !lines.insert(line.id).second) {
            return fail(name, "id", "not a line number of its own");
        }
        if (line.speaker.type == script::ScriptType::None) {
            if (std::exchange(narration, true)) return fail(name, "speaker", "two lines without a speaker");
            if (line.talking) return fail(name, "talking", "a line without a speaker");
            if (line.talkingChannel != 0) return fail(name, "talkingChannel", "a line without a speaker");
        } else {
            if (auto status = value(line.speaker, script::TypeRef(script::ScriptType::Entity), name, "speaker"); !status) return status;
            if (line.speaker.reference.isNull()) return fail(name, "speaker", "a null speaker");
            const Reference& who = line.speaker.reference;
            if (!speakers.insert({who.domain, who.state, who.id}).second) return fail(name, "speaker", "says two lines");
            if (line.talking && line.speaker.type != script::ScriptType::Actor) return fail(name, "talking", "not an actor");
            if (line.talkingChannel != 0 && line.speaker.type != script::ScriptType::Actor) {
                return fail(name, "talkingChannel", "not an actor");
            }
            // On another channel the line names a playback of that channel: the current one, or
            // an earlier one that a script replaced or stopped (the line then owns nothing any
            // more, AdventureContext::stillTalking, and its end leaves the channel alone).
            if (line.speaker.type == script::ScriptType::Actor && who.state == Reference::State::Live) {
                if (const room::AnimationChannels::State* channels = channelsOf(snapshot.world, Domain::Actor, who.id)) {
                    if (line.talkingChannel >= channels->channels.size()) {
                        return fail(name, "talkingChannel", "the speaker has no such channel");
                    }
                    const animation::AnimationPlayer::State& playback = channels->channels[line.talkingChannel].playback;
                    if (line.talking && line.talkingChannel != 0 &&
                        (*line.talking == 0 || *line.talking > playback.generation)) {
                        return fail(name, "talking", "is not a playback of the channel");
                    }
                }
            }
        }
        if (!std::isfinite(line.remaining) || line.remaining < 0.0) return fail(name, "remaining", "out of range");
        if (line.text.size() > settings.limits.maxStringLength) return fail(name, "text", "too long");
        if (!fonts_->contains(line.font)) return fail(name, "font", concat("unknown font '", line.font, "'"));
        if (line.outlineWidth < 0 || line.outlineWidth > room::maxTextOutlineWidth) return fail(name, "outlineWidth", "out of range");
        if (auto status = pendingToken(line.token, name, "token"); !status) return status;
        if (auto status = ownToken(line.token, name, Producer::Speech, i); !status) return status;
        if (auto status = reference(line.voice, Domain::Sound, true, name, "voice"); !status) return status;
        if (auto status = checkPause(line.pause, name); !status) return status;
    }

    // Audio: every playback's recording and position, and the music player's voices.
    const AudioSnapshot& audio = snapshot.audio;
    for (std::size_t i = 0; i < audio.sounds.size(); ++i) {
        const SoundRecord& sound = audio.sounds[i];
        const std::string name = concat("sound ", i);
        if (sound.recording.size() > settings.limits.maxStringLength) return fail(name, "recording", "too long");
        auto duration = audio_->recordingDuration(sound.recording);
        if (!duration) return fail(name, "recording", duration.error().message);
        if (auto status = reference(sound.owner, Domain::Owner, true, name, "owner"); !status) return status;
        if (sound.bus > AudioBus::Music) return fail(name, "bus", "unknown bus");
        if (!std::isfinite(sound.volume) || sound.volume < 0.0f || !std::isfinite(sound.pan) || std::fabs(sound.pan) > 1.0f) {
            return fail(name, "volume", "out of range");
        }
        if (!std::isfinite(sound.position) || sound.position < 0.0 || sound.position > *duration + 1e-6) {
            return fail(name, "position", concat("outside the recording (", *duration, " seconds)"));
        }
        if (sound.pause) {
            if (auto status = checkPause(*sound.pause, name); !status) return status;
        }
        if (!sound.token.isNull()) {
            if (auto status = pendingToken(sound.token, name, "token"); !status) return status;
            if (auto status = ownToken(sound.token, name, Producer::Sound, i); !status) return status;
            if (sound.loop) return fail(name, "token", "a looping sound never ends by itself, so nobody waits for it");
        }
    }
    const MusicRecord& music = audio.music;
    std::set<SnapshotId> musicSounds;
    bool hasTrack = music.track.empty();
    int voices = 0;
    for (std::size_t i = 0; i < music.voices.size(); ++i) {
        const MusicVoiceRecord& voice = music.voices[i];
        const std::string name = concat("music voice ", i);
        if (!voice.active) {
            if (!voice.track.empty() || !voice.sound.isNull() || voice.gain != 0.0f || voice.target != 0.0f || voice.rate != 0.0) {
                return fail(name, "active", "an unused voice has no state");
            }
            continue;
        }
        ++voices;
        if (auto status = reference(voice.sound, Domain::Sound, false, name, "sound"); !status) return status;
        if (voice.sound.state != Reference::State::Live || !musicSounds.insert(voice.sound.id).second) {
            return fail(name, "sound", "must be a playback of its own");
        }
        const SoundRecord& sound = audio.sounds[voice.sound.id];
        if (sound.recording != voice.track || !sound.loop || !sound.stream || sound.bus != AudioBus::Music || !sound.owner.isNull() ||
            sound.ended || sound.pause) {
            return fail(name, "sound", "must be the track's looping, streamed music playback");
        }
        const auto gain = [](float g) { return std::isfinite(g) && g >= 0.0f && g <= 1.0f; };
        if (!gain(voice.gain) || !gain(voice.target) || !std::isfinite(voice.rate) || voice.rate < 0.0) {
            return fail(name, "gain", "out of range");
        }
        // The logical track fades in (to 1), every other voice out (to 0, released at 0).
        const bool logical = !music.track.empty() && voice.track == music.track;
        if (voice.target != (logical ? 1.0f : 0.0f) || (!logical && voice.gain <= 0.0f) ||
            !progresses(voice.gain, voice.target, voice.rate)) {
            return fail(name, "rate", "the fade cannot arrive at its target");
        }
        if (voice.track == music.track) hasTrack = true;
    }
    if (music.voices[0].active && music.voices[1].active && music.voices[0].track == music.voices[1].track) {
        return fail("music", "voices", "two voices play the same track");
    }
    if (!hasTrack) return fail("music", "track", "no voice plays the logical track");
    if (music.paused && voices == 0) return fail("music", "paused", "nothing to pause");

    // The fades' tokens (their progress is checked with the world).
    if (auto status = produce(world.roomFade.token, Producer::RoomFade, 0, "room fade"); !status) return status;
    if (const auto& move = world.cameraDirection.move) {
        if (auto status = produce(move->token, Producer::CameraMove, 0, "camera movement"); !status) return status;
    }
    if (const auto& zoom = world.cameraDirection.zoom) {
        if (auto status = produce(zoom->token, Producer::CameraZoom, 0, "camera zoom"); !status) return status;
    }
    // Interactions: the approach is the interaction's own walk; a dispatched handler is the
    // target's event handler, invoked with the interaction's completion.
    std::map<SnapshotId, std::size_t> walkTokens;
    for (std::size_t i = 0; i < operations.walks.size(); ++i) walkTokens.emplace(operations.walks[i].token.id, i);
    const auto pending = [&](const Reference& ref) {
        return !ref.isNull() && ref.state == Reference::State::Live &&
               snapshot.script.tokens[ref.id].state == script::CompletionToken::State::Pending;
    };
    for (std::size_t i = 0; i < operations.interactions.size(); ++i) {
        const InteractionRecord& interaction = operations.interactions[i];
        const std::string name = concat("interaction ", i);
        if (interaction.arrivalRequest.state == Reference::State::Live &&
            !(world.room->actors[interaction.actor.id].movementRequest == interaction.arrivalRequest)) {
            return fail(name, "arrivalRequest", "is not its actor's walk");
        }
        if (pending(interaction.approach)) {
            const auto walk = walkTokens.find(interaction.approach.id);
            if (walk == walkTokens.end() || !(operations.walks[walk->second].actor == interaction.actor) ||
                !operations.walks[walk->second].playerInteraction) {
                return fail(name, "approach", "is not the actor's approach walk");
            }
        }
        if (interaction.handler.isNull()) continue;
        if (interaction.handler.state != Reference::State::Live) {
            // Its handler has ended in this update: the interaction is over.
            if (pending(interaction.completion)) return fail(name, "handler", "an ended handler leaves nothing to resolve the interaction");
            continue;
        }
        if (!interaction.approach.isNull()) return fail(name, "approach", "a dispatched interaction has arrived");
        const snap::CoroutineRecord& handler = snapshot.script.coroutines[interaction.handler.id];
        const Reference behaviour = behaviourOf(interaction.target.reference);
        const auto function = behaviour.isNull()
                                  ? std::nullopt
                                  : program_->findHandler(snapshot.script.behaviours[behaviour.id].behaviour, interaction.event);
        if (!(handler.completion == interaction.completion) || behaviour.isNull() || !(handler.behaviour == behaviour) ||
            !function || handler.frames.empty() || handler.frames.front().function != *function) {
            return fail(name, "handler", "is not the target's handler of this interaction");
        }
    }
    // Every coroutine invocation produces its completion; then every pending token has its producer.
    for (std::size_t i = 0; i < snapshot.script.coroutines.size(); ++i) {
        if (auto status = produce(snapshot.script.coroutines[i].completion, Producer::Invocation, i, concat("coroutine ", i)); !status) {
            return status;
        }
    }
    for (std::size_t i = 0; i < operations.interactions.size(); ++i) {
        const InteractionRecord& interaction = operations.interactions[i];
        if (interaction.handler.state == Reference::State::Live &&
            !(snapshot.script.coroutines[interaction.handler.id].completion == interaction.completion)) {
            return fail(concat("interaction ", i), "handler", "is not the target's handler of this interaction");
        }
    }
    for (std::size_t id = 0; id < snapshot.script.tokens.size(); ++id) {
        const snap::TokenRecord& token = snapshot.script.tokens[id];
        if (token.state != script::CompletionToken::State::Pending) continue;
        const auto found = producers.find(static_cast<SnapshotId>(id));
        if (found == producers.end()) return fail(concat("token ", id), "producer", "a pending operation that nothing resolves");
        if (!token.awaitable && found->second.kind != Producer::Playback) {
            return fail(concat("token ", id), "awaitable", "only a looping animation's playback cannot be awaited");
        }
    }
    for (const auto& [field, ref] : {std::pair{"startOutcome", snapshot.lifecycle.startOutcome}, std::pair{"ready", snapshot.lifecycle.ready}}) {
        if (!pending(ref)) continue;
        if (const auto found = producers.find(ref.id); found == producers.end() || found->second.kind != Producer::Invocation) {
            return fail("lifecycle", field, "must be a lifecycle handler's invocation");
        }
    }
    std::set<SnapshotId> recorded;
    for (std::size_t i = 0; i < operations.recorded.size(); ++i) {
        const Reference& ref = operations.recorded[i];
        const std::string name = concat("recorded ", i);
        if (auto status = reference(ref, Domain::Token, false, name, "token"); !status) return status;
        if (ref.state != Reference::State::Live || !recorded.insert(ref.id).second) return fail(name, "token", "must be an outcome of its own");
        const snap::TokenRecord& token = snapshot.script.tokens[ref.id];
        if (token.state == script::CompletionToken::State::Pending || token.delivered) {
            return fail(name, "token", "must be an outcome that is not yet delivered");
        }
    }
    std::set<SnapshotId> erring;
    for (std::size_t i = 0; i < operations.saveErrors.size(); ++i) {
        const SaveErrorRecord& error = operations.saveErrors[i];
        const std::string name = concat("save error ", i);
        if (auto status = reference(error.coroutine, Domain::Coroutine, false, name, "coroutine"); !status) return status;
        if (error.coroutine.state != Reference::State::Live || !erring.insert(error.coroutine.id).second) {
            return fail(name, "coroutine", "must be a running coroutine with no other save error");
        }
        if (error.message.empty() || error.message.size() > maxSaveErrorBytes || !utf8::isValid(error.message)) {
            return fail(name, "message", concat("must be 1 to ", maxSaveErrorBytes, " bytes of UTF-8"));
        }
    }
    return {};
}

// --- restoration ---------------------------------------------------------------------------------

Status AdventureRuntime::applySnapshot(const SessionSnapshot& snapshot)
{
    SCHUIMM_VERIFY(!host_.isUpdating(), "a snapshot is restored between frames");
    const WorldSnapshot& world = snapshot.world;
    AdventureContext& context = natives_.context();
    if (started_ || room_ || host_.activeCount() != 0) {
        return makeError(ErrorCode::InvalidState, "a snapshot is restored into a fresh session only");
    }

    // 1. The interfaces, in load order: the persistent ones exist, the others are created; a
    //    persistent one the snapshot does not have was unloaded and stays so. None runs init().
    std::vector<std::unique_ptr<InterfaceScene>> scenes;
    for (const InterfaceRecord& record : world.interfaces) {
        auto existing = std::ranges::find_if(interfaces_, [&](const auto& scene) { return scene && scene->id() == record.id; });
        if (existing != interfaces_.end()) {
            scenes.push_back(std::move(*existing));
            continue;
        }
        const auto definition = std::ranges::find_if(interfaceDefinitions_, [&](const room::LoadedInterface& d) { return d.resource->id == record.id; });
        if (definition == interfaceDefinitions_.end()) return makeError(ErrorCode::InvalidData, concat("unknown interface '", record.id, "'"));
        auto created = createScene(*definition);
        if (!created) return std::unexpected(created.error());
        scenes.push_back(std::move(*created));
    }
    interfaces_ = std::move(scenes);
    interfacesInitialized_ = true;

    // 2. The room, without handlers (its camera is reset here and restored below).
    if (world.room) {
        const auto* entered = context.findRoom(world.room->id);
        if (entered == nullptr) return makeError(ErrorCode::InvalidData, concat("unknown room '", world.room->id, "'"));
        const AssetPath path = entered->path;
        auto loaded = prepareRoom(path);
        if (!loaded) return std::unexpected(loaded.error());
        if (auto status = enterPrepared(path, *loaded, false); !status) return status;
    }

    // 3. Identities: every live record is bound to its new entity.
    std::array<std::size_t, snap::domainCount> live{};
    std::array<std::size_t, snap::domainCount> stale{};
    const snap::ReferenceShape shape = shapeOf(snapshot);
    for (const Domain domain : hostDomains) {
        live[index(domain)] = shape.live[index(domain)];
        stale[index(domain)] = shape.stale[index(domain)];
    }
    WorldRestoreMapper mapper(live, stale, host_);
    const auto bind = [&](Domain domain, std::size_t id, std::uint64_t key) {
        return mapper.bind(domain, static_cast<SnapshotId>(id), key);
    };
    for (std::size_t i = 0; i < context.rooms_.size(); ++i) {
        if (auto status = bind(Domain::Room, i, context.rooms_[i].handle.id); !status) return status;
    }
    std::vector<room::RoomObject*> objects;
    std::vector<room::SceneryLayer*> layers;
    if (room_) {
        const auto actors = room_->actors();
        for (std::size_t i = 0; i < actors.size(); ++i) {
            if (auto status = bind(Domain::Actor, i, actors[i].handle().id); !status) return status;
            // Walk requests are unique in the process: the actor's last one gets a fresh id.
            const Reference& request = world.room->actors[i].movementRequest;
            if (request.isNull()) continue;
            if (auto status = bind(Domain::MovementRequest, request.id, room::allocateMovementRequest()); !status) return status;
        }
        for (room::RoomObject& object : room_->objects()) objects.push_back(&object);
        for (room::SceneryLayer& layer : room_->layers()) layers.push_back(&layer);
    }
    for (std::size_t i = 0; i < interfaces_.size(); ++i) {
        if (auto status = bind(Domain::Interface, i, interfaces_[i]->handle().id); !status) return status;
        for (room::RoomObject& object : interfaces_[i]->objects()) objects.push_back(&object);
        for (room::SceneryLayer& layer : interfaces_[i]->layers()) layers.push_back(&layer);
    }
    for (std::size_t i = 0; i < objects.size(); ++i) {
        if (auto status = bind(Domain::Object, i, objects[i]->handle().id); !status) return status;
    }
    for (std::size_t i = 0; i < layers.size(); ++i) {
        if (auto status = bind(Domain::Layer, i, layers[i]->handle().id); !status) return status;
    }
    const auto items = inventory_.items();
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (auto status = bind(Domain::Item, i, items[i].handle.id); !status) return status;
    }
    // Sound handles are unique in the process: every playback gets a fresh one.
    std::vector<script::ObjectRef> soundHandles;
    for (std::size_t i = 0; i < snapshot.audio.sounds.size(); ++i) {
        soundHandles.push_back(script::allocateEntityHandle());
        if (auto status = bind(Domain::Sound, i, soundHandles.back().id); !status) return status;
    }
    for (std::size_t i = 0; i < world.pauseKeys.size(); ++i) {
        const PauseKeyRecord& key = world.pauseKeys[i];
        std::uint64_t restored = 0;
        if (key.kind == PauseKeyRecord::Kind::Room) {
            restored = room_->pauseKey();
        } else {
            auto handle = mapper.handle(key.entity, key.entity.domain);
            if (!handle) return std::unexpected(handle.error());
            restored = handle->id;
        }
        if (auto status = bind(Domain::PauseKey, i, restored); !status) return status;
    }
    for (std::size_t i = 0; i < world.owners.size(); ++i) {
        const OwnerRecord& owner = world.owners[i];
        script::ExecutionOwner restored = owner_;
        switch (owner.kind) {
        case OwnerRecord::Kind::Session: break;
        case OwnerRecord::Kind::Room: restored = room_->owner(); break;
        case OwnerRecord::Kind::Actor: restored = room_->actorOwner(room_->actors()[owner.index].id()); break;
        case OwnerRecord::Kind::Interface: restored = interfaces_[owner.index]->owner(); break;
        }
        if (auto status = bind(Domain::Owner, i, restored); !status) return status;
    }
    if (auto status = mapper.complete(); !status) return status;

    // 4. The script state: the entities' behaviour instances are bound, the rest is created.
    snap::ScriptRestore restore(snapshot.script, globals_, mapper);
    const auto bindBehaviour = [&](const Reference& reference, const std::shared_ptr<script::BehaviourInstance>& instance) -> Status {
        if (reference.isNull()) return {};
        return restore.bindBehaviour(reference.id, instance);
    };
    if (world.room) {
        if (auto status = bindBehaviour(world.room->behaviour, room_->roomScript()); !status) return status;
        for (const ActorRecord& actor : world.room->actors) {
            if (auto status = bindBehaviour(actor.behaviour, room_->actorScript(actor.id)); !status) return status;
        }
        for (const ObjectRecord& object : world.room->objects) {
            if (auto status = bindBehaviour(object.behaviour, room_->objectScript(object.id)); !status) return status;
        }
    }
    for (std::size_t i = 0; i < world.interfaces.size(); ++i) {
        InterfaceScene& scene = *interfaces_[i];
        if (auto status = bindBehaviour(world.interfaces[i].behaviour, scene.script()); !status) return status;
        for (const ObjectRecord& object : world.interfaces[i].objects) {
            if (auto status = bindBehaviour(object.behaviour, scene.behaviour(scene.object(object.id))); !status) return status;
        }
    }
    for (std::size_t i = 0; i < world.items.size(); ++i) {
        if (auto status = bindBehaviour(world.items[i].behaviour, items[i].behaviour); !status) return status;
    }
    if (auto status = restore.prepare(host_.scheduler()); !status) return status;

    // 5. The entities' state (no events, no handlers).
    const auto restoreObject = [&](room::RoomObject& object, const ObjectRecord& record) -> Status {
        if (auto status = object.restoreState(record.state); !status) return status;
        if (record.image.isNull()) {
            object.resetImage();
            return {};
        }
        auto image = restore.image(record.image);
        if (!image) return std::unexpected(image.error());
        object.setImage(std::move(*image), record.imageSize);
        return {};
    };
    if (world.room) {
        room_->setPauseable(world.room->pauseable);
        if (auto status = room_->setLightMap(world.room->lightMap); !status) return status; // Validated above.
        auto actors = room_->actors();
        for (std::size_t i = 0; i < actors.size(); ++i) {
            const ActorRecord& record = world.room->actors[i];
            room::ActorInstance::State state = record.state;
            auto request = mapper.handle(record.movementRequest, Domain::MovementRequest);
            if (!request) return std::unexpected(request.error());
            state.movement.request = request->id;
            if (auto status = actors[i].restoreState(state); !status) return status;
        }
        auto roomObjects = room_->objects();
        for (std::size_t i = 0; i < roomObjects.size(); ++i) {
            if (auto status = restoreObject(roomObjects[i], world.room->objects[i]); !status) return status;
        }
        auto roomLayers = room_->layers();
        for (std::size_t i = 0; i < roomLayers.size(); ++i) {
            if (auto status = roomLayers[i].restoreState(world.room->layers[i].state); !status) return status;
        }
    }
    for (std::size_t i = 0; i < world.interfaces.size(); ++i) {
        const InterfaceRecord& record = world.interfaces[i];
        InterfaceScene& scene = *interfaces_[i];
        if (auto status = scene.restoreState({record.position, record.visible, record.modal, record.order, record.pauseable,
                                              record.opacity});
            !status) {
            return status;
        }
        auto sceneObjects = scene.objects();
        for (std::size_t o = 0; o < sceneObjects.size(); ++o) {
            if (auto status = restoreObject(sceneObjects[o], record.objects[o]); !status) return status;
        }
        auto sceneLayers = scene.layers();
        for (std::size_t l = 0; l < sceneLayers.size(); ++l) {
            if (auto status = sceneLayers[l].restoreState(record.layers[l].state); !status) return status;
        }
    }
    for (std::size_t i = 0; i < world.items.size(); ++i) {
        const ItemRecord& record = world.items[i];
        ItemInstance& item = items[i];
        item.name = record.name;
        item.visible = record.visible;
        item.interactive = record.interactive;
        item.pauseable = record.pauseable;
        item.position = record.position;
        item.appearance = record.appearance;
        if (record.animation) {
            auto restored = item.animation.restored(*record.animation, concat("item '", record.id, "'"));
            if (!restored) return std::unexpected(restored.error()); // Validated already.
            item.animation = std::move(*restored);
        }
        auto scene = mapper.handle(record.scene, Domain::Interface);
        if (!scene) return std::unexpected(scene.error());
        item.scene = *scene;
    }
    std::vector<script::ObjectRef> contents;
    for (const Reference& reference : world.inventory) {
        auto item = mapper.handle(reference, Domain::Item);
        if (!item) return std::unexpected(item.error());
        contents.push_back(*item);
    }
    inventory_.restoreContents(std::move(contents), world.inventoryChanged);

    // 6. Operations in progress, each with its abandon handler again.
    const OperationsSnapshot& operations = snapshot.operations;
    const auto optionalToken = [&](const Reference& reference) -> Result<script::CompletionRef> {
        if (reference.isNull()) return script::CompletionRef{};
        return restore.token(reference);
    };
    const auto pauseContext = [&](const snap::PauseRecord& record) -> Result<script::PauseContext> {
        script::PauseKey key = record.key == snap::PauseRecord::Key::GlobalUnpauseable ? script::pauseKeyGlobalUnpauseable
                                                                                       : script::pauseKeyGlobal;
        if (record.key == snap::PauseRecord::Key::Host) {
            auto restored = mapper.restorePauseKey(record.hostKey);
            if (!restored) return std::unexpected(restored.error());
            key = *restored;
        }
        return script::PauseContext{key, record.override};
    };
    // The playbacks first (speech lines refer to their voices), started where they were.
    const AudioSnapshot& audio = snapshot.audio;
    for (std::size_t i = 0; i < audio.sounds.size(); ++i) {
        const SoundRecord& record = audio.sounds[i];
        GameAudio::Saved saved;
        saved.handle = soundHandles[i];
        saved.recording = record.recording;
        if (!record.owner.isNull()) {
            auto owner = mapper.restoreOwner(record.owner);
            if (!owner) return std::unexpected(owner.error());
            saved.owner = *owner;
        }
        saved.bus = record.bus;
        saved.loop = record.loop;
        saved.stream = record.stream;
        saved.paused = record.paused;
        saved.ended = record.ended;
        saved.volume = record.volume;
        saved.pan = record.pan;
        saved.position = record.position;
        if (record.pause) {
            auto pause = pauseContext(*record.pause);
            if (!pause) return std::unexpected(pause.error());
            saved.pause = *pause;
        }
        auto token = optionalToken(record.token);
        if (!token) return std::unexpected(token.error());
        saved.token = std::move(*token);
        if (auto status = audio_->restore(saved); !status) return status;
    }
    MusicPlayer::Saved music;
    music.track = audio.music.track;
    music.paused = audio.music.paused;
    for (std::size_t i = 0; i < music.voices.size(); ++i) {
        const MusicVoiceRecord& voice = audio.music.voices[i];
        if (!voice.active) continue;
        auto sound = mapper.handle(voice.sound, Domain::Sound);
        if (!sound) return std::unexpected(sound.error());
        music.voices[i] = {true, voice.track, *sound, voice.gain, voice.target, voice.rate};
    }
    music_->restore(music);

    for (const WalkRecord& record : operations.walks) {
        auto actor = mapper.handle(record.actor, Domain::Actor);
        auto request = mapper.handle(record.request, Domain::MovementRequest);
        auto token = restore.token(record.token);
        if (!actor || !request || !token) return makeError(ErrorCode::InvalidData, "a walk cannot be restored");
        std::optional<script::Value> target;
        if (record.target) {
            auto value = restore.value(*record.target);
            if (!value) return std::unexpected(value.error());
            target = std::move(*value);
        }
        (*token)->setAbandonHandler([&context, identity = token->get()] { context.abandonWalk(identity); });
        context.walks_.push_back({*actor, request->id, std::move(*token), std::move(target), record.playerInteraction});
    }
    for (const InteractionRecord& record : operations.interactions) {
        auto actor = mapper.handle(record.actor, Domain::Actor);
        auto target = restore.value(record.target);
        auto completion = restore.token(record.completion);
        auto approach = optionalToken(record.approach);
        auto arrivalRequest = mapper.handle(record.arrivalRequest, Domain::MovementRequest);
        if (!actor || !target || !completion || !approach || !arrivalRequest) {
            return makeError(ErrorCode::InvalidData, "an interaction cannot be restored");
        }
        std::vector<script::Value> arguments;
        for (const ValueRecord& argument : record.arguments) {
            auto value = restore.value(argument);
            if (!value) return std::unexpected(value.error());
            arguments.push_back(std::move(*value));
        }
        script::CoroutineHandle handler;
        if (!record.handler.isNull()) {
            auto coroutine = restore.coroutine(record.handler);
            if (!coroutine) return std::unexpected(coroutine.error());
            handler = *coroutine;
        }
        if ((*completion)->isPending()) {
            (*completion)->setAbandonHandler([&context, identity = completion->get()] { context.cancelInteraction(identity, "cancelled"); });
        }
        AdventureContext::ApproachTarget arrival{record.arrivalPosition, std::nullopt};
        if (record.arrivalDirection) arrival.direction = static_cast<room::Facing>(*record.arrivalDirection);
        context.interactions_.push_back({*actor, std::move(*target), record.event, std::move(arguments), record.roomTarget,
                                         &host_.scheduler(), std::move(*completion), std::move(*approach), arrival,
                                         arrivalRequest->id, record.arrivalActorPosition, handler, false});
    }
    for (const PlaybackRecord& record : operations.playbacks) {
        auto entity = mapper.handle(record.entity, record.entity.domain);
        auto token = restore.token(record.token);
        if (!entity || !token) return makeError(ErrorCode::InvalidData, "an animation operation cannot be restored");
        // A live entity's channel was validated; an expired entity's playback never reports again.
        std::size_t channel = std::numeric_limits<std::size_t>::max();
        if (record.entity.state == Reference::State::Live) {
            if (const auto* channels = channelsOf(snapshot.world, record.entity.domain, record.entity.id)) {
                channel = channelIndex(*channels, record.channel).value_or(channel);
            }
        }
        context.playbacks_.push_back({*entity, record.entity.domain == Domain::Actor, record.persistent, channel,
                                      record.generation, std::move(*token)});
    }
    for (const PropertyOperationRecord& record : operations.propertyOperations) {
        auto target = mapper.handle(record.target, record.target.domain);
        auto token = restore.token(record.token);
        if (!target || !token) return makeError(ErrorCode::InvalidData, "an animated property cannot be restored");
        script::Value value;
        switch (record.target.domain) {
        case Domain::Actor: value = script::Value::fromActor(*target); break;
        case Domain::Object: value = script::Value::fromObject(*target); break;
        case Domain::Layer: value = script::Value::fromLayer(*target); break;
        case Domain::Item: value = script::Value::fromItem(*target); break;
        default: value = script::Value::fromInterface(*target); break;
        }
        (*token)->setAbandonHandler([&context, identity = token->get()] { context.abandonPropertyOperation(identity); });
        context.propertyOperations_.push_back({std::move(value), record.persistent, static_cast<AnimatedProperty>(record.property),
                                               record.change, record.duration, record.elapsed, static_cast<Easing>(record.easing),
                                               std::move(*token), record.hideOnCompletion});
    }
    for (const SpeechLineRecord& record : operations.speech) {
        AdventureContext::SpeechLine line;
        line.id = record.id;
        if (record.speaker.type != script::ScriptType::None) {
            auto speaker = restore.value(record.speaker);
            if (!speaker) return std::unexpected(speaker.error());
            line.speaker = speaker->asReference();
            line.speakerValue = std::move(*speaker);
        }
        line.text = record.text;
        line.remaining = record.remaining;
        line.timed = record.timed;
        auto token = restore.token(record.token);
        if (!token) return std::unexpected(token.error());
        (*token)->setAbandonHandler([&context, id = record.id] { context.abandonSpeech(id); });
        line.token = std::move(*token);
        line.font = record.font;
        line.color = record.color;
        line.outlineColor = record.outlineColor;
        line.outlineWidth = record.outlineWidth;
        line.showText = record.showText;
        auto voice = mapper.handle(record.voice, Domain::Sound);
        if (!voice) return std::unexpected(voice.error());
        line.voice = *voice;
        auto pause = pauseContext(record.pause);
        if (!pause) return std::unexpected(pause.error());
        line.pause = *pause;
        line.talking = record.talking;
        line.talkingChannel = static_cast<std::size_t>(record.talkingChannel);
        context.speech_.push_back(std::move(line));
    }
    context.nextSpeechLine_ = operations.nextSpeechLine;
    for (const Reference& reference : operations.recorded) {
        auto token = restore.token(reference);
        if (!token) return std::unexpected(token.error());
        context.recorded_.push_back(std::move(*token));
    }
    for (const SaveErrorRecord& record : operations.saveErrors) {
        auto coroutine = restore.coroutine(record.coroutine);
        if (!coroutine) return std::unexpected(coroutine.error());
        context.saveErrors_.push_back({*coroutine, record.message});
    }

    // 7. Rooms, presentation and lifecycle.
    const auto handle = [&](const Reference& reference, Domain domain) { return mapper.handle(reference, domain); };
    auto current = handle(world.currentRoom, Domain::Room);
    auto previous = handle(world.previousRoom, Domain::Room);
    auto entry = handle(world.entryObject, Domain::Object);
    auto cameraTarget = handle(world.cameraTarget, Domain::Actor);
    auto cursorItem = handle(world.cursorItem, Domain::Item);
    for (const auto* resolved : {&current, &previous, &entry, &cameraTarget, &cursorItem}) {
        if (!*resolved) return std::unexpected(resolved->error());
    }
    context.currentRoom_ = *current;
    context.previousRoom_ = *previous;
    context.entryObject_ = *entry;
    // The camera as it was asked for (its effective position follows), then how it is directed:
    // operations continue from their original start along the same easing.
    if (Camera2D* camera = context.camera(); camera != nullptr && world.camera) {
        camera->restore(world.camera->requested, world.camera->zoom);
    }
    {
        const CameraDirectionRecord& record = world.cameraDirection;
        AdventureContext::CameraDirection& direction = context.cameraDirection_;
        direction = {};
        direction.target = *cameraTarget;
        direction.smoothing = record.smoothing;
        direction.deadZone = record.deadZone;
        const auto operationToken = [&](const Reference& ref) -> Result<script::CompletionRef> {
            auto token = restore.token(ref);
            if (!token) return std::unexpected(token.error());
            (*token)->setAbandonHandler([&context, identity = token->get()] { context.abandonCameraOperation(identity); });
            return token;
        };
        if (record.move) {
            auto token = operationToken(record.move->token);
            if (!token) return std::unexpected(token.error());
            direction.move = AdventureContext::CameraMove{record.move->start, record.move->destination, record.move->duration,
                                                          record.move->elapsed, static_cast<Easing>(record.move->easing),
                                                          std::move(*token)};
        }
        if (record.zoom) {
            auto token = operationToken(record.zoom->token);
            if (!token) return std::unexpected(token.error());
            direction.zoom = AdventureContext::CameraZoom{record.zoom->start, record.zoom->destination, record.zoom->duration,
                                                          record.zoom->elapsed, static_cast<Easing>(record.zoom->easing),
                                                          std::move(*token)};
        }
    }
    context.cursor_.reset();
    if (world.cursor) context.cursor_ = *world.cursor;
    context.cursorItem_ = *cursorItem;
    // As it was: restoring never restarts the animated cursor.
    context.cursorPlayer_ = {};
    if (world.cursorPlayback) {
        const bool restored = context.cursorPlayer_.restoreState(game_.cursors[*world.cursor].resolved, *world.cursorPlayback);
        SCHUIMM_ASSERT(restored, "the cursor's playback was validated");
        (void)restored;
    }
    context.cursorVisible_ = world.cursorVisible;
    if (ItemInstance* item = inventory_.find(context.cursorItem_); item != nullptr && context.cursorTextureCache_ != nullptr) {
        if (auto status = item->prepareTexture(*context.cursorTextureCache_); !status) return status;
    }
    const RoomFadeRecord& fade = world.roomFade;
    context.roomFade_ = {fade.amount, fade.target, fade.rate, fade.color, {}, false};
    if (!fade.token.isNull()) {
        auto token = restore.token(fade.token);
        if (!token) return std::unexpected(token.error());
        context.roomFade_.token = std::move(*token);
    }
    context.speechOverrides_.clear();
    for (const SpeechOverrideRecord& record : world.speechOverrides) {
        auto entity = handle(record.entity, record.entity.domain);
        if (!entity) return std::unexpected(entity.error());
        AdventureContext::SpeechOverride& override = context.speechOverrides_[entity->id];
        override.font = record.font;
        override.color = record.color;
        override.outlineColor = record.outlineColor;
        override.outlineWidth = record.outlineWidth;
        override.offsetMode = static_cast<AdventureContext::SpeechOverride::Offset>(record.offsetMode);
        override.offset = record.offset;
        if (record.anchor) {
            override.anchor = AdventureContext::SpeechAnchor{record.anchor->position,
                                                             static_cast<AdventureContext::SpeechSpace>(record.anchor->space)};
        }
    }
    context.narrationAnchor_.reset();
    if (world.narrationAnchor) {
        context.narrationAnchor_ = AdventureContext::SpeechAnchor{world.narrationAnchor->position,
                                                                  static_cast<AdventureContext::SpeechSpace>(world.narrationAnchor->space)};
    }
    started_ = snapshot.lifecycle.started;
    playtime_ = snapshot.playtimeNanoseconds;
    for (auto [reference, target] : {std::pair{&snapshot.lifecycle.startOutcome, &startOutcome_}, std::pair{&snapshot.lifecycle.ready, &ready_}}) {
        *target = {};
        if (reference->isNull()) continue;
        auto token = restore.token(*reference);
        if (!token) return std::unexpected(token.error());
        *target = std::move(*token);
    }

    // 8. The coroutines go back into the scheduler (nothing runs), then the derived state.
    if (auto status = restore.commit(host_.scheduler()); !status) return status;
    context.gamePaused_ = false; // Transient: a restored session starts unpaused.
    context.refreshExternals();
    updateNativeCursor();
    // The pointer's entity now is not a change (no mouse_over_changed for the restore itself).
    lastMouseOver_ = context.mouseOver().asReference();
    return {};
}

} // namespace schuimm::adventure

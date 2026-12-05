// Session snapshots of the adventure layer (Snapshots.md, "World state"): capturing the world of
// a running session together with its script state, checking a snapshot against the session's
// content, and rebuilding it in a fresh runtime without running any lifecycle handler.

#include "Adventure/AdventureRuntime.h"
#include "Core/Common/Assert.h"
#include "Core/Common/StringBuilder.h"
#include "Room/RoomScript.h"
#include "Script/Runtime/EntityHandles.h"

#include <algorithm>
#include <cmath>
#include <set>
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
                                    Domain::PauseKey}) {
            identities_.setStaleAllocator(domain, [](SnapshotId) { return script::allocateEntityHandle().id; });
        }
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
    if (world.room) {
        shape.live[index(Domain::Actor)] = world.room->actors.size();
        objects = world.room->objects.size();
    }
    for (const InterfaceRecord& scene : world.interfaces) objects += scene.objects.size();
    shape.live[index(Domain::Object)] = objects;
    shape.live[index(Domain::Interface)] = world.interfaces.size();
    shape.live[index(Domain::Item)] = world.items.size();
    shape.live[index(Domain::Room)] = world.rooms.size();
    shape.live[index(Domain::PauseKey)] = world.pauseKeys.size();
    shape.live[index(Domain::Owner)] = world.owners.size();
    shape.live[index(Domain::Array)] = snapshot.script.arrays.size();
    shape.live[index(Domain::Image)] = snapshot.script.images.size();
    shape.live[index(Domain::Token)] = snapshot.script.tokens.size();
    shape.live[index(Domain::Behaviour)] = snapshot.script.behaviours.size();
    shape.live[index(Domain::Coroutine)] = snapshot.script.coroutines.size();
    for (const Domain domain : {Domain::Actor, Domain::Object, Domain::Item, Domain::Interface, Domain::Sound, Domain::Room,
                                Domain::PauseKey, Domain::Owner}) {
        shape.stale[index(domain)] = world.stale[index(domain)];
    }
    shape.stale[index(Domain::Coroutine)] = snapshot.script.staleCoroutines;
    return shape;
}

bool finite(Vec2 v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y); }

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

} // namespace

// --- eligibility ------------------------------------------------------------------------------------

std::optional<std::string> AdventureRuntime::snapshotIneligibility() const
{
    const AdventureContext& context = natives_.context();
    if (host_.isUpdating()) return "the scripts are running (capture between frames)";
    if (failure_ || pendingFailure_) return "the game session has stopped";
    if (context.sessionRequest_ != AdventureContext::SessionRequest::None) return "a restart or quit is pending";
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
    // Operations in progress are captured from Stage D (operations) and E (audio) on.
    if (!context.walks_.empty() || !context.interactions_.empty()) return "an actor is walking or interacting";
    if (room_) {
        for (const room::ActorInstance& actor : room_->actors()) {
            if (actor.isWalking()) return concat("the actor '", actor.id(), "' is walking");
        }
    }
    if (!context.playbacks_.empty()) return "an animation is being waited for";
    if (!context.speech_.empty()) return "a line is being spoken";
    if (!context.recorded_.empty()) return "operation outcomes are waiting to be delivered";
    if (audio_->playbackCount() > 0 || !music_->track().empty()) return "sounds or music are playing";
    return host_.scheduler().snapshotIneligibility();
}

// --- capture -----------------------------------------------------------------------------------------

Result<SessionSnapshot> AdventureRuntime::captureSnapshot()
{
    if (auto reason = snapshotIneligibility()) return std::unexpected(ineligible(std::move(*reason)));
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
            mapper.addOwner(room_->actorOwner(actors[i].id()), {OwnerRecord::Kind::Actor, static_cast<std::uint32_t>(i)});
        }
        for (const room::RoomObject& object : room_->objects()) mapper.addLive(Domain::Object, object.handle().id);
    }
    for (std::size_t i = 0; i < interfaces_.size(); ++i) {
        const InterfaceScene& scene = *interfaces_[i];
        mapper.addLive(Domain::Interface, scene.handle().id);
        mapper.addOwner(scene.owner(), {OwnerRecord::Kind::Interface, static_cast<std::uint32_t>(i)});
        for (const room::RoomObject& object : scene.objects()) mapper.addLive(Domain::Object, object.handle().id);
    }
    for (const ItemInstance& item : inventory_.items()) mapper.addLive(Domain::Item, item.handle.id);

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
        auto own = behaviour(room_->roomScript());
        if (!own) return std::unexpected(own.error());
        room.behaviour = *own;
        for (const room::ActorInstance& actor : room_->actors()) {
            auto reference = behaviour(room_->actorScript(actor.id()));
            if (!reference) return std::unexpected(reference.error());
            room.actors.push_back({actor.id(), actor.captureState(), *reference});
        }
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
        record.layer = state.layer;
        record.pauseable = state.pauseable;
        record.opacity = state.opacity;
        record.fadeTarget = state.fadeTarget;
        record.fadeRate = state.fadeRate;
        auto fade = token(state.fadeToken);
        if (!fade) return std::unexpected(fade.error());
        record.fadeToken = *fade;
        auto own = behaviour(scene->script());
        if (!own) return std::unexpected(own.error());
        record.behaviour = *own;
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
                               mapper.entity(Domain::Interface, item.scene), *reference});
    }
    for (const script::ObjectRef handle : inventory_.contents()) world.inventory.push_back(mapper.entity(Domain::Item, handle));
    world.inventoryChanged = inventory_.changePending();

    if (const Camera2D* camera = context.camera()) world.camera = CameraRecord{camera->position(), camera->zoom()};
    world.cameraTarget = mapper.entity(Domain::Actor, context.cameraTarget_);
    if (context.cursor_) world.cursor = static_cast<std::uint32_t>(*context.cursor_);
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
    auto startOutcome = token(startOutcome_);
    if (!startOutcome) return std::unexpected(startOutcome.error());
    snapshot.lifecycle.startOutcome = *startOutcome;
    auto ready = token(ready_);
    if (!ready) return std::unexpected(ready.error());
    snapshot.lifecycle.ready = *ready;

    // The script state last: it records every coroutine, global and object reached so far.
    auto script = capture.finish();
    if (!script) return std::unexpected(script.error());
    snapshot.script = std::move(*script);
    world.pauseKeys = std::move(mapper.pauseKeys);
    world.owners = std::move(mapper.owners);
    for (const Domain domain : {Domain::Actor, Domain::Object, Domain::Item, Domain::Interface, Domain::Sound, Domain::Room,
                                Domain::PauseKey, Domain::Owner}) {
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
        if (world.stale[d] != 0 && !isEntityDomain(domain) && domain != Domain::Sound && domain != Domain::Room &&
            domain != Domain::PauseKey && domain != Domain::Owner) {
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
        if (auto status = behaviourOf(record.behaviour, instance.roomScript(), nullptr, name); !status) return status;
        auto actors = instance.actors();
        if (record.actors.size() != actors.size()) return std::unexpected(worldInvalid(name, "actors", "not the room's actors"));
        for (std::size_t i = 0; i < actors.size(); ++i) {
            const ActorRecord& actor = record.actors[i];
            const std::string actorName = concat("actor '", actor.id, "'");
            if (actor.id != actors[i].id()) return std::unexpected(worldInvalid(actorName, "id", concat("expected '", actors[i].id(), "'")));
            if (auto status = actors[i].restoreState(actor.state); !status) {
                return std::unexpected(worldInvalid(actorName, "state", status.error().message));
            }
            const snap::ValueRecord expected = self(script::ScriptType::Actor, Domain::Actor, i);
            if (auto status = behaviourOf(actor.behaviour, instance.actorScript(actor.id), &expected, actorName); !status) return status;
        }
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
        if (auto status = scene.restoreState({record.position, record.visible, record.modal, record.layer, record.pauseable,
                                              record.opacity, record.fadeTarget, record.fadeRate, {}});
            !status) {
            return std::unexpected(worldInvalid(name, "state", status.error().message));
        }
        if (auto status = reference(record.fadeToken, Domain::Token, true, name, "fadeToken"); !status) return status;
        const snap::ValueRecord expected = self(script::ScriptType::Interface, Domain::Interface, i);
        if (auto status = behaviourOf(record.behaviour, scene.script(), &expected, name); !status) return status;
        auto objects = scene.objects();
        if (record.objects.size() != objects.size()) return std::unexpected(worldInvalid(name, "objects", "not the interface's objects"));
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
        const snap::ValueRecord expected = self(script::ScriptType::Item, Domain::Item, i);
        if (auto status = behaviourOf(record.behaviour, items[i].behaviour, &expected, name); !status) return status;
    }
    std::set<SnapshotId> possessed;
    for (const Reference& item : world.inventory) {
        if (auto status = liveOnly(item, Domain::Item, "inventory", "item"); !status) return status;
        if (!possessed.insert(item.id).second) return std::unexpected(worldInvalid("inventory", "item", "possessed twice"));
    }

    // Presentation.
    if (world.camera) {
        if (!finite(world.camera->position) || !std::isfinite(world.camera->zoom) || world.camera->zoom < room::minRoomCameraZoom ||
            world.camera->zoom > room::maxRoomCameraZoom) {
            return std::unexpected(worldInvalid("camera", {}, "out of range"));
        }
    }
    if (auto status = reference(world.cameraTarget, Domain::Actor, true, "camera", "target"); !status) return status;
    if (world.cursor && *world.cursor >= game_.cursors.size()) return std::unexpected(worldInvalid("cursor", "cursor", "unknown cursor"));
    if (auto status = reference(world.cursorItem, Domain::Item, true, "cursor", "item"); !status) return status;
    if (world.cursor && !world.cursorItem.isNull()) return std::unexpected(worldInvalid("cursor", {}, "both a cursor and an item"));
    if (!world.cursorItem.isNull() && world.cursorItem.state != Reference::State::Live) {
        return std::unexpected(worldInvalid("cursor", "item", "must refer to a live item"));
    }
    const RoomFadeRecord& fade = world.roomFade;
    const auto unit = [](float v) { return std::isfinite(v) && v >= 0.0f && v <= 1.0f; };
    if (!unit(fade.amount) || !unit(fade.target) || !std::isfinite(fade.rate) || fade.rate < 0.0) {
        return std::unexpected(worldInvalid("room fade", {}, "out of range"));
    }
    if (auto status = reference(fade.token, Domain::Token, true, "room fade", "token"); !status) return status;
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
    if (!lifecycle.startOutcome.isNull() && !lifecycle.started) {
        return std::unexpected(worldInvalid("lifecycle", "startOutcome", "the game has not started"));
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
    for (const Domain domain : {Domain::Actor, Domain::Object, Domain::Item, Domain::Interface, Domain::Sound, Domain::Room,
                                Domain::PauseKey, Domain::Owner}) {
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
    if (room_) {
        const auto actors = room_->actors();
        for (std::size_t i = 0; i < actors.size(); ++i) {
            if (auto status = bind(Domain::Actor, i, actors[i].handle().id); !status) return status;
        }
        for (room::RoomObject& object : room_->objects()) objects.push_back(&object);
    }
    for (std::size_t i = 0; i < interfaces_.size(); ++i) {
        if (auto status = bind(Domain::Interface, i, interfaces_[i]->handle().id); !status) return status;
        for (room::RoomObject& object : interfaces_[i]->objects()) objects.push_back(&object);
    }
    for (std::size_t i = 0; i < objects.size(); ++i) {
        if (auto status = bind(Domain::Object, i, objects[i]->handle().id); !status) return status;
    }
    const auto items = inventory_.items();
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (auto status = bind(Domain::Item, i, items[i].handle.id); !status) return status;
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
        auto actors = room_->actors();
        for (std::size_t i = 0; i < actors.size(); ++i) {
            if (auto status = actors[i].restoreState(world.room->actors[i].state); !status) return status;
        }
        auto roomObjects = room_->objects();
        for (std::size_t i = 0; i < roomObjects.size(); ++i) {
            if (auto status = restoreObject(roomObjects[i], world.room->objects[i]); !status) return status;
        }
    }
    for (std::size_t i = 0; i < world.interfaces.size(); ++i) {
        const InterfaceRecord& record = world.interfaces[i];
        InterfaceScene& scene = *interfaces_[i];
        script::CompletionRef fadeToken;
        if (!record.fadeToken.isNull()) {
            auto token = restore.token(record.fadeToken);
            if (!token) return std::unexpected(token.error());
            fadeToken = std::move(*token);
        }
        if (auto status = scene.restoreState({record.position, record.visible, record.modal, record.layer, record.pauseable,
                                              record.opacity, record.fadeTarget, record.fadeRate, std::move(fadeToken)});
            !status) {
            return status;
        }
        auto sceneObjects = scene.objects();
        for (std::size_t o = 0; o < sceneObjects.size(); ++o) {
            if (auto status = restoreObject(sceneObjects[o], record.objects[o]); !status) return status;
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

    // 6. Rooms, presentation and lifecycle.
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
    if (Camera2D* camera = context.camera(); camera != nullptr && world.camera) {
        camera->setZoom(world.camera->zoom);
        camera->setPosition(world.camera->position);
    }
    context.cameraTarget_ = *cameraTarget;
    context.cursor_.reset();
    if (world.cursor) context.cursor_ = *world.cursor;
    context.cursorItem_ = *cursorItem;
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
    for (auto [reference, target] : {std::pair{&snapshot.lifecycle.startOutcome, &startOutcome_}, std::pair{&snapshot.lifecycle.ready, &ready_}}) {
        *target = {};
        if (reference->isNull()) continue;
        auto token = restore.token(*reference);
        if (!token) return std::unexpected(token.error());
        *target = std::move(*token);
    }

    // 7. The coroutines go back into the scheduler (nothing runs), then the derived state.
    if (auto status = restore.commit(host_.scheduler()); !status) return status;
    context.gamePaused_ = false; // Transient: a restored session starts unpaused.
    context.refreshExternals();
    updateNativeCursor();
    // The pointer's entity now is not a change (no mouse_over_changed for the restore itself).
    lastMouseOver_ = context.mouseOver().asReference();
    return {};
}

} // namespace schuimm::adventure

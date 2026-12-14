#pragma once

// A detached, typed, in-memory snapshot of a game session (Snapshots.md). Plain values only: no
// runtime pointers, handles, callbacks or caches, so a snapshot outlives the session it was
// taken from, is never changed by later gameplay or by restoring it, and can be restored any
// number of times. Part III encodes these records field by field.
//
// This header grows stage by stage: the compatibility record (Stage A), the script state
// (Stage B, Script/Runtime/ScriptSnapshot.h) and the world (Stage C).

#include "Adventure/GameManifest.h"
#include "Adventure/PropertyOperations.h"
#include "Audio/Mixer.h"
#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"
#include "Core/Common/Sha256.h"
#include "Room/ActorInstance.h"
#include "Room/RoomInstance.h"
#include "Script/Runtime/ScriptSnapshot.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace schuimm::script { class NativeRegistry; }

namespace schuimm::adventure {

// The logical layout of SessionSnapshot. Raised whenever a record's meaning changes; a snapshot
// of another schema version is incompatible (no migration).
// 2: Milestone 4.9 Part I (scenery layers, depth, appearance); 3: Part II (light maps, perspective
// participation of objects and layers, forced walks); 4: Part III (camera operations); 5:
// Milestone 4.10 Part I (animation positions in flicks of timeline frames, no animation clocks);
// 6: Part II (animation playback channels, operations per channel); 7, 8, 9: Part III (playback
// speed; pending start events; the channel of a line's talking animation); 10: animated items;
// 11: animated cursors; 12: Part IV (the manual X/Y scale in every appearance); 13: animated
// properties (move_to); 14: every animated property, interface fades as opacity operations.
inline constexpr std::uint32_t snapshotSchemaVersion = 14;
// The engine's semantic compatibility version: raised by hand when the engine starts to
// interpret the same content or state differently (Snapshots.md, "Compatibility").
// 2: eased progress and colour channels computed bit-identically on every build (std::fma,
// integer channels), so a saved tint in the middle of a tint_to() can differ by one step.
inline constexpr std::uint32_t engineCompatibilityVersion = 2;

// What a snapshot was made for. Every component must match for a restore.
struct SnapshotCompatibility {
    std::string gameId;
    std::uint32_t schemaVersion = snapshotSchemaVersion;
    std::uint32_t engineVersion = engineCompatibilityVersion;
    Sha256Digest nativeApi{}; // NativeRegistry::describeApi()
    Sha256Digest program{};
    Sha256Digest resources{};
    Sha256Digest media{};

    friend bool operator==(const SnapshotCompatibility&, const SnapshotCompatibility&) = default;
};

// The compatibility of the content a session runs now.
[[nodiscard]] SnapshotCompatibility currentCompatibility(const ContentFingerprints& content,
                                                         const script::NativeRegistry& natives);

// Incompatible, naming every component that differs ("snapshot incompatible: compatibility:
// program, media: ..."), when `snapshot` was made for other content than `current`.
[[nodiscard]] Status checkCompatibility(const SnapshotCompatibility& current, const SnapshotCompatibility& snapshot);

// --- world (Stage C) ---------------------------------------------------------------------------------
//
// Entities are records in fixed orders, and a live reference's id is the record's index in its
// domain (Snapshots.md, "World state"):
//   actor      WorldSnapshot::room->actors (the room's placements, in resource order);
//   object     the room's objects (resource order), then each interface's objects, interface by
//              interface in WorldSnapshot::interfaces order;
//   layer      the room's layers (resource order), then each interface's layers, interface by
//              interface in WorldSnapshot::interfaces order;
//   interface  WorldSnapshot::interfaces (load order);
//   item       WorldSnapshot::items (the game's items, in declaration order);
//   room       WorldSnapshot::rooms (the game's rooms, in declaration order);
//   pause key  WorldSnapshot::pauseKeys;  owner  WorldSnapshot::owners;
//   movement request  the actors' last requests, in actor order (ActorRecord::movementRequest).
// Entities are restored by authored id, so references to them are remapped to the new handles.

using SnapshotReference = script::snapshot::Reference;

struct ActorRecord {
    std::string id; // The placement's id in the room.
    room::ActorInstance::State state; // state.movement.request is 0: see movementRequest.
    // The actor's last walk request (null while it never walked), remapped to a fresh id.
    SnapshotReference movementRequest = SnapshotReference::null(script::snapshot::Domain::MovementRequest);
    SnapshotReference behaviour = SnapshotReference::null(script::snapshot::Domain::Behaviour);
};

struct ObjectRecord {
    std::string id;
    room::RoomObject::State state;
    SnapshotReference image = SnapshotReference::null(script::snapshot::Domain::Image); // set_image(); null: none.
    Vec2 imageSize;
    SnapshotReference behaviour = SnapshotReference::null(script::snapshot::Domain::Behaviour);
};

// A scenery layer: its mutable state (its definition comes from the resource).
struct LayerRecord {
    std::string id;
    room::SceneryLayer::State state;
};

struct RoomRecord {
    std::string id; // The session room (WorldSnapshot::rooms).
    bool pauseable = true;
    std::string lightMap; // The selected light map ("" none), resolved against the room resource.
    SnapshotReference behaviour = SnapshotReference::null(script::snapshot::Domain::Behaviour);
    std::vector<ActorRecord> actors;
    std::vector<LayerRecord> layers;
    std::vector<ObjectRecord> objects;
};

struct InterfaceRecord {
    std::string id;
    Vec2 position;
    bool visible = true;
    bool modal = false;
    std::int64_t order = 0;
    bool pauseable = true;
    float opacity = 1.0f; // The group opacity; its fades are property operations.
    SnapshotReference behaviour = SnapshotReference::null(script::snapshot::Domain::Behaviour);
    std::vector<LayerRecord> layers;
    std::vector<ObjectRecord> objects;
};

struct ItemRecord {
    std::string id;
    std::string name;
    bool visible = true;
    bool interactive = true;
    bool pauseable = true;
    Vec2 position;
    SnapshotReference scene = SnapshotReference::null(script::snapshot::Domain::Interface);
    SnapshotReference behaviour = SnapshotReference::null(script::snapshot::Domain::Behaviour);
    room::Appearance appearance{}; // Opacity and tint only.
    // An animated item's playback channels (exactly for the items whose resource is animated).
    std::optional<room::ArtworkAnimation::State> animation;
};

// What a pause key belongs to: the room (its room-wide key) or an entity (its handle).
struct PauseKeyRecord {
    enum class Kind : std::uint8_t { Room, Entity };
    Kind kind = Kind::Room;
    SnapshotReference entity; // Kind::Entity: a live actor, object, interface or item.
};

// Whose an execution owner is.
struct OwnerRecord {
    enum class Kind : std::uint8_t { Session, Room, Actor, Interface };
    Kind kind = Kind::Session;
    std::uint32_t index = 0; // Actor and Interface: the record's index.
};

struct SpeechAnchorRecord {
    Vec2 position;
    std::uint8_t space = 0; // AdventureContext::SpeechSpace.
};

// set_speech_*() of one entity that still exists.
struct SpeechOverrideRecord {
    SnapshotReference entity; // A live actor, object, item or interface.
    std::optional<std::string> font;
    std::optional<std::uint32_t> color;
    std::optional<std::uint32_t> outlineColor;
    std::optional<int> outlineWidth;
    std::uint8_t offsetMode = 0; // AdventureContext::SpeechOverride::Offset.
    Vec2 offset;
    std::optional<SpeechAnchorRecord> anchor;
};

struct RoomFadeRecord {
    float amount = 0.0f;
    float target = 0.0f;
    double rate = 0.0;
    std::uint32_t color = 0x000000FFu;
    SnapshotReference token = SnapshotReference::null(script::snapshot::Domain::Token);
};

// The camera: its effective position, the position asked for (the bounds may keep it from it:
// a later zoom-out brings it closer), and the zoom.
struct CameraRecord {
    Vec2 position;
    Vec2 requested;
    float zoom = 1.0f;
};

// move_camera_to() in progress: it continues from the same start, along the same easing.
struct CameraMoveRecord {
    Vec2 start;
    Vec2 destination;
    double duration = 0.0;
    double elapsed = 0.0;
    std::uint8_t easing = 0; // schuimm::Easing.
    SnapshotReference token = SnapshotReference::null(script::snapshot::Domain::Token);
};

// zoom_camera_to() in progress.
struct CameraZoomRecord {
    float start = 1.0f;
    float destination = 1.0f;
    double duration = 0.0;
    double elapsed = 0.0;
    std::uint8_t easing = 0;
    SnapshotReference token = SnapshotReference::null(script::snapshot::Domain::Token);
};

// How the active room's camera follows (AdventureContext::CameraDirection), and its operations.
struct CameraDirectionRecord {
    float smoothing = 4.0f;
    Vec2 deadZone;
    std::optional<CameraMoveRecord> move;
    std::optional<CameraZoomRecord> zoom;
};

struct WorldSnapshot {
    std::vector<std::string> rooms; // The session's rooms by authored id.
    std::optional<RoomRecord> room; // The active room.
    SnapshotReference currentRoom = SnapshotReference::null(script::snapshot::Domain::Room);
    SnapshotReference previousRoom = SnapshotReference::null(script::snapshot::Domain::Room);
    SnapshotReference entryObject = SnapshotReference::null(script::snapshot::Domain::Object);
    std::vector<InterfaceRecord> interfaces; // Loaded, in load order.
    std::vector<ItemRecord> items;
    std::vector<SnapshotReference> inventory; // Possessed items, in possession order.
    bool inventoryChanged = false;            // inventory_changed() is still due.
    std::optional<CameraRecord> camera;       // Bounds and viewport are not state.
    SnapshotReference cameraTarget = SnapshotReference::null(script::snapshot::Domain::Actor);
    CameraDirectionRecord cameraDirection;
    std::optional<std::uint32_t> cursor;      // Index into the game's cursors.
    // The selected animated cursor's playback (exactly when `cursor` names an animated cursor).
    std::optional<animation::AnimationPlayer::State> cursorPlayback;
    SnapshotReference cursorItem = SnapshotReference::null(script::snapshot::Domain::Item);
    bool cursorVisible = true;
    RoomFadeRecord roomFade;
    std::vector<SpeechOverrideRecord> speechOverrides;
    std::optional<SpeechAnchorRecord> narrationAnchor;
    std::vector<PauseKeyRecord> pauseKeys;
    std::vector<OwnerRecord> owners;
    // Stale identities per domain (Snapshots.md, "Identities").
    std::array<std::uint32_t, script::snapshot::domainCount> stale{};
};

// --- operations in progress (Stage D) ---------------------------------------------------------------

using script::snapshot::ValueRecord;

// walk_to() and walk_to_entity() (an approach: `target` set), and the approach of an interaction.
struct WalkRecord {
    SnapshotReference actor = SnapshotReference::null(script::snapshot::Domain::Actor);
    SnapshotReference request = SnapshotReference::null(script::snapshot::Domain::MovementRequest);
    SnapshotReference token = SnapshotReference::null(script::snapshot::Domain::Token);
    std::optional<ValueRecord> target; // The entity approached.
    bool playerInteraction = false;    // The approach of an interact().
};

// interact(): approaching, arrived (waiting for its dispatch at the next update), or its event
// handler running.
struct InteractionRecord {
    SnapshotReference actor = SnapshotReference::null(script::snapshot::Domain::Actor);
    ValueRecord target;
    std::string event;
    std::vector<ValueRecord> arguments; // Converted to the handler's parameter types.
    bool roomTarget = true;
    SnapshotReference completion = SnapshotReference::null(script::snapshot::Domain::Token);
    SnapshotReference approach = SnapshotReference::null(script::snapshot::Domain::Token);
    std::optional<Vec2> arrivalPosition;          // The pose the actor approached.
    std::optional<std::uint8_t> arrivalDirection; // room::Facing.
    SnapshotReference arrivalRequest = SnapshotReference::null(script::snapshot::Domain::MovementRequest);
    Vec2 arrivalActorPosition;
    SnapshotReference handler = SnapshotReference::null(script::snapshot::Domain::Coroutine); // Once dispatched.
};

// play_animation()'s operation of an actor, object or layer playback.
struct PlaybackRecord {
    SnapshotReference entity; // An actor, object (room or interface), layer or item.
    bool persistent = false;  // An interface object's or an item's: it outlives the room.
    std::string channel;      // The entity's animation channel ("base" or a declared one).
    std::uint64_t generation = 0; // That channel's playback generation.
    SnapshotReference token = SnapshotReference::null(script::snapshot::Domain::Token);
};

// An animated property in progress (PropertyOperations.h): it goes on from its saved progress
// along the same curve.
struct PropertyOperationRecord {
    SnapshotReference target;     // A live actor, object, layer, item or interface.
    bool persistent = false;      // An interface's, its children's or an item's: it outlives the room.
    std::uint8_t property = 0;    // AnimatedProperty.
    PropertyChange change;        // The property's kind of endpoints.
    double duration = 0.0;        // Positive, at most maxOperationSeconds.
    double elapsed = 0.0;         // Below the duration.
    std::uint8_t easing = 0;      // Easing.
    SnapshotReference token = SnapshotReference::null(script::snapshot::Domain::Token);
    bool hideOnCompletion = false; // An interface's fade_out().
};

// A line being said (say()). Its look and timing were fixed when it started.
struct SpeechLineRecord {
    std::uint64_t id = 0;
    ValueRecord speaker; // None for a line without a speaker.
    std::string text;
    double remaining = 0.0;
    bool timed = true;
    SnapshotReference token = SnapshotReference::null(script::snapshot::Domain::Token);
    std::string font;
    std::uint32_t color = 0xFFFFFFFFu;
    std::uint32_t outlineColor = 0x000000FFu;
    int outlineWidth = 0;
    bool showText = true;
    SnapshotReference voice = SnapshotReference::null(script::snapshot::Domain::Sound);
    script::snapshot::PauseRecord pause;
    // The talking animation the line owns: on base the actor's animation selection, on another
    // channel (an index of the actor's channels) the generation of that channel's playback.
    std::optional<std::uint64_t> talking;
    std::uint64_t talkingChannel = 0;
};

// get_save_error() of a live coroutine (SaveFiles.md, "Errors"): the reason its last save,
// load or other save operation failed.
struct SaveErrorRecord {
    SnapshotReference coroutine = SnapshotReference::null(script::snapshot::Domain::Coroutine);
    std::string message;
};

struct OperationsSnapshot {
    std::vector<WalkRecord> walks;
    std::vector<InteractionRecord> interactions;
    std::vector<PlaybackRecord> playbacks;
    std::vector<PropertyOperationRecord> propertyOperations;
    std::vector<SpeechLineRecord> speech;
    std::uint64_t nextSpeechLine = 1;
    // Outcomes recorded during the last script update, delivered at the next update, in order.
    std::vector<SnapshotReference> recorded;
    std::vector<SaveErrorRecord> saveErrors; // At most one per coroutine.
};

// A playback of a recording (live sound ids are their order here, which is the order they were
// started in). `position` is where it is in the recording, in seconds, within the loop for a
// looping one.
struct SoundRecord {
    std::string recording; // The audio id.
    SnapshotReference owner = SnapshotReference::null(script::snapshot::Domain::Owner); // Null: music.
    AudioBus bus = AudioBus::Effects;
    bool loop = false;
    bool stream = false;
    bool paused = false; // pause_sound()
    bool ended = false;  // Stopped or played out; its waits are told at the next update.
    float volume = 1.0f;
    float pan = 0.0f;
    double position = 0.0;
    std::optional<script::snapshot::PauseRecord> pause; // None: never frozen (music).
    SnapshotReference token = SnapshotReference::null(script::snapshot::Domain::Token); // Waited on.
};

struct MusicVoiceRecord {
    bool active = false;
    std::string track;
    SnapshotReference sound = SnapshotReference::null(script::snapshot::Domain::Sound);
    float gain = 0.0f;
    float target = 0.0f;
    double rate = 0.0; // Gain per second towards the target.
};

struct MusicRecord {
    std::string track; // The logical track; "" without one.
    bool paused = false;
    std::array<MusicVoiceRecord, 2> voices;
};

struct AudioSnapshot {
    std::vector<SoundRecord> sounds;
    MusicRecord music;
};

// The session's lifecycle: whether the game has started and the tokens of the lifecycle
// handlers still being watched (start_game, the entered room's ready).
struct LifecycleSnapshot {
    bool started = false;
    SnapshotReference startOutcome = SnapshotReference::null(script::snapshot::Domain::Token);
    SnapshotReference ready = SnapshotReference::null(script::snapshot::Domain::Token);
};

struct SessionSnapshot {
    SnapshotCompatibility compatibility;
    script::snapshot::ScriptSnapshot script;
    WorldSnapshot world;
    OperationsSnapshot operations;
    AudioSnapshot audio;
    LifecycleSnapshot lifecycle;
    std::int64_t playtimeNanoseconds = 0; // The game time played (not while paused).
};

} // namespace schuimm::adventure

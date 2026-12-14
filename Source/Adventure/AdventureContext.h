#pragma once

#include "Core/Logging/Logger.h"

// The adventure runtime context: what the adventure natives (adventureInterface()) act on. It
// connects them to the active room instance, the camera and the script host, and owns the
// completion tokens of the gameplay operations scripts wait for. It is headless (no graphics
// device: Camera2D is plain state) and has no loop of its own.
//
//   * At most one active room (setActiveRoom). Natives look entities up in it by their handle;
//     there is no registry of actors or objects beyond the room's own. Destroying the active room
//     detaches it automatically (its pending operations are cancelled "destroyed"); detaching
//     explicitly first is still the clearer order.
//   * bind(registry) registers the implementations. They capture this context: it must outlive
//     every program and coroutine that calls them (destroy or stopAll() the ScriptHost first).
//   * Operations: walk_to suspends its caller on a token for its movement request;
//     play_animation returns a token for its playback. Three separate steps:
//       record   the context listens to the active room's events (RoomEvents.h) and records
//                each request's or playback's outcome on its token the moment it ends, also
//                when another one starts right after;
//       deliver  publish(), once per frame after the room update, notifies the waiters;
//       execute  the resumed coroutines run in the ScriptHost update that follows:
//
//         game onUpdate:  input -> room.update(dt) -> adventure.publish()
//         Application:    ScriptHost::update(dt)
//
//     So a coroutine never resumes from inside movement or animation code. An operation a
//     script changes (stop_walking, a new walk_to, set_position, stop_animation) is recorded at
//     once (a following wait() sees it); waiters already suspended hear of it at publish().
//
// Outcomes, as the room reports them for each request and playback (Adventure.md has the full
// interplay):
//   walk:      completed when the request arrived; cancelled "stopped" (stop_walking,
//              set_position, an explicit animation or direction change), "replaced" (another
//              request took over) or "destroyed" (the room went away). A coroutine cancelled
//              while waiting in walk_to stops its own walk, never a newer one.
//   playback:  completed when it finished; cancelled "replaced" when it ended unfinished
//              (another playback, stop_animation, a walk's automatic clip changes) or
//              "destroyed". Waiting for a looping playback is a script error. Cancelling a
//              waiter never stops the animation (others may watch it).

#include "Adventure/AdventureInput.h"
#include "Adventure/PropertyOperations.h"
#include "Core/Common/Easing.h"
#include "Core/Common/Error.h"
#include "Core/Image/Image.h"
#include "Core/Text/TextBlock.h"
#include "Graphics/Common/Camera2D.h"
#include "Graphics/Interface/Renderer2D.h"
#include "Room/RoomInstance.h"
#include "Room/SpeechStyle.h"
#include "Script/Runtime/Completion.h"
#include "Script/Runtime/NativeRegistry.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace schuimm { class TextureCache; }

namespace schuimm::adventure {

struct GameResource;
enum class TransitionEffect : std::uint8_t; // GameResource.h
class GameFonts;
class GameAudio;
class MusicPlayer;
class Inventory;
class InterfaceScene;
class SaveRepository;
struct ItemInstance;

// Scripted camera operations (CameraNatives.cpp): the zoom and the requested position at this
// elapsed time of an operation; exactly the destination once the time is up. Shared by the
// update and snapshot validation.
[[nodiscard]] float cameraZoomAt(float start, float destination, double elapsed, double duration, Easing easing) noexcept;
[[nodiscard]] Vec2 cameraPositionAt(Vec2 start, Vec2 destination, double elapsed, double duration, Easing easing) noexcept;
// A script's zoom (set_camera_zoom, zoom_camera_to): finite, positive and at most 1e30, clamped
// to the camera's limits while still a double, then a float.
[[nodiscard]] Result<float> scriptCameraZoom(double value, const Camera2D& camera);

// The script enum adventure.Direction and the engine's Facing, mapped by an explicit table (not
// by ordinal).
[[nodiscard]] room::Facing facingFromDirection(std::uint32_t directionOrdinal) noexcept;
[[nodiscard]] std::uint32_t directionFromFacing(room::Facing facing) noexcept;

class AdventureContext final : private room::RoomEventListener, private script::PauseResolver {
public:
    AdventureContext() = default;
    ~AdventureContext(); // Detaches from the active room and cancels pending operations.
    AdventureContext(const AdventureContext&) = delete;
    AdventureContext& operator=(const AdventureContext&) = delete;

    // Binds every function of adventureInterface() to this context. Fails if the registry already
    // has one of the names (e.g. bound twice). A game binds through AdventureNatives instead, which
    // keeps the context alive and ties it to the game session.
    [[nodiscard]] Status bind(script::NativeRegistry& registry);
    // Registers the resolvers of the authored identifiers (external symbols of type actor,
    // object, item and interface). They resolve to null references while `inSession` is false.
    [[nodiscard]] Status bindExternals(script::NativeRegistry& registry, std::function<bool()> inSession);
    // The implementations bind() registers (they refer to this context).
    [[nodiscard]] std::unordered_map<std::string, script::NativeImplementation> implementations();

    // The room the natives act on (nullptr: none; lookups give null references and other
    // natives fail). Changing it cancels every pending operation of the previous room
    // ("destroyed") and listens to the new room's events.
    void setActiveRoom(room::RoomInstance* room);
    [[nodiscard]] room::RoomInstance* activeRoom() const noexcept { return room_; }
    // The camera of the camera natives (nullptr: they fail). Must outlive its use here.
    void setCamera(Camera2D* camera) noexcept { camera_ = camera; }
    [[nodiscard]] Camera2D* camera() const noexcept { return camera_; }
    [[nodiscard]] AdventureInput& input() noexcept { return input_; }
    [[nodiscard]] const AdventureInput& input() const noexcept { return input_; }
    [[nodiscard]] Vec2 screenToRoom(Vec2 position) const noexcept;
    [[nodiscard]] Vec2 roomToScreen(Vec2 position) const noexcept;
    // The camera as the room sees it (drawing, picking, speech); identity without a camera.
    [[nodiscard]] room::SceneView sceneView() const noexcept;
    [[nodiscard]] script::Value entityAtScreen(Vec2 position) const;
    [[nodiscard]] script::Value mouseOver() const;

    // Refreshes moving-target paths before the room advances movement.
    void prepareApproaches();
    // Checks arrival against the updated scene and delivers the outcomes recorded since the last publish to their waiters (see above).
    // Playback records nobody can observe any more are dropped, so there is no growing history.
    void publish();
    // Operations that have not ended, and ended ones not delivered yet (tests, diagnostics).
    [[nodiscard]] std::size_t pendingWalks() const noexcept { return walks_.size(); }
    [[nodiscard]] std::size_t pendingPlaybacks() const noexcept { return playbacks_.size(); }
    [[nodiscard]] std::size_t undelivered() const noexcept { return recorded_.size(); }

    // Game pausing (Adventure.md, "Game pausing"). The context is the scheduler's PauseResolver
    // for its session (AdventureRuntime attaches it): pause keys are entity handles (actors, room
    // objects, interfaces and their objects, items) and the active room's pauseKey(). An unknown
    // key resolves as pauseable. frozen(key): the game is paused and the key is pauseable.
    [[nodiscard]] bool isGamePaused() const noexcept override { return gamePaused_; }
    void setGamePaused(bool paused) noexcept { gamePaused_ = paused; }
    [[nodiscard]] bool isPauseable(script::PauseKey key) const override;
    [[nodiscard]] bool frozen(script::PauseKey key) const { return gamePaused_ && keyPauseable(key); }
    // A context's override wins over its key (like the scheduler's coroutines).
    [[nodiscard]] bool frozen(const script::PauseContext& context) const
    {
        return gamePaused_ && (context.override ? *context.override : keyPauseable(context.key));
    }
    // The key of room-wide progress (camera follow, room fade, transitions): the active room's,
    // or the global one without a room.
    [[nodiscard]] script::PauseKey roomPauseKey() const noexcept;
    [[nodiscard]] const script::PauseResolver& pauseResolver() const noexcept { return *this; }

    // capture_thumbnail() (Adventure.md, "Thumbnails"): requests wait, in order, for the next
    // rendered frame. The host renders the game once without the cursor into a virtual-size
    // target and hands the pixels to completeCaptures(); publish() delivers the images.
    [[nodiscard]] std::size_t pendingCaptures() const noexcept { return captures_.size(); }
    // Resolves every pending request with `frame` (resized to each request's size), or fails them
    // with its error.
    void completeCaptures(const Result<Image>& frame);

    // save_game() and load_game() (SaveFiles.md, "Saving and loading during play"): at most one
    // of each is waiting; GameSession carries them out between script updates. They belong to
    // the session: cancelling the caller does not withdraw them.
    struct SaveRequest {
        std::string id;
        std::string name;
        std::shared_ptr<const Image> thumbnail; // Given by the script; null: the frame at the boundary.
        script::CompletionRef token;
        script::CoroutineHandle requester;
    };
    struct LoadRequest {
        std::string id;
        script::CompletionRef token;
        script::CoroutineHandle requester;
    };
    [[nodiscard]] const std::optional<SaveRequest>& saveRequest() const noexcept { return saveRequest_; }
    [[nodiscard]] const std::optional<LoadRequest>& loadRequest() const noexcept { return loadRequest_; }
    // Ends the waiting request: its caller hears `succeeded` at the next publish(), and its save
    // error is cleared or becomes the failure (if the caller still runs).
    void completeSave(bool succeeded, std::optional<Error> failure);
    void completeLoad(std::optional<Error> failure); // Only failures: a load that works replaces the session.

    // The save directory of the session (GameSession), or why there is none.
    void setSaves(SaveRepository* saves, std::optional<Error> unavailable) noexcept
    {
        saves_ = saves;
        savesUnavailable_ = std::move(unavailable);
    }

    // get_save_error() (SaveFiles.md, "Errors"): per coroutine, the designer-facing reason its
    // last save operation failed; a successful one clears it. Only live coroutines keep one.
    struct SaveError {
        script::CoroutineHandle coroutine;
        std::string message;
    };
    [[nodiscard]] const std::vector<SaveError>& saveErrors() const noexcept { return saveErrors_; }
    [[nodiscard]] std::string_view saveError(script::CoroutineHandle coroutine) const noexcept;
    // Sets (non-empty) or clears the coroutine's error; nothing for a coroutine that has ended.
    void setSaveError(script::CoroutineHandle coroutine, std::string message);
    // The size capture_thumbnail() fits its image in: the game's "thumbnail" setting.
    [[nodiscard]] Extent2D thumbnailBounds() const noexcept;

    // quit_game() and restart_game() (Adventure.md, "Quitting and restarting"): a request the
    // host carries out between script updates. Quitting wins over restarting.
    enum class SessionRequest : std::uint8_t { None, Restart, Quit };
    [[nodiscard]] SessionRequest sessionRequest() const noexcept { return sessionRequest_; }

    // The player's speech preferences, kept by a restart (AdventureRuntime::Preferences).
    struct SpeechPreferences {
        double speed = 20.0;
        bool autoAdvance = true;
        bool text = true;
        bool voice = true;
    };
    [[nodiscard]] SpeechPreferences speechPreferences() const noexcept
    {
        return {speechSpeed_, speechAutoAdvance_, speechTextEnabled_, speechVoiceEnabled_};
    }
    void setSpeechPreferences(const SpeechPreferences& preferences) noexcept
    {
        speechSpeed_ = preferences.speed;
        speechAutoAdvance_ = preferences.autoAdvance;
        speechTextEnabled_ = preferences.text;
        speechVoiceEnabled_ = preferences.voice;
    }

    // An entity reference resolved against the room or session. Exactly one pointer is set.
    // --- Speech (Speech.cpp, Speech.md) ---------------------------------------------------------
    enum class SpeechSpace : std::uint8_t { Room, Screen };
    // A line on screen now, as it is drawn (tests, diagnostics).
    struct SpeechView {
        script::ObjectRef speaker; // Null for a line without a speaker.
        std::string text;
        RectF bounds;              // Virtual-screen rectangle, outline included.
    };
    [[nodiscard]] std::vector<SpeechView> speechViews();
    // Draws every line in screen space (the renderer's view is left as it was).
    void drawSpeech(Renderer2D& renderer, GameFonts& fonts);
    // Advances the lines' timers (AdventureRuntime::update, before publish()).
    void updateSpeech(double deltaSeconds);
    [[nodiscard]] std::size_t speechLineCount() const noexcept { return speech_.size(); }

    struct Entity {
        room::ActorInstance* actor = nullptr;
        room::RoomObject* object = nullptr;
        ItemInstance* item = nullptr;
        InterfaceScene* scene = nullptr; // The interface of an interface object or layer.
        room::SceneryLayer* layer = nullptr;
    };
    // Null, expired (not in the active room) or no active room: an error message naming the
    // reference. A layer reference resolves only for operations that apply to scenery layers
    // (`layers` true); others fail with a message saying layers do not support them.
    [[nodiscard]] Result<Entity> resolve(const script::Value& reference, bool layers = false) const;

    // The game's rooms in this session (AdventureRuntime::create): authored identities, valid
    // whether or not a room is entered. Each session gives its rooms fresh handles, so a room
    // reference never resolves in another session.
    struct SessionRoom {
        std::string id;
        AssetPath path;
        script::ObjectRef handle;
    };
    [[nodiscard]] const SessionRoom* findRoom(script::ObjectRef handle) const noexcept;
    [[nodiscard]] const SessionRoom* findRoom(std::string_view id) const noexcept;
    [[nodiscard]] const SessionRoom* findRoomByPath(const AssetPath& path) const noexcept;
    [[nodiscard]] script::ObjectRef currentRoom() const noexcept { return currentRoom_; }
    [[nodiscard]] script::ObjectRef previousRoom() const noexcept { return previousRoom_; }
    [[nodiscard]] script::ObjectRef entryObject() const noexcept { return entryObject_; }
    // The item selected as the cursor (set_cursor(item)), or none.
    [[nodiscard]] script::ObjectRef cursorItem() const noexcept { return cursorItem_; }
    // Animated cursors (Adventure.md, "Animated cursors"): the selected cursor's playback,
    // advanced once per update whether the game is paused or not, never by drawing; null unless
    // the selected cursor is an animated named cursor.
    void advanceCursor(std::uint64_t flicks) noexcept;
    [[nodiscard]] const animation::AnimationPlayer* cursorPlayback() const noexcept;

    // The room fade (Adventure.md, "Room fades"): one state, shared by fade_in()/fade_out() and
    // automatic transitions. amount 0 shows the room, 1 covers it with the colour.
    struct RoomFade {
        float amount = 0.0f;
        float target = 0.0f;
        double rate = 0.0;                 // Amount per second towards the target.
        std::uint32_t color = 0x000000FFu; // RGBA.
        script::CompletionRef token;       // The waiting fade_in()/fade_out(), if any.
        bool transitionOwned = false;      // The transition coordinator controls it.
    };
    [[nodiscard]] const RoomFade& roomFade() const noexcept { return roomFade_; }
    // The coordinator takes the fade over (cancelling an independent fade, keeping its progress)
    // and moves it to `target` over `seconds`; releaseRoomFade gives it back.
    void takeRoomFade(float target, double seconds, std::uint32_t color);
    void releaseRoomFade() noexcept { roomFade_.transitionOwned = false; }
    // Advances the fade (AdventureRuntime::update, before publish()).
    void updateRoomFade(double deltaSeconds);

    // Camera direction (Adventure.md, "The camera"): who the camera follows and how, and the
    // scripted movement and zoom in progress. Belongs to the active room: entering a room resets
    // it from the room's "camera", leaving it cancels both operations. The camera itself
    // (Camera2D, owned by the host) holds the position, zoom and bounds.
    static constexpr double maxCameraSeconds = 3600.0; // move_camera_to() / zoom_camera_to() durations.
    struct CameraMove {
        Vec2 start;       // The effective position when it began.
        Vec2 destination; // As asked for: the bounds may keep the camera from it.
        double duration = 0.0;
        double elapsed = 0.0;
        Easing easing = Easing::Linear;
        script::CompletionRef token; // The waiting move_camera_to().
    };
    struct CameraZoom {
        float start = 1.0f;
        float destination = 1.0f; // Already within the camera's zoom limits.
        double duration = 0.0;
        double elapsed = 0.0;
        Easing easing = Easing::Linear;
        script::CompletionRef token; // The waiting zoom_camera_to().
    };
    struct CameraDirection {
        script::ObjectRef target;      // The actor followed (set_camera_target), or none.
        float smoothing = room::defaultCameraSmoothing; // 0: immediate.
        Vec2 deadZone;                 // Half extents in virtual-screen pixels.
        std::optional<CameraMove> move;
        std::optional<CameraZoom> zoom;
    };
    [[nodiscard]] const CameraDirection& cameraDirection() const noexcept { return cameraDirection_; }
    // Advances the zoom, then the movement or else the following (AdventureRuntime::update, after
    // the room moved its actors and before publish(); not while the room is frozen).
    void updateCamera(double deltaSeconds);

    // Animated properties (PropertyOperations.h, Adventure.md "Animated properties"): the
    // operations in progress, at most one per entity and property.
    [[nodiscard]] const std::vector<PropertyOperation>& propertyOperations() const noexcept { return propertyOperations_; }
    // Advances each operation whose target is not frozen (AdventureRuntime::update, after the
    // room moved its actors and before the camera and publish()); a completed one is recorded.
    void updatePropertyOperations(double deltaSeconds);

    // What change_room() asks for besides the room (unset: the game's "transition" settings).
    struct TransitionOptions {
        std::optional<TransitionEffect> effect;
        std::optional<double> duration;
        std::optional<std::uint32_t> color;
    };

private:
    friend class AdventureRuntime;

    [[nodiscard]] Result<Entity> resolveRoomEntity(const script::Value& reference) const;
    // A live layer of the active room or of a loaded interface.
    [[nodiscard]] Result<Entity> resolveLayer(const script::Value& reference) const;
    [[nodiscard]] Result<ItemInstance*> resolveItem(const script::Value& reference) const;
    void addInventoryNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    void addTextNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    void addSpeechNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    void addAudioNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    void addRoomNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    void addFadeNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    void addCameraNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    // The room's camera settings, no target and no operations (entering a room).
    void resetCamera(const room::RoomCamera& camera);
    // Ends an operation (its waiter hears `reason`); nothing when there is none.
    void cancelCameraMove(std::string_view reason);
    void cancelCameraZoom(std::string_view reason);
    // move_camera_to() / zoom_camera_to(): a token, or null when done at once (zero duration).
    [[nodiscard]] Result<script::CompletionRef> moveCamera(Vec2 destination, double seconds, Easing easing);
    [[nodiscard]] Result<script::CompletionRef> zoomCamera(float zoom, double seconds, Easing easing);
    void abandonCameraOperation(const script::CompletionToken* identity);
    void addOperationNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    // What an operation acts on: an entity, or an interface (`entity` empty, `scene` set).
    struct OperationTarget {
        Entity entity;
        InterfaceScene* scene = nullptr; // Only for an interface itself.
    };
    [[nodiscard]] Result<OperationTarget> resolveOperationTarget(const script::Value& target) const;
    [[nodiscard]] bool operationFrozen(const OperationTarget& target) const;
    // Starts an operation of `target`'s `property` towards the destination of `change` (its start
    // is read from the target): the whole request is checked first, then the property's operation
    // in progress is replaced ("replaced"). Zero seconds applies the destination at once: null.
    // `hideOnCompletion` (an interface's opacity only): fade_out() hides the interface when done.
    [[nodiscard]] Result<script::CompletionRef> startPropertyOperation(const script::Value& target, AnimatedProperty property,
                                                                     PropertyChange change, double seconds, Easing easing,
                                                                     bool hideOnCompletion = false);
    // The property's value now, as the start of `change`; an error for a property the target lacks.
    [[nodiscard]] Status readPropertyStart(const OperationTarget& target, const script::Value& targetValue, AnimatedProperty property,
                                           PropertyChange& change) const;
    // Sets the property to the operation's value at its elapsed time, through the entity's setters.
    [[nodiscard]] Status writeProperty(const OperationTarget& target, const PropertyOperation& operation);
    // fade_in(scene, seconds) / fade_out(scene, seconds) (Adventure.md, "Interface fades"): the
    // scene's opacity operation. Fading in shows a hidden scene from 0; fading out hides it when
    // the operation completes. Null when there is nothing to wait for. `seconds` is checked.
    [[nodiscard]] Result<script::CompletionRef> fadeInterface(const script::Value& scene, bool in, double seconds);
    // Whether an operation of the target's property is in progress.
    [[nodiscard]] bool propertyAnimated(script::ObjectRef target, AnimatedProperty property) const noexcept;
    // Ends the operation of this target's property, if there is one (its waiter hears `reason`).
    void cancelPropertyOperation(script::ObjectRef target, AnimatedProperty property, std::string_view reason);
    // Removes the operations `predicate` selects, recording `reason` on each (delivered by publish()).
    void cancelPropertyOperationsWhere(const std::function<bool(const PropertyOperation&)>& predicate, std::string_view reason);
    // The waiter was cancelled: its operation stops where it is.
    void abandonPropertyOperation(const script::CompletionToken* identity);
    // A walk of the actor starts (walk_to, force_walk_to, an approach): it replaces move_to().
    void walkStarted(const room::ActorInstance& actor);
    void addPauseNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    void addCaptureNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    void addImageNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    void addSaveNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    void addAppearanceNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    void addEnvironmentNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    // A room actor, object or layer for an environmental property (EnvironmentNatives.cpp);
    // `what` names the property ("light maps") in the error for interface entities and items.
    [[nodiscard]] Result<Entity> environmentTarget(const script::Value& reference, std::string_view what) const;
    // An entity's appearance and how to change it (AppearanceNatives.cpp). `projection`: the
    // property is a parallax or zoom factor, which interface entities and items do not have.
    struct AppearanceTarget {
        room::Appearance current;
        bool text = false; // A text object: never flipped.
        std::function<Status(const room::Appearance&)> set;
    };
    [[nodiscard]] Result<AppearanceTarget> appearanceTarget(const script::Value& reference, bool projection) const;
    // isPauseable, also for the reserved global keys.
    [[nodiscard]] bool keyPauseable(script::PauseKey key) const;
    // fade_in()/fade_out() of the room: a completion token, or null when it is already done.
    [[nodiscard]] Result<script::CompletionRef> fadeRoom(float target, double seconds, std::uint32_t color);
    // The execution owner of the calling coroutine (the session's when unknown).
    [[nodiscard]] script::ExecutionOwner callerOwner(const script::NativeContext& context) const;
    // The pause context of the calling coroutine (the global pauseable one when unknown).
    [[nodiscard]] script::PauseContext callerPause(const script::NativeContext& context) const;

    struct SpeechAnchor {
        Vec2 position;
        SpeechSpace space = SpeechSpace::Screen;
    };
    // Runtime speech settings of one entity (set_speech_*), on top of its resource's style.
    struct SpeechOverride {
        std::optional<std::string> font;
        std::optional<std::uint32_t> color;
        std::optional<std::uint32_t> outlineColor;
        std::optional<int> outlineWidth;
        enum class Offset : std::uint8_t { FromResource, Explicit, Automatic } offsetMode = Offset::FromResource;
        Vec2 offset;
        std::optional<SpeechAnchor> anchor;
    };
    struct SpeechLine {
        std::uint64_t id = 0;
        script::ObjectRef speaker; // Null: a line without a speaker.
        script::Value speakerValue; // The typed reference, to find the speaker again.
        std::string text;
        double remaining = 0.0;    // Seconds left; unused while !timed.
        bool timed = true;         // False: stays until skipped (automatic advancement off).
        script::CompletionRef token;
        std::string font;          // The look, fixed when the line starts.
        std::uint32_t color = 0xFFFFFFFFu;
        std::uint32_t outlineColor = 0x000000FFu;
        int outlineWidth = 0;
        TextBlock block;           // Laid out for layoutWidth.
        float layoutWidth = -1.0f;
        bool showText = true;      // False: voice only (the text is not drawn).
        script::ObjectRef voice;   // The recorded voice's playback (null: no voice).
        // Freezes the timer and the voice: the speaker's key, or the caller's context.
        script::PauseContext pause;
        // The talking animation the line owns, on channel `talkingChannel` of its actor (Speech.md,
        // "Talking animations"). On base: the actor's animation selection when the line selected
        // it; the line still owns it if nothing has been selected since (a facing change is not
        // a selection) and the actor is not walking. On another channel: the generation of the
        // playback the line started there; it owns it while that playback goes on (turning to a
        // clip that loops differently hands it on, playbackRetargeted).
        std::optional<std::uint64_t> talking;
        std::size_t talkingChannel = 0;
    };
    // A talking animation whose line has ended, released when the frame's scripts have run
    // (settleTalking) unless a new line of the same speaker takes it over first: consecutive lines
    // do not restart the talking. Empty between frames.
    struct TalkingRelease {
        script::ObjectRef speaker;
        std::size_t channel = 0;
        std::uint64_t mark = 0; // SpeechLine::talking.
    };
    // Whether `release`'s talking animation is still the line's to hand on or release: base still
    // has its selection and the actor is not walking; another channel still plays (or pauses, or
    // holds) its playback.
    [[nodiscard]] bool stillTalking(const room::ActorInstance& actor, std::size_t channel, std::uint64_t mark) const;
    // stillTalking, and the playback is playing or paused: a line may hand it to the next line.
    [[nodiscard]] bool canHandOver(const room::ActorInstance& actor, std::size_t channel, std::uint64_t mark) const;
    [[nodiscard]] script::NativeResult say(const script::NativeContext& context, const script::Value* speaker, std::string text,
                                           std::optional<double> duration, std::optional<std::string> voice);
    // Queues the release of the talking animation the line owns (settleTalking).
    void endTalking(const SpeechLine& line);
public:
    // Releases the talking animations of the lines that ended, if they are still theirs: base
    // returns to idle, another channel stops. Called after each frame's scripts (AdventureRuntime).
    void settleTalking();
private:
    [[nodiscard]] room::SpeechStyle resourceSpeechStyle(const Entity& entity) const;
    // The effective look of an entity's speech: its override, its resource, the game.
    [[nodiscard]] std::string speechFont(script::ObjectRef speaker, const room::SpeechStyle& resource) const;
    [[nodiscard]] std::optional<Vec2> speechAnchor(const SpeechLine& line);
    [[nodiscard]] std::optional<SpeechView> placeSpeech(SpeechLine& line);
    // Ends lines: completed (skip, timer) or cancelled (replaced, speaker gone), recorded for publish().
    void endSpeech(std::size_t index, bool completed, std::string_view reason = {});
    void endSpeechWhere(const std::function<bool(const SpeechLine&)>& predicate, bool completed, std::string_view reason);
    // The caller of the line `id` was cancelled: the line goes (its token's abandon handler).
    void abandonSpeech(std::uint64_t id);
    [[nodiscard]] bool persistentEntity(script::ObjectRef handle) const;
    void resetSpeech(const GameResource* game);
    // A text object and the fonts it is laid out with (TextNatives.cpp); an error for another
    // entity or an object without a text appearance.
    struct TextTarget {
        room::RoomObject* object = nullptr;
        room::TextMetricsProvider* fonts = nullptr;
    };
    [[nodiscard]] Result<TextTarget> resolveText(const script::Value& reference) const;
    [[nodiscard]] InterfaceScene* findInterface(std::string_view id) const noexcept;
    [[nodiscard]] Result<InterfaceScene*> resolveInterface(const script::Value& reference) const;
    [[nodiscard]] Result<Entity> resolveEventTarget(const script::Value& reference, bool layers = false) const;
    void addInterfaceNatives(std::unordered_map<std::string, script::NativeImplementation>& natives);
    void setCursorGame(const GameResource* game) noexcept;
    [[nodiscard]] std::vector<InterfaceScene*> visibleInterfaces() const;
    void setInterfaces(const std::vector<std::unique_ptr<InterfaceScene>>* scenes);
    // An interface scene is being destroyed: its speech, speech settings, sounds and animation
    // waits end with it, and the items placed in it are detached.
    void forgetScene(InterfaceScene& scene, std::string_view reason);
    // The session's and the loaded interfaces' owners: what they started survives room changes.
    [[nodiscard]] bool isPersistentOwner(script::ExecutionOwner owner) const noexcept;

    // Authored identifiers (AuthoredIdentifiers.cpp): the external symbols of the game program.
    // Each type has a table of slots; a slot holds an authored id and the handle of the entity
    // that currently has it (null if none). The handles are refreshed whenever the active room or
    // the persistent entities change, so reading an identifier is one table lookup.
    [[nodiscard]] std::uint32_t externalSlot(script::ScriptType type, std::string_view id);
    [[nodiscard]] script::Value loadExternal(script::ScriptType type, std::uint32_t slot) const;
    void refreshExternals();
    [[nodiscard]] script::ObjectRef findAuthored(script::ScriptType type, std::string_view id) const;

    struct Walk {
        script::ObjectRef actor;
        room::MovementRequestId request = 0;
        script::CompletionRef token;
        std::optional<script::Value> target; // Present for a moving-target approach.
        bool playerInteraction = false;
    };
    struct ApproachTarget {
        std::optional<Vec2> position;
        std::optional<room::Facing> direction;
    };
    struct Interaction {
        script::ObjectRef actor;
        script::Value target;
        std::string event;
        std::vector<script::Value> arguments;
        bool roomTarget;
        script::ScriptScheduler* scheduler;
        script::CompletionRef completion;
        script::CompletionRef approach;
        ApproachTarget arrival;
        room::MovementRequestId arrivalRequest;
        Vec2 arrivalActorPosition;
        script::CoroutineHandle handler; // Valid once the event invocation is dispatched.
        bool dispatchQueued = false;
    };
    // PendingForActor: not yet dispatched; PendingSpatialForActor: likewise, but only with a room
    // target (approaching, or arrived and waiting for its handler); AllForActor: running too.
    enum class InteractionSelection { PendingForActor, PendingSpatialForActor, AllForActor };
    struct Playback {
        script::ObjectRef entity;
        bool actor = false;
        bool persistent = false;
        std::size_t channel = 0; // Index in the entity's AnimationChannels.
        std::uint64_t generation = 0; // That channel's playback generation.
        script::CompletionRef token;
    };

    struct EventHandler {
        const script::Module* module = nullptr;
        const script::Function* function = nullptr;
    };
    [[nodiscard]] EventHandler eventHandler(const Entity& entity, std::string_view event) const;
    [[nodiscard]] Result<std::vector<script::Value>> captureEventArguments(
        EventHandler handler, std::string_view event, const script::NativeContext& context,
        std::span<const script::Value> arguments) const;
    [[nodiscard]] Result<script::DispatchResult> dispatchEvent(const Entity& target, std::string_view event,
                                                              std::vector<script::Value> arguments,
                                                              script::CompletionRef& completion);
    script::NativeResult triggerEvent(script::NativeContext& context, const script::Value& target,
                                      std::string_view event, std::span<const script::Value> arguments);
    script::NativeResult interact(script::NativeContext& context, const script::Value& actor,
                                  const script::Value& target, std::string_view event,
                                  std::span<const script::Value> arguments);
    [[nodiscard]] bool interactionActive(script::ObjectRef actor, bool executing) const noexcept;
    void cancelInteractions(script::ObjectRef actor, InteractionSelection selection, std::string_view reason);
    void cancelInteraction(const script::CompletionToken* identity, std::string_view reason);
    void interactionArrived(const script::CompletionToken* approach, const ApproachTarget& pose,
                            const room::ActorInstance& actor);
    void queueInteractionDispatch(Interaction& interaction);
    void dispatchInteraction(const script::CompletionRef& completion);
    void publishInteractions();
    script::NativeResult walkTo(const script::Value& actor, const script::Value& destination);
    script::NativeResult forceWalkTo(const script::Value& actor, const script::Value& destination);
    script::NativeResult walkToEntity(const script::Value& actor, const script::Value& target);
    [[nodiscard]] Result<script::CompletionRef> startApproach(room::ActorInstance& actor, const script::Value& target,
                                                            const Entity& entity, bool playerInteraction = false);
    [[nodiscard]] static ApproachTarget approachTarget(const Entity& target);
    [[nodiscard]] script::CompletionRef watchWalk(room::ActorInstance& actor, room::MovementRequestId request,
                                                  std::optional<script::Value> target = std::nullopt,
                                                  bool playerInteraction = false);
    void abandonWalk(const script::CompletionToken* identity);
    void refreshApproaches(bool confirmArrivals);
    [[nodiscard]] script::CompletionRef takeApproach(std::size_t index, room::ActorInstance* actor);
    script::NativeResult playAnimation(const script::Value& entity, std::string_view name, std::string_view channel);
    // The playback channels of an entity (actor, object or layer; only base for static artwork).
    [[nodiscard]] static const room::AnimationChannels& channelsOf(const Entity& entity) noexcept;
    void cancelAll(const std::string& reason, bool includeInterfaces = false);
    void detach();

    // RoomEventListener: record outcomes as they happen.
    void movementEnded(script::ObjectRef actor, room::MovementRequestId request, room::MovementOutcome outcome) override;
    void playbackEnded(script::ObjectRef entity, bool isActor, std::size_t channel, std::uint64_t generation,
                       room::PlaybackOutcome outcome) override;
    void animationEvent(script::ObjectRef entity, bool isActor, std::size_t channel, std::uint64_t generation,
                        std::string_view event) override;
    void animationEventsDropped(script::ObjectRef entity, bool isActor, std::size_t channel, std::uint64_t count) override;
    void playbackRetargeted(script::ObjectRef entity, bool isActor, std::size_t channel, std::uint64_t previous,
                            std::uint64_t next) override;
    void roomDestroyed() override;
    // Starts the handlers of the animation events recorded in this update (publish()).
    void publishAnimationEvents();

    room::RoomInstance* room_ = nullptr;
    bool gamePaused_ = false; // Transient session control: every session starts unpaused.
    Inventory* inventory_ = nullptr;
    const std::vector<std::unique_ptr<InterfaceScene>>* interfaces_ = nullptr;
    Camera2D* camera_ = nullptr;
    AdventureInput input_;
    const GameResource* cursorGame_ = nullptr;
    std::optional<std::size_t> cursor_;
    script::ObjectRef cursorItem_{};
    animation::AnimationPlayer cursorPlayer_; // The selected animated cursor's (no clip otherwise).
    // Selects a named cursor (or none) or an item cursor. A different selection plays a newly
    // selected animated cursor from its start; selecting the selected cursor again changes nothing.
    void selectCursor(std::optional<std::size_t> cursor, script::ObjectRef item) noexcept;
    TextureCache* cursorTextureCache_ = nullptr;
    bool cursorVisible_ = true;
    std::vector<Walk> walks_;
    std::vector<Interaction> interactions_;
    std::vector<Playback> playbacks_;
    std::vector<PropertyOperation> propertyOperations_;
    std::vector<script::CompletionRef> recorded_; // Ended, waiting for publish() to deliver.
    // Animation events (Adventure.md, "Animation events") reached in this update, in the order
    // they happened, waiting for publish() to start their handlers: empty between frames.
    struct AnimationEventRecord {
        script::ObjectRef entity;
        bool actor = false;
        InterfaceScene* scene = nullptr; // An interface object's interface; null in the room.
        std::string event;
        bool item = false; // An inventory item's (they belong to no scene).
    };
    static constexpr std::size_t maxPendingAnimationEvents = 4096; // Per update; beyond: dropped.
    std::vector<AnimationEventRecord> animationEvents_;
    std::vector<TalkingRelease> talkingReleases_;
    std::uint64_t droppedAnimationEvents_ = 0; // Beyond the limits, since the last publish().
    struct CaptureRequest {
        script::CompletionRef token;
        Extent2D size;
    };
    std::vector<CaptureRequest> captures_; // capture_thumbnail() requests, oldest first.
    std::optional<SaveRequest> saveRequest_;
    std::optional<LoadRequest> loadRequest_;
    SaveRepository* saves_ = nullptr;
    std::optional<Error> savesUnavailable_;
    std::vector<SaveError> saveErrors_; // In the order they were first set.
    const script::ScriptScheduler* scheduler_ = nullptr; // The session's: who is still running.

    struct ExternalTable {
        std::vector<std::string> ids;                       // Per slot.
        std::vector<script::ObjectRef> handles;             // Per slot: the current entity.
        std::unordered_map<std::string, std::uint32_t> slots; // id -> slot.
    };
    std::array<ExternalTable, 6> externals_{}; // Actor, Object, Item, Interface, Room, Layer.

    std::vector<SessionRoom> rooms_;  // The session's rooms (empty outside a session).
    script::ObjectRef currentRoom_;   // The entered room's identity, or none.
    script::ObjectRef previousRoom_;  // The room it was entered from, or none.
    SessionRequest sessionRequest_ = SessionRequest::None;
    bool transitioning_ = false;      // A room transition is in progress (the coordinator's).
    script::ObjectRef entryObject_;   // The entered room's entry object (change_room), or none.
    // The coordinator (AdventureRuntime) accepts a transition: the requester's completion token,
    // or a null token when the request is ignored (a transition is already in progress).
    std::function<Result<script::CompletionRef>(const SessionRoom& room, std::string entry, TransitionOptions options)>
        requestTransition_;
    RoomFade roomFade_;
    // load_interface() / unload_interface() (AdventureRuntime): the interface's handle, and the
    // caller's completion token (null when there is nothing to unload).
    std::function<Result<script::ObjectRef>(std::string_view id)> loadInterface_;
    std::function<Result<script::CompletionRef>(script::ObjectRef scene)> unloadInterface_;
    Logger* logger_ = nullptr;        // The session's (set by AdventureRuntime).
    CameraDirection cameraDirection_; // Of the active room.
    // Running a room lifecycle handler of the current transition: requests are refused there.
    bool inRoomInit_ = false;
    script::CoroutineHandle exitCoroutine_;

    GameFonts* fonts_ = nullptr; // The session's (set by AdventureRuntime).
    GameAudio* audio_ = nullptr; // The session's (set by AdventureRuntime).
    MusicPlayer* music_ = nullptr; // The session's music channel (set by AdventureRuntime).
    script::ExecutionOwner sessionOwner_ = script::noExecutionOwner;
    std::vector<SpeechLine> speech_;
    std::unordered_map<std::uint64_t, SpeechOverride> speechOverrides_; // By entity handle id.
    std::optional<SpeechAnchor> narrationAnchor_;
    double speechSpeed_ = 20.0;
    bool speechAutoAdvance_ = true;
    bool speechTextEnabled_ = true;
    bool speechVoiceEnabled_ = true;
    std::uint64_t nextSpeechLine_ = 1;
};

} // namespace schuimm::adventure

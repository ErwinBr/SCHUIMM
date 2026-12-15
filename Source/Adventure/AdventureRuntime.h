#pragma once

// The game session of an adventure: the one place that owns the scripting environment of a
// running game and the order in which its parts are created and destroyed.
//
//   AdventureNatives  the adventure API bound into a ScriptHost's native registry, once. It owns
//                     the AdventureContext the natives act on (shared ownership: a native can
//                     never reach a destroyed context). Without a running session every native
//                     fails with "no adventure game session is running".
//   AdventureRuntime  one game session, created from a game resource (GameResource.h):
//                       * the game's compiled program, loaded (validated and linked) once;
//                       * its GlobalState: every global variable, initialised once per session;
//                       * the RoomLibrary over that program, and at most one active RoomInstance;
//                       * an execution owner for the session's own coroutines (start()).
//                     Rooms come and go (enterRoom, leaveRoom); globals and session coroutines
//                     stay. Destroying the runtime ends the session: it cancels the session's
//                     coroutines, destroys the room (which cancels the room's and its actors'),
//                     and detaches from the natives. A new runtime is a new game.
//
// Ownership of coroutines (Language.md §9.2): a coroutine belongs to whoever started it and
// keeps that owner whatever it calls or spawns — a global function called or spawned by a room
// handler is the room's and ends with the room; started with start(), it is the session's and
// survives rooms.
//
// Frame order (Adventure.md): the game's onUpdate handles input, then calls update(dt), which
// advances the room (movement, animation) and publishes recorded operation outcomes; the
// Application then updates the ScriptHost once, which runs the scripts; then the room is drawn.
// Rooms are entered and left between those steps, never while the ScriptHost updates (checked:
// a native or script callback must not do it).
//
// Headless: no graphics device or audio is needed (the camera is plain state).

#include "Adventure/AdventureContext.h"
#include "Adventure/GameAudio.h"
#include "Adventure/MusicPlayer.h"
#include "Adventure/GameFonts.h"
#include "Adventure/GameResource.h"
#include "Adventure/GameManifest.h"
#include "Adventure/GameResourceSources.h"
#include "Adventure/InterfaceScene.h"
#include "Adventure/Inventory.h"
#include "Adventure/SessionSnapshot.h"
#include "Core/Common/Error.h"
#include "Graphics/Common/Camera2D.h"
#include "GraphicsResources/DynamicTextureCache.h"
#include "GraphicsResources/TextureCache.h"
#include "Platform/Interface/Window.h"
#include "Resource/AssetLocator.h"
#include "Resource/AssetPath.h"
#include "Room/RoomInstance.h"
#include "Room/RoomLibrary.h"
#include "Script/Runtime/ScriptHost.h"
#include "Script/Runtime/ScriptState.h"

#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace schuimm::adventure {

class AdventureNatives {
public:
    // Registers the adventure API (adventureInterface()) in `registry`. Bind once per registry
    // (InvalidArgument when its names are already registered); the natives stay valid for as
    // long as anything holds them, also after this object is gone.
    [[nodiscard]] static Result<AdventureNatives> bind(script::NativeRegistry& registry);

    // The context the natives act on (its active room and camera belong to the running session).
    [[nodiscard]] AdventureContext& context() const noexcept { return state_->context; }
    [[nodiscard]] bool inSession() const noexcept { return state_->session; }

private:
    friend class AdventureRuntime;
    struct State {
        AdventureContext context;
        bool session = false;
    };
    explicit AdventureNatives(std::shared_ptr<State> state)
        : state_(std::move(state))
    {
    }
    std::shared_ptr<State> state_;
};

class AdventureRuntime {
public:
    // Starts a game session: reads the game resource `game` and its program through `locator`,
    // loads the program with `host` (whose registry `natives` was bound to) and initialises the
    // global variables. No room is active yet. Errors: the loaders' and Program::load's;
    // InvalidState if another session uses `natives`. `host`, `locator`, `natives` and `camera`
    // (may be null: the camera natives then fail) must outlive the runtime. `sources`: where the
    // game definition, items, rooms, interfaces, actors and animations come from (empty: the JSON
    // files; compiledGameResourceSources for compiled resources). `manifest`: the game's content
    // manifest (GameManifest.h; a compiled game's runtime manifest), which then gives the rooms'
    // ids instead of loading every room now; the program must be the one it was made from and
    // its rooms the game definition's (InvalidData otherwise: rebuild the compiled assets). A room
    // whose resource has another id than the manifest's fails when it is entered.
    [[nodiscard]] static Result<std::unique_ptr<AdventureRuntime>> create(script::ScriptHost& host, AdventureNatives& natives,
                                                                          const AssetLocator& locator, const AssetPath& game,
                                                                          Camera2D* camera = nullptr,
                                                                          ResourceCache<Image>* images = nullptr,
                                                                          AudioDevice* audio = nullptr,
                                                                          GameResourceSources sources = {},
                                                                          const GameManifest* manifest = nullptr);
    ~AdventureRuntime();
    AdventureRuntime(const AdventureRuntime&) = delete;
    AdventureRuntime& operator=(const AdventureRuntime&) = delete;

    // Makes `room` (one of the game's rooms) the active room: a new instance with its objects
    // and actors, all created before anything runs (nothing is dispatched: call dispatchRoom
    // ("init"), etc.). The previous room is destroyed afterwards. All or nothing: on failure the
    // previous room stays active. Not while the ScriptHost updates.
    [[nodiscard]] Status enterRoom(const AssetPath& room);
    // Destroys the active room, if any (its coroutines and its actors' are cancelled).
    void leaveRoom();
    [[nodiscard]] room::RoomInstance* activeRoom() const noexcept { return room_.get(); }
    // A persistent interface scene by id; nullptr if the game declares none.
    [[nodiscard]] InterfaceScene* interfaceScene(std::string_view id) const noexcept
    {
        for (const auto& scene : interfaces_) {
            if (scene->id() == id) return scene.get();
        }
        return nullptr;
    }

    // Handlers of the active room's behaviours (RoomInstance::dispatchRoom, dispatch,
    // dispatchActor). Without an active room: {handled = false}.
    [[nodiscard]] Result<script::DispatchResult> dispatchRoom(std::string_view event, std::vector<script::Value> arguments = {});
    [[nodiscard]] Result<script::DispatchResult> dispatchObject(std::string_view object, std::string_view event,
                                                                std::vector<script::Value> arguments = {});
    [[nodiscard]] Result<script::DispatchResult> dispatchActor(std::string_view actor, std::string_view event,
                                                               std::vector<script::Value> arguments = {});
    [[nodiscard]] Result<script::DispatchResult> dispatchItem(std::string_view id, std::string_view event,
                                                              std::vector<script::Value> arguments = {});
    // Starts global function `function` as a session coroutine: it survives room changes and
    // ends with the session.
    [[nodiscard]] Result<script::CoroutineHandle> start(std::string_view function, std::vector<script::Value> arguments = {});

    // Starts the game: first the persistent interfaces' init() handlers (in declaration order,
    // synchronously, if the first update() has not run them yet), then the global function start_game(), once per session, as a session coroutine
    // that may suspend (Adventure.md, "Game startup"). Hosts call it after create() (and after
    // configuring the viewport); tests may leave it out. True if the game has a start_game();
    // a game without one is valid. A second call does nothing.
    [[nodiscard]] Result<bool> startGame();

    // Room transitions (Adventure.md, "Room transitions"): scripts request them with
    // change_room(); the coordinator advances them in update(), between script updates.
    [[nodiscard]] bool isTransitioning() const noexcept { return transition_.has_value(); }
    // quit_game() or restart_game() was called (the stronger request): hosts carry it out
    // between script updates (GameSession does).
    [[nodiscard]] AdventureContext::SessionRequest sessionRequest() const noexcept { return context().sessionRequest(); }
    // The player's preferences, which a restart keeps: the audio bus volumes and the speech
    // settings (speed, automatic advance, text, voice). Everything else starts again.
    struct Preferences {
        std::array<float, 4> busVolumes = {1.0f, 1.0f, 1.0f, 1.0f}; // By ScriptAudioBus.
        AdventureContext::SpeechPreferences speech;
    };
    [[nodiscard]] Preferences preferences() const;
    void restorePreferences(const Preferences& preferences);
    // The active room's resource, and a number that changes whenever a room instance is entered
    // (hosts prepare the room's textures when it changes).
    [[nodiscard]] const std::optional<AssetPath>& activeRoomPath() const noexcept { return roomPath_; }
    [[nodiscard]] std::uint64_t roomGeneration() const noexcept { return roomGeneration_; }
    // The game time played, in nanoseconds: every update's time while the game is not paused
    // (Snapshots.md, "Playtime"). A new or restarted game starts at 0; a restore sets it.
    [[nodiscard]] std::int64_t playtimeNanoseconds() const noexcept { return playtime_; }
    // A lifecycle handler failed (start_game, a room's init, ready or exit): the session stopped.
    // Hosts report it and end or restart the game.
    [[nodiscard]] const std::optional<std::string>& failure() const noexcept { return failure_; }

    // Set the initial viewport here or through attachCursorDisplay before the first ScriptHost
    // update so queued interface init handlers can query its virtual resolution.
    // Then forward drained events in window queue order.
    void configureInput(Extent2D window, Extent2D framebuffer, PresentationSettings presentation, bool focused,
                        bool minimized);
    void collectInput(const WindowEvent& event);

    // Optional for headless sessions. The window and graphics device must outlive the session.
    // Supplies the initial viewport metrics and uploads the validated cursor images.
    [[nodiscard]] Status attachCursorDisplay(Window& window, TextureCache& textures, PresentationSettings presentation);
    // Draw last on the virtual scene after the script update. Leaves the renderer's view intact.
    void drawCursor(Renderer2D& renderer);
    // Draw between the room and cursor passes, in virtual-screen coordinates.
    [[nodiscard]] Status drawInterfaces(Renderer2D& renderer, TextureCache& textures);
    // Draw after the interfaces and before the cursor: the speech lines, in virtual-screen space.
    void drawSpeech(Renderer2D& renderer) { context().drawSpeech(renderer, *fonts_); }
    // The room fade (fade_in/fade_out and fading transitions): a screen-space colour over the
    // whole virtual screen. Draw it after the room and before the interfaces, speech and cursor,
    // which it never covers. Nothing is drawn while the room is fully shown.
    void drawRoomFade(Renderer2D& renderer);
    // Releases the render target used for fading interfaces and the textures of run-time images
    // (before the graphics device goes; the next draw creates them again).
    void releaseRenderTargets() noexcept;
    // The textures of images objects show (set_image), for `renderer`: made on first use, and
    // rid of the textures of images nothing shows or holds any more on every call (once a frame).
    [[nodiscard]] DynamicTextureCache& dynamicTextures(Renderer2D& renderer);
    // nullptr before the first draw (tests, diagnostics).
    [[nodiscard]] const DynamicTextureCache* dynamicTextureCache() const noexcept { return dynamicTextures_.get(); }
    // The drawing fonts of the game for room::drawRoom (text objects of the room).
    [[nodiscard]] room::FontLookup fontLookup(Renderer2D& renderer) { return fonts_->lookup(renderer); }
    // The game's fonts (layout metrics; drawing fonts once a renderer asks).
    [[nodiscard]] GameFonts& fonts() noexcept { return *fonts_; }
    // The game's recordings and their playbacks.
    [[nodiscard]] GameAudio& audio() noexcept { return *audio_; }
    [[nodiscard]] MusicPlayer& music() noexcept { return *music_; }
    // The game's items and the player's inventory.
    [[nodiscard]] Inventory& inventory() noexcept { return inventory_; }

    // Advances the active room by `deltaSeconds` and publishes the recorded operation outcomes
    // (the step before the ScriptHost update; see the frame order above).
    void update(double deltaSeconds);

    [[nodiscard]] const GameResource& game() const noexcept { return game_; }
    [[nodiscard]] const std::shared_ptr<const script::Program>& program() const noexcept { return program_; }
    [[nodiscard]] const std::shared_ptr<script::GlobalState>& globals() const noexcept { return globals_; }
    [[nodiscard]] AdventureContext& context() const noexcept { return natives_.context(); }
    // The game's rooms and actors (loaded resources are cached; e.g. to prepare a room's textures
    // before entering it).
    [[nodiscard]] room::RoomLibrary& library() noexcept { return library_; }
    [[nodiscard]] script::ExecutionOwner sessionOwner() const noexcept { return owner_; }
    // Session coroutines that have not ended.
    [[nodiscard]] std::size_t sessionCoroutineCount() const { return host_.activeCount(owner_); }

    // --- Session snapshots (SessionSnapshotWorld.cpp; Snapshots.md) ---
    // Why the session cannot be captured now (between frames, at a stable boundary); nullopt
    // when it can. A waiting save_game() or load_game() makes it ineligible, except for the
    // controlled capture of the waiting save itself (`forSave`).
    [[nodiscard]] std::optional<std::string> snapshotIneligibility(bool forSave = false) const;
    // The script state, the world and the lifecycle (GameSession adds the compatibility).
    // Changes nothing.
    [[nodiscard]] Result<SessionSnapshot> captureSnapshot();
    // The capture of the waiting save_game() (SaveFiles.md, "Save continuation"): as
    // captureSnapshot, but in the copy the save's token has completed with True, not yet
    // delivered, so the restored caller continues as after a successful save. A token nothing
    // reaches any more (its caller is gone) is not captured.
    [[nodiscard]] Result<SessionSnapshot> captureSaveSnapshot();
    // Checks the script state and the world of `snapshot` against this session's program and
    // content without changing the session (Invalid diagnostics).
    [[nodiscard]] Status validateSnapshot(const SessionSnapshot& snapshot);
    // Rebuilds a validated snapshot in this runtime, which must be fresh: created, its game not
    // started and nothing run. No lifecycle handler runs; nothing is resumed until the next
    // update. A failure leaves the runtime unusable (the caller treats it as fatal).
    [[nodiscard]] Status applySnapshot(const SessionSnapshot& snapshot);

private:
    [[nodiscard]] Result<SessionSnapshot> captureWith(const script::CompletionToken* saveToken);
    using InputFunctions = std::array<std::optional<std::uint32_t>, static_cast<std::size_t>(InputHandler::Count)>;
    AdventureRuntime(script::ScriptHost& host, AdventureNatives& natives, const AssetLocator& locator, GameResource game,
                     std::shared_ptr<const script::Program> program, InputFunctions inputFunctions,
                     room::ResourceSources sources);

    void queueInput(InputHandler handler, std::vector<script::Value> arguments);

    // --- Room transitions (RoomTransition.cpp) ---
    struct Transition {
        enum class Phase : std::uint8_t { Exit, Exiting, FadingOut, Swap, FadingIn };
        Phase phase = Phase::Exit;
        AssetPath path;
        room::LoadedRoom destination; // Prepared and validated before anything changes.
        std::string entry;            // The entry object's id, or empty.
        script::CompletionRef exited; // The departing room's exit() handler.
        script::CompletionRef done;   // The requester's: resolved when the transition completes.
        TransitionSettings effect;    // Resolved against the game's defaults.
    };
    // Loads and checks a room without changing anything (enterRoom, change_room).
    [[nodiscard]] Result<room::LoadedRoom> prepareRoom(const AssetPath& room);
    // Makes the prepared room the active one (the previous one is destroyed).
    [[nodiscard]] Status enterPrepared(const AssetPath& path, const room::LoadedRoom& loaded, bool leaveFirst);
    [[nodiscard]] Result<script::CompletionRef> requestTransition(const AdventureContext::SessionRoom& room, std::string entry,
                                                                  const AdventureContext::TransitionOptions& options);
    // The last steps of a transition, after the new room's init(): ready() and the requester.
    void completeTransition();
    void advanceTransition();
    void watchLifecycle();
    // A lifecycle failure: the session stops (failure()).
    void fail(std::string message);
    // Ends everything of the game that runs or plays (fail()): coroutines of every owner, the
    // transition, fades, pending unloads, the room, speech, sounds and music.
    void stopGameplay(std::string_view reason);

    [[nodiscard]] Status drawFadingScene(Renderer2D& renderer, InterfaceScene& scene, std::span<ItemInstance* const> items,
                                         const room::FontLookup& fonts);

    // --- Interface lifecycle (InterfaceLifecycle.cpp) ---
    [[nodiscard]] Result<std::unique_ptr<InterfaceScene>> createScene(const room::LoadedInterface& definition);
    // Runs a new scene's init() synchronously; a failure is a lifecycle failure.
    [[nodiscard]] Status initializeScene(InterfaceScene& scene);
    // The persistent interfaces' init() handlers, once (startGame() or the first update()).
    [[nodiscard]] Status initializeInterfaces();
    [[nodiscard]] Result<script::ObjectRef> loadInterface(std::string_view id);
    [[nodiscard]] Result<script::CompletionRef> requestUnload(script::ObjectRef scene);
    // Unloads what unload_interface() asked for (between script updates).
    void processUnloads();
    // Destroys a scene: its exit(), then everything it owns; false after a lifecycle failure.
    bool destroyScene(script::ObjectRef scene);
    // At a room transition's swap: every loaded non-persistent interface, newest first.
    bool destroyTemporaryScenes();
    void updateNativeCursor();
    // Session snapshots: the operations in progress (SessionSnapshotWorld.cpp). `loops` gives, for
    // each live entity's captured channels, whether each channel's clip loops once restored
    // (nullopt: no clip), so an animation operation's awaitability can be checked.
    using ChannelLoops = std::map<const room::AnimationChannels::State*, std::vector<std::optional<bool>>>;
    [[nodiscard]] Status validateOperations(const SessionSnapshot& snapshot, const script::snapshot::ReferenceShape& shape,
                                            const ChannelLoops& loops);

    script::ScriptHost& host_;
    AdventureNatives& natives_;
    GameResource game_;
    std::shared_ptr<const script::Program> program_;
    std::shared_ptr<script::GlobalState> globals_;
    room::RoomLibrary library_;
    std::unique_ptr<GameFonts> fonts_; // Before the rooms and interfaces that lay out text with it.
    std::unique_ptr<GameAudio> audio_; // The session's recordings and playbacks (optional device).
    std::unique_ptr<MusicPlayer> music_; // After audio_: destroyed first, stopping its playbacks.
    bool started_ = false;               // startGame() has run.
    bool interfacesInitialized_ = false; // The persistent interfaces' init() handlers have run.
    script::CompletionRef startOutcome_; // start_game()'s outcome, until it has been looked at.
    std::optional<Transition> transition_;
    script::CompletionRef ready_;          // The entered room's ready(), while it runs.
    std::optional<std::string> failure_;
    script::ExecutionOwner owner_;
    Inventory inventory_;
    std::vector<room::LoadedInterface> interfaceDefinitions_; // Every authored interface (declaration order).
    std::vector<std::unique_ptr<InterfaceScene>> interfaces_;  // The loaded ones, in load order.
    struct PendingUnload {
        script::ObjectRef scene;
        script::CompletionRef done;
    };
    std::vector<PendingUnload> pendingUnloads_;
    bool destroyingTemporaryScenes_ = false;
    std::optional<std::string> pendingFailure_;            // A failure inside a script update.
    InputFunctions inputFunctions_;
    std::unique_ptr<room::RoomInstance> room_;
    // Lets a queued settling of pending idles (update) tell whether the runtime is still there.
    std::shared_ptr<AdventureRuntime*> self_ = std::make_shared<AdventureRuntime*>(this);
    std::optional<AssetPath> roomPath_; // The active room's (set while one is active).
    std::uint64_t roomGeneration_ = 0;
    std::int64_t playtime_ = 0; // Nanoseconds; see playtimeNanoseconds().
    Window* cursorWindow_ = nullptr;
    std::unique_ptr<RenderTarget> fadeTarget_; // For fading interfaces (drawFadingScene).
    Renderer2D* fadeTargetRenderer_ = nullptr;
    std::unique_ptr<DynamicTextureCache> dynamicTextures_; // For images objects show.
    std::vector<TextureCache::Handle> cursorTextures_; // Per cursor: a static cursor's image.
    std::map<AssetPath, TextureCache::Handle> cursorPages_; // Every image of animated cursors' frames.
    // Process-unique identity of the last unified hover notification.
    script::ObjectRef lastMouseOver_;
};

} // namespace schuimm::adventure

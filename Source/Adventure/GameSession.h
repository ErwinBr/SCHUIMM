#pragma once

// GameSession: a reusable host for one adventure game (Adventure.md, "Game sessions and the
// host"). It owns the running AdventureRuntime, the camera and the active room's textures, and
// carries out what scripts ask of the host:
//
//   * start: creates the runtime, attaches the cursor display, starts the game (the persistent
//     interfaces' init() handlers, then start_game());
//   * update: at the safe boundary (the application's onUpdate, before the ScriptHost update)
//     it carries out a quit_game(), restart_game(), load_game() or save_game() request, in that
//     order of precedence, then advances the game (SaveFiles.md, "Saving and loading during play");
//   * draw: the room (camera view), the room fade, the interfaces, speech and the cursor;
//   * restart: keeps the player's preferences (AdventureRuntime::Preferences), stops every
//     coroutine, destroys the runtime and creates a fresh one with the same window, renderer,
//     audio device and resource caches, then starts the game again;
//   * a lifecycle failure (AdventureRuntime::failure) is logged once and the game stops;
//   * when created, it hashes the game's content once (GameManifest), for session snapshots; a
//     compiled game reads the manifest the build wrote instead (RuntimeManifest.h).
//
// The window, graphics, audio and caches are the host's; everything is optional for headless use
// (no textures: nothing is drawn; no window: no cursor display).

#include "Adventure/AdventureRuntime.h"
#include "Adventure/GameManifest.h"
#include "Adventure/SaveRepository.h"
#include "Adventure/SessionSnapshot.h"
#include "Core/Common/Error.h"
#include "Graphics/Common/Camera2D.h"
#include "Graphics/Interface/Presentation.h"
#include "Resource/AssetPath.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace schuimm::room {
class RoomTextures;
}

namespace schuimm::adventure {

struct GameSessionEnvironment {
    script::ScriptHost* host = nullptr;      // Required.
    AdventureNatives* natives = nullptr;     // Required: bound to the host's registry.
    const AssetLocator* assets = nullptr;    // Required, unless compiledAssets is set.
    // Optional: the compiled asset root (schuimmc --game ... --compiled-assets DIR writes
    // DIR/Output). Set, the game is read from it alone and `assets` is not used: the game
    // definition, items, actors, animations, rooms and interfaces (compiledGameResourceSources),
    // the runtime manifest (RuntimeManifest.h; the save fingerprints, those of the authored
    // files, and the rooms' ids), and the program and media the build staged there. The host's
    // image cache (`images`) should read from the same root.
    const AssetLocator* compiledAssets = nullptr;
    std::optional<AssetPath> game;           // Required: the *.game.json resource.
    ResourceCache<Image>* images = nullptr;  // Optional (cursor and room images).
    TextureCache* textures = nullptr;        // Optional: without it nothing is drawn.
    AudioDevice* audio = nullptr;            // Optional: without it sounds run silently.
    Window* window = nullptr;                // Optional: the cursor display (with textures).
    PresentationSettings presentation{};     // The virtual resolution, for the camera and input.
    // Where save_game() writes (absolute); unset: SaveRepository::defaultDirectory(game id).
    std::optional<std::string> saveDirectory = std::nullopt;
    // Told how long each save operation took (a save or load, and the immediate save natives:
    // listing, metadata, thumbnails, deletion), so that time does not count as game time: the
    // host takes it off the next frame (Application::discardElapsedTime). Optional.
    std::function<void(std::chrono::nanoseconds)> discardElapsedTime = nullptr;
    // The save directory's hooks; `now` also times the saves and loads. Tests only, except the
    // default time source.
    SaveRepository::Hooks saveHooks{};
};

class GameSession {
public:
    // Creates the first game and starts it. Errors: the runtime's, attachCursorDisplay's and
    // startGame()'s (a failing start is an error here; later failures are failure()). The
    // environment's objects must outlive the session.
    [[nodiscard]] static Result<std::unique_ptr<GameSession>> create(GameSessionEnvironment environment);
    ~GameSession();
    GameSession(const GameSession&) = delete;
    GameSession& operator=(const GameSession&) = delete;

    // Forward drained window events in queue order.
    void collectInput(const WindowEvent& event);
    // For hosts without a window (headless): the viewport input is mapped through
    // (AdventureRuntime::configureInput). Kept and applied again to a restarted game.
    void configureInput(Extent2D window, Extent2D framebuffer, PresentationSettings presentation, bool focused,
                        bool minimized);
    // Call in the application's onUpdate (before the ScriptHost update): carries out a pending
    // quit or restart, then advances the game. Does nothing once quitting or failed.
    void update(double deltaSeconds);

    // The room, through the camera (its textures are prepared when the room changes). The
    // renderer keeps the camera view, so a host may draw debugging aids in room space next.
    [[nodiscard]] Status drawRoom(Renderer2D& renderer);
    // In screen space: the room fade, the interfaces, speech, then the cursor.
    [[nodiscard]] Status drawOverlay(Renderer2D& renderer);
    // serviceCaptures, then both, in that order.
    [[nodiscard]] Status draw(Renderer2D& renderer);
    // Carries out the capture_thumbnail() requests (Adventure.md, "Thumbnails"): when any are
    // waiting, draws the room and the overlay without the cursor into a target of the virtual
    // size, reads it back and resolves them (delivered at the next update). Call at the start of
    // rendering, before drawing the frame; draw() does. A host that draws the game itself (with
    // drawRoom/drawOverlay) calls it first. Errors fail the waiting captures, not the frame.
    void serviceCaptures(Renderer2D& renderer);
    // Releases what belongs to the graphics device (room textures, the interfaces' fade target,
    // the capture target, the drawing fonts); call before the device goes. The next draw
    // prepares them again.
    void releaseGraphics() noexcept;

    // Starts the game again from the beginning now (what restart_game() asks for). Not while
    // the ScriptHost updates. On failure the session has failed (failure()).
    [[nodiscard]] Status restart();

    [[nodiscard]] AdventureRuntime& runtime() noexcept { return *runtime_; }
    [[nodiscard]] Camera2D& camera() noexcept { return camera_; }
    // quit_game() was called: the host ends the application (the game no longer advances).
    [[nodiscard]] bool quitRequested() const noexcept { return quit_; }
    // The lifecycle failure that stopped the game, if any.
    [[nodiscard]] const std::optional<std::string>& failure() const noexcept { return failure_; }
    // How many times the game has been restarted.
    [[nodiscard]] std::uint32_t restarts() const noexcept { return restarts_; }
    // The game time played (AdventureRuntime::playtimeNanoseconds); 0 without a game.
    [[nodiscard]] std::int64_t playtimeNanoseconds() const noexcept { return runtime_ ? runtime_->playtimeNanoseconds() : 0; }
    // The game's content manifest and the compatibility of its snapshots, computed once when the
    // session is created (Snapshots.md, "Compatibility") and kept across restarts.
    [[nodiscard]] const GameManifest& manifest() const noexcept { return manifest_; }
    [[nodiscard]] const SnapshotCompatibility& snapshotCompatibility() const noexcept { return compatibility_; }
    // The save directory (SaveFiles.md); null when the game id cannot name one (saves then fail
    // with savesUnavailable()).
    [[nodiscard]] SaveRepository* saves() noexcept { return saves_ ? &*saves_ : nullptr; }
    [[nodiscard]] const std::optional<Error>& savesUnavailable() const noexcept { return savesUnavailable_; }

    // Session snapshots (Snapshots.md). Between frames only (not while the ScriptHost updates).
    // Why the game cannot be captured now; nullopt when it can.
    [[nodiscard]] std::optional<std::string> snapshotIneligibility() const;
    // A detached copy of the whole logical state. Changes nothing. Ineligible (InvalidState)
    // when the game is not at a stable boundary.
    [[nodiscard]] Result<SessionSnapshot> captureSnapshot();
    // Checks `snapshot` without changing anything: compatibility (Incompatible), then the
    // script state and the world (InvalidData).
    [[nodiscard]] Status validateSnapshot(const SessionSnapshot& snapshot);
    // Replaces the running game by `snapshot`: validated first (on failure nothing changes);
    // then the old game goes as for restart() (the player's preferences stay) and the snapshot
    // is rebuilt without running any lifecycle handler. The restored game is not paused, has no
    // pending quit or restart, and continues at the next update. A failure after the old game
    // has gone is fatal: the session has failed (failure()).
    [[nodiscard]] Status restoreSnapshot(const SessionSnapshot& snapshot);

    // Save files for hosts (SaveFiles.md, "Saves made by the host"), between frames only.
    // writeSave: the game as captureSnapshot() sees it, written as the save `id` (without a
    // thumbnail); no script is told. loadSave: what load_game() does (read, check, validate,
    // then restoreSnapshot); on failure nothing changes, unless the failure came after the old
    // game had gone (failure()). Both discard the time they took (discardElapsedTime).
    [[nodiscard]] Status writeSave(std::string_view id, std::string_view name);
    [[nodiscard]] Status loadSave(std::string_view id);

private:
    explicit GameSession(GameSessionEnvironment environment);
    [[nodiscard]] Status startRuntime();
    [[nodiscard]] Status prepareRoomTextures();
    // The overlay without the cursor: the room fade, the interfaces and speech.
    [[nodiscard]] Status drawGameOverlay(Renderer2D& renderer);
    [[nodiscard]] Result<Image> renderCapture(Renderer2D& renderer);
    void checkFailure();
    // The waiting load_game(): true when it replaced the session.
    bool processLoad();
    // The waiting save_game(), when the game can be captured; `framed`: the thumbnail captured
    // at this boundary, if any.
    void processSave(std::optional<Image> framed);
    // A save or load from start to end: its time is discarded as one (the repository's own
    // reports are muted meanwhile).
    class SaveOperation {
    public:
        explicit SaveOperation(GameSession& session);
        ~SaveOperation();
        SaveOperation(const SaveOperation&) = delete;
        SaveOperation& operator=(const SaveOperation&) = delete;

    private:
        GameSession& session_;
        std::chrono::nanoseconds start_{};
    };
    void discardElapsedTime(std::chrono::nanoseconds elapsed);
    // The snapshot (taken at this boundary) written with its metadata as the save `id`.
    [[nodiscard]] Status writeSnapshot(std::string_view id, std::string_view name, std::span<const std::byte> thumbnailPng,
                                       const SessionSnapshot& snapshot);

    struct InputConfiguration {
        Extent2D window;
        Extent2D framebuffer;
        PresentationSettings presentation;
        bool focused = true;
        bool minimized = false;
    };
    GameSessionEnvironment environment_;
    std::optional<InputConfiguration> input_;
    Camera2D camera_;
    std::unique_ptr<AdventureRuntime> runtime_;
    std::unique_ptr<room::RoomTextures> roomTextures_;
    std::unique_ptr<RenderTarget> captureTarget_; // capture_thumbnail()'s, made on first use.
    Renderer2D* captureRenderer_ = nullptr;
    std::uint64_t texturedRoom_ = 0; // The runtime's room generation the textures belong to.
    bool quit_ = false;
    std::optional<std::string> failure_;
    std::uint32_t restarts_ = 0;
    GameManifest manifest_;
    SnapshotCompatibility compatibility_;
    std::optional<SaveRepository> saves_;
    int saveOperations_ = 0; // Open SaveOperations.
    std::optional<Error> savesUnavailable_;
    std::uint64_t updates_ = 0; // update() calls: what a frame's automatic thumbnail belongs to.
    std::optional<Image> saveThumbnail_; // Drawn for the waiting save at the boundary `saveThumbnailAt_`.
    std::uint64_t saveThumbnailAt_ = 0;
};

} // namespace schuimm::adventure

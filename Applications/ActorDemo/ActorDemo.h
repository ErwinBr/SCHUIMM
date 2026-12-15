#pragma once

// ActorDemo runs a point-and-click game whose lifecycle, controls, verbs, menus and encounters are
// authored in scripts. The host is a GameSession (Adventure/GameSession.h) plus engine debugging
// tools: the debug overlay (G) and actor inspection (1-9, arrows, Space, V, =/-).
//
// The game is Assets/ActorDemo.game.json: its scripts are compiled into one program at build time
// (schuimmc --game). start_game() opens the main menu; rooms, transitions, the inventory and the
// pause menu are the scripts' business, and so are the save and load menus, quicksave (F5),
// quickload (F9) and the autosave (Scripts/Saves.sch). The host adds an in-memory snapshot for
// debugging (Shift+F5/Shift+F9), --save-dir and --load, and for --auto a relaunch from disk every
// five seconds. See Documentation/Architecture/ManualTesting.md for the keys.

#include "Adventure/AdventureRuntime.h"
#include "Adventure/GameSession.h"
#include "Core/Application/ApplicationListener.h"
#include "Core/Image/Image.h"
#include "GraphicsResources/TextureCache.h"
#include "Resource/AssetLocator.h"
#include "Resource/ResourceCache.h"
#include "Room/RoomInstance.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace schuimm::actordemo {

struct Options {
    std::uint64_t frames = 0; // Quit after this many frames (0: run until closed).
    bool automatic = false;   // Start the game's auto_tour() (the graphical smoke run).
    bool audio = true;        // --no-audio: no output device (sounds run silently).
    std::string assetRoot;
    // --compiled-assets: the compiled asset root (schuimmc --game ... --compiled-assets DIR wrote
    // DIR/Output); the game definition, rooms, interfaces, actors, items, animation resources,
    // rigs, spritesheets and keyframe clips then load from it. Default: a deployed
    // "CompiledAssets" next to the asset root, if any. --json-resources: always the JSON files.
    std::string compiledRoot;
    bool jsonResources = false;
    std::string screenshotPath; // With frames: the last frame as a PPM image.
    std::string saveDirectory;  // --save-dir: where the game's saves go (default: the user's data directory).
    std::string loadSave;       // --load: a save to load right after starting (as after a relaunch).
    bool showHelp = false;
};

class ActorDemoListener final : public ApplicationListener {
public:
    // `compiled`: the compiled asset root, or null for the authored *.clip.json files.
    ActorDemoListener(Options options, const AssetLocator& assets, std::optional<AssetLocator> compiled = std::nullopt);
    ~ActorDemoListener() override;

    Status onInitialize(Application& app) override;
    void onWindowEvent(Application& app, const WindowEvent& event) override;
    void onUpdate(Application& app, double deltaSeconds) override;
    void onRender(Application& app, Renderer2D& renderer) override;
    void onShutdown(Application& app) override;

    [[nodiscard]] int exitCode() const noexcept { return exitCode_; }

private:
    enum class Action {
        TogglePause,
        ToggleVisible,
        ScaleUp,
        ScaleDown,
    };

    void perform(Application& app, Action action);
    void setFacing(Application& app, room::Facing facing);
    void handleKeys(Application& app);
    // Shift+F5 / Shift+F9: a session snapshot in memory (Snapshots.md); also every few seconds
    // of --auto. (F5 and F9 alone are the game's quicksave and quickload.)
    void captureSnapshot(Application& app);
    [[nodiscard]] bool restoreSnapshot(Application& app);
    // A new game session (start_game() runs).
    [[nodiscard]] Status createSession(Application& app);
    // --auto: the game written to disk, the session destroyed, a new one created and the save
    // loaded, as after closing and reopening the application.
    [[nodiscard]] bool relaunchFromDisk(Application& app);
    void updateTitle(Application& app);
    void drawDebug(Renderer2D& renderer);
    [[nodiscard]] room::RoomInstance* room() const;
    [[nodiscard]] room::ActorInstance* selected();

    Options options_;
    const AssetLocator& assets_;
    std::optional<AssetLocator> compiled_;
    std::size_t selected_ = 0;
    std::uint64_t selectedRoom_ = 0; // The room generation the selection belongs to.

    std::unique_ptr<ResourceCache<Image>> images_;
    std::unique_ptr<TextureCache> textures_;
    // The adventure API, bound to the ScriptHost's natives once (onInitialize), and the host of
    // the game that uses it.
    std::optional<adventure::AdventureNatives> natives_;
    std::unique_ptr<adventure::GameSession> session_;
    bool debug_ = false;
    std::string title_;
    std::optional<adventure::SessionSnapshot> snapshot_;
    double autoSnapshotTimer_ = 0.0; // --auto: seconds until the next capture and restore.
    int autoRestores_ = 0;
    double autoRelaunchTimer_ = 5.0; // --auto: seconds until the next relaunch from disk.
    int autoRelaunches_ = 0;

    bool captureRequested_ = false;
    bool captured_ = false;
    int exitCode_ = 0;
};

} // namespace schuimm::actordemo

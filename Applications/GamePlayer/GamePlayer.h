#pragma once

// The game player (Milestone 5, Phase 4; Releasing.md): the launcher of an exported game. It runs
// one compiled game file (Resource/GameArchive.h) through a GameSession, with no debugging tools:
// the window, the game's own controls and menus, its saves. Each exported game links this library
// into a launcher of its own (cmake/SchuimmExport.cmake) whose main() passes the game's identity;
// the launcher finds its game file beside itself (inside the bundle on macOS), never in the
// working directory.

#include <string_view>

namespace schuimm::player {

// Who the launcher is, from the game definition's export settings (GameResource::exportSettings).
struct PlayerIdentity {
    std::string_view name;       // The application name: the window title and the error dialog's.
    std::string_view identifier; // Reverse DNS: the X11 window class and the log directory.
    std::string_view file;       // The base name of the executable and the game file.
    std::string_view game;       // The game definition's asset path ("ActorDemo.game.json").
    std::string_view developmentLogs{};
    bool (*stopRequested)() = nullptr;
};

// Runs the launcher: parses the command line (--game FILE, --save-dir DIR, --no-audio,
// --frames N, --no-error-dialog, --help), opens the game file and plays it. A game file that cannot be opened is
// reported in a native error dialog (where the platform has one), on the console and in
// <user data>/<identifier>/Launcher.log, and gives exit code 1. Returns the process exit code.
[[nodiscard]] int runGamePlayer(int argc, char** argv, const PlayerIdentity& identity);

} // namespace schuimm::player

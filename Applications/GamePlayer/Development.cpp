#include "GamePlayer.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/AssetPath.h"
#include "../ToolMain.h"
#include <cstdio>
#ifndef _WIN32
#include <poll.h>
#endif

namespace {
// The DevKit owns the only writer. EOF also stops playtesting if it exits.
bool stopped()
{
#ifdef _WIN32
    return !PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), nullptr, 0, nullptr, nullptr, nullptr);
#else
    pollfd input{0, POLLIN, 0};
    return poll(&input, 1, 0) > 0 && (input.revents & (POLLHUP | POLLERR | POLLNVAL));
#endif
}
}

int toolMain(int argc, char** argv)
{
    using namespace schuimm;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if ((argc != 8 && argc != 10) || std::string_view(argv[1]) != "--development-v1" ||
        !path::isAbsolute(argv[2]) || !AssetPath::parse(argv[3]) ||
        std::string_view(argv[4]) != "--game" || std::string_view(argv[6]) != "--save-dir" ||
        path::join(argv[2], "Saves") != argv[7] || (argc == 10 && std::string_view(argv[8]) != "--frames")) {
        std::fputs("Expected development protocol 1, data root, definition, --game and --save-dir\n", stderr);
        return 2;
    }
    const auto logs = path::join(argv[2], "Logs");
    for (auto folder : {"Logs", "Saves", "Configuration"}) {
        const auto dir = path::join(argv[2], folder);
        auto status = fs::createDirectories(dir);
        auto info = fs::linkInfo(dir);
        if (!status || !info || info->type != fs::FileType::Directory) {
            std::fprintf(stderr, "Cannot prepare development directory %s\n", dir.c_str());
            return 1;
        }
    }
    const player::PlayerIdentity identity{"SCHUIMM Playtest", "org.schuimm.devkit.player", "", argv[3], logs, stopped};
    char quiet[] = "--no-error-dialog";
    argv[2] = argv[0];
    argv[3] = quiet;
    return player::runGamePlayer(argc - 2, argv + 2, identity);
}

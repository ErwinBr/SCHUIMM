#include "../../Applications/ToolMain.h"
#include "Editor/Process.h"
#include "Platform/FileSystem/FileSystem.h"
#include <cstdio>
#include <string_view>
#include <chrono>
#include <thread>

int toolMain(int argc, char** argv)
{
    using namespace schuimm;
    using namespace std::chrono_literals;
    if (argc == 3 && std::string_view(argv[1]) == "parent") {
        editor::Lease lease;
        editor::Process child;
        const std::string directory = argv[2];
        if (!lease.acquire(directory + "/lease") ||
            !child.start(argv[0], {"survivor", directory}, directory, &lease)) return 3;
        std::this_thread::sleep_for(30s);
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "survivor") {
        const std::string directory = argv[2];
        if (!fs::writeFile(directory + "/ready", {})) return 4;
        for (int i = 0; i < 3000 && !fs::fileInfo(directory + "/finish"); ++i)
            std::this_thread::sleep_for(10ms);
        return 0;
    }
    if (argc != 2 && argc != 3) return 2;
    if (std::string_view(argv[1]) == "wait") {
        std::this_thread::sleep_for(std::chrono::seconds(30));
        return 0;
    }
    for (int i = 0; i < 8192; ++i) {
        std::fputs("stdout abcdefghijklmnopqrstuvwxyz", stdout);
        std::fputs("stderr abcdefghijklmnopqrstuvwxyz", stderr);
    }
    std::fputs(argv[1], stdout);
    std::fputs("last", stderr);
    std::fflush(stdout);
    std::fflush(stderr);
    if (argc == 3 && !fs::writeFile(argv[2], {})) return 5;
    return 17;
}

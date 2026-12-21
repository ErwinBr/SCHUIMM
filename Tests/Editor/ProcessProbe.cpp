#include "../../Applications/ToolMain.h"
#include <cstdio>
#include <string_view>
#include <chrono>
#include <thread>

int toolMain(int argc, char** argv)
{
    if (argc != 2) return 2;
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
    return 17;
}

#pragma once

// Console entry points for the two host tools. Keep native Windows paths intact
// even on installations whose ANSI code page cannot represent them.
int toolMain(int argc, char** argv);
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef interface
#undef interface
#endif
#include <string>
#include <vector>
int wmain(int argc, wchar_t** argv)
{
    std::vector<std::string> storage;
    std::vector<char*> args;
    storage.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        const int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argv[i], -1, nullptr, 0, nullptr, nullptr);
        if (!length) return 2;
        auto& value = storage.emplace_back(static_cast<std::size_t>(length), '\0');
        WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, value.data(), length, nullptr, nullptr);
        args.push_back(value.data());
    }
    args.push_back(nullptr);
    return toolMain(argc, args.data());
}
#else
int main(int argc, char** argv) { return toolMain(argc, argv); }
#endif

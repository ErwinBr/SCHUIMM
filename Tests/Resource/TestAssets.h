#pragma once

// Locations of the checked-in test assets (Tests/Assets) and a scratch directory, both absolute
// and passed in by CMake, so the tests do not depend on the working directory ctest uses.

#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Resource/AssetLocator.h"
#include "TestFramework.h"

#include <chrono>
#include <cstdio>
#include <string>

namespace schuimm::test {

inline std::string testAssetRoot()
{
    return SCHUIMM_TEST_ASSET_DIR;
}

inline AssetLocator testAssetLocator()
{
    return AssetLocator::create(testAssetRoot()).value();
}

inline AssetPath assetPath(std::string_view text)
{
    return AssetPath::parse(text).value();
}

// Removes `directory` and everything below it; a link is removed as the link, never followed.
inline void removeScratchTree(const std::string& directory)
{
    if (auto entries = fs::listDirectory(directory)) {
        for (const fs::DirectoryEntry& entry : *entries) {
            const std::string file = path::join(directory, entry.name);
            const auto info = fs::linkInfo(file);
            if (info && info->type == fs::FileType::Directory) {
                removeScratchTree(file);
            } else {
                (void)fs::remove(file);
            }
        }
    }
    (void)fs::remove(directory);
}

// A new, empty directory below the build tree for the current test case. It is removed when the
// case passes; a failed case keeps it, and names it, for a look at what the test wrote. (A test
// executable that crashes or is killed leaves it too: a clean build tree drops those.)
inline std::string makeScratchDirectory(std::string_view name)
{
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::string directory = path::join(SCHUIMM_TEST_OUTPUT_DIR, concat("scratch-", name, "-", stamp));
    (void)fs::createDirectories(directory);
    Registry::instance().atEndOfCase([directory](bool passed) {
        if (passed) {
            removeScratchTree(directory);
        } else {
            std::fprintf(stderr, "  scratch directory kept: %s\n", directory.c_str());
        }
    });
    return directory;
}

} // namespace schuimm::test

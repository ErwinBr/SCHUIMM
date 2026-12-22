#pragma once
#include "Platform/FileSystem/FileSystem.h"

namespace schuimm::fs {
// A newly created staging file. A failed transfer can leave a partial file.
Status copyNew(std::string_view source, std::string_view target, std::uint64_t size,
               const std::function<bool()>& cancelled);
#ifndef _WIN32
// Thread-local failure injection for filesystem tests.
void simulateUnsupportedRename(bool enabled);
#endif
// False means the destination cannot guarantee executable permissions.
Result<bool> executable(std::string_view file);
}

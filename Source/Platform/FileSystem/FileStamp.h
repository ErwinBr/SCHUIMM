#pragma once

#include "Core/Common/Error.h"
#include <cstdint>
#include <string_view>

namespace schuimm::fs {
// Local identity and change hints. Never persist as an asset identifier.
struct FileStamp {
    std::uint64_t volume = 0, number = 0, modified = 0, links = 0;
    bool sameFile(const FileStamp& other) const { return number && number == other.number && volume == other.volume; }
    friend bool operator==(const FileStamp&, const FileStamp&) = default;
};
[[nodiscard]] Result<FileStamp> fileStamp(std::string_view path);
} // namespace schuimm::fs

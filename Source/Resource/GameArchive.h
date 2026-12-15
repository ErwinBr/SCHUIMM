#pragma once

// The game archive (Milestone 5, Phase 3): a compiled game as one portable file,
// provisionally <Game>.schuimm. The game build writes it (encodeGameArchive) from the same files
// it publishes as a directory; the runtime mounts it with AssetLocator::openArchive and reads
// entries on demand. Layout and checks: Documentation/Architecture/ResourceFormats.md, "Game
// archive".
//
//   header (64 bytes) | entry data, back to back, in index order | index
//
// Entries are stored uncompressed and keyed by AssetPath, sorted by byte order; each has its
// offset, size and CRC-32. Writing is deterministic: the same files give the same bytes on every
// platform.

#include "Core/Common/Error.h"
#include "Resource/AssetPath.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm {

inline constexpr std::uint16_t gameArchiveFormatMajor = 1;
inline constexpr std::uint16_t gameArchiveFormatMinor = 0;
inline constexpr std::size_t gameArchiveHeaderSize = 64;
// Far above any game, low enough to bound a damaged file's allocations.
inline constexpr std::size_t maxGameArchiveEntries = 1u << 20;
inline constexpr std::uint64_t maxGameArchiveIndexBytes = 256ull << 20;

struct GameArchiveEntry {
    AssetPath path;
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    std::uint32_t crc = 0;
};

// A validated archive's index: immutable, shared by the locators that mount it.
class GameArchiveIndex {
public:
    GameArchiveIndex(std::string file, std::vector<GameArchiveEntry> entries)
        : file_(std::move(file))
        , entries_(std::move(entries))
    {
    }
    [[nodiscard]] const std::string& file() const noexcept { return file_; }
    [[nodiscard]] std::span<const GameArchiveEntry> entries() const noexcept { return entries_; }
    // nullptr when the archive has no such entry.
    [[nodiscard]] const GameArchiveEntry* find(const AssetPath& path) const noexcept;

private:
    std::string file_;
    std::vector<GameArchiveEntry> entries_; // Sorted by path.
};

// Reads and validates the header and index of the archive `file` (absolute): magic, version
// (another major or a newer minor is Unsupported, with a rebuild hint), flags, reserved bytes,
// header and index CRC-32, the stated size against the file's (a shorter file is truncated),
// the index range and count, every path (valid, strictly increasing) and the entries' ranges
// (back to back from the header to the index, so each lies inside the file and none overlap).
// Errors name the file; InvalidData for a damaged archive.
[[nodiscard]] Result<std::shared_ptr<const GameArchiveIndex>> openGameArchive(std::string_view file);

// One entry's bytes, read from the file and checked against its CRC-32 (InvalidData naming the
// archive and the entry on a mismatch or a short read).
[[nodiscard]] Result<std::vector<std::byte>> readGameArchiveEntry(const GameArchiveIndex& archive,
                                                                  const GameArchiveEntry& entry);

struct GameArchiveInput {
    AssetPath path;
    std::span<const std::byte> bytes;
};

// The archive holding `files`, which must be sorted by path without duplicates
// (InvalidArgument otherwise). Deterministic.
[[nodiscard]] Result<std::vector<std::byte>> encodeGameArchive(std::span<const GameArchiveInput> files);

} // namespace schuimm

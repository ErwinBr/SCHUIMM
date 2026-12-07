#pragma once

// The save file container (Documentation/Architecture/SaveFiles.md, "Save container"): a fixed
// header, the metadata, an optional PNG thumbnail and the compressed snapshot encoding, each
// section with its own CRC-32. Pure functions over bytes: no files, no live game.
//
// Reading is layered so a catalogue never touches the snapshot: readSaveHeader needs the first
// saveHeaderSize bytes and the file size; the metadata, the thumbnail and the snapshot are then
// read from their own sections. Every function treats its input as untrusted.

#include "Adventure/SessionSnapshot.h"
#include "Core/Common/Error.h"
#include "Core/Image/Image.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::adventure {

inline constexpr std::uint16_t saveContainerVersion = 1;
inline constexpr std::size_t saveHeaderSize = 96;
inline constexpr std::size_t maxSaveIdLength = 64;
inline constexpr std::size_t maxSaveNameBytes = 256;           // UTF-8 bytes of a display name.
inline constexpr std::size_t maxSaveErrorBytes = 1024;         // UTF-8 bytes of a get_save_error() text.
inline constexpr std::uint64_t maxSaveMetadataBytes = 64u << 10;
inline constexpr std::uint64_t maxSaveThumbnailBytes = 16u << 20;
inline constexpr std::uint64_t maxSaveSnapshotBytes = 768ull << 20; // Encoded, before or after compression.

enum class SaveCompression : std::uint8_t { Stored = 0, Deflate = 1 };

// Whether `id` is a save identifier: 1 to 64 of a-z, 0-9, '_' and '-', and not a name Windows
// reserves (con, prn, aux, nul, com1-com9, lpt1-lpt9) on any platform.
[[nodiscard]] bool isValidSaveId(std::string_view id) noexcept;

struct SaveMetadata {
    std::string id;
    std::string name;                     // The display name (UTF-8).
    std::int64_t timestampNanoseconds = 0; // UTC, since the Unix epoch.
    std::int64_t playtimeNanoseconds = 0;
    SnapshotCompatibility compatibility;
};

struct SaveSection {
    std::uint64_t offset = 0;
    std::uint64_t length = 0;
    std::uint32_t crc = 0; // CRC-32 of the section's bytes as stored.
};

struct SaveHeader {
    std::uint16_t containerVersion = saveContainerVersion;
    std::uint32_t encodingVersion = 0;
    std::uint32_t schemaVersion = 0;
    SaveCompression compression = SaveCompression::Deflate;
    bool hasThumbnail = false;
    SaveSection metadata;
    SaveSection thumbnail; // All zero when there is none.
    SaveSection snapshot;  // The stored (compressed) bytes.
    std::uint64_t snapshotSize = 0; // The encoding's size after decompression.
};

// The whole file. `thumbnailPng` empty: no thumbnail. A successful write is always a container
// the structural readers accept: a snapshot DEFLATE cannot shrink is stored uncompressed, every
// section is held to the reader's limits (a thumbnail of 1 to maxThumbnailSize pixels a side),
// and the finished header and metadata are read back before the bytes are returned. Errors:
// InvalidArgument for what cannot be stored (an invalid id, a long or malformed name, a
// thumbnail or snapshot over the limits), IoFailure when compression fails, InvalidState if the
// result would not read back (a bug).
[[nodiscard]] Result<std::vector<std::byte>> writeSaveContainer(const SaveMetadata& metadata, std::span<const std::byte> thumbnailPng,
                                                                const SessionSnapshot& snapshot,
                                                                SaveCompression compression = SaveCompression::Deflate);

// The snapshot encoding and schema versions of `header`: Incompatible when this build cannot
// decode the snapshot. Cheap; readSaveSnapshot calls it first.
[[nodiscard]] Status checkSaveVersions(const SaveHeader& header);

// The header from the file's first saveHeaderSize bytes, checked against the file's size:
// InvalidData when it is damaged or its sections do not fit the file, Incompatible when it was
// written by another container version. The snapshot encoding and schema versions are checked by
// readSaveSnapshot only, so saves made by other builds still list with their metadata.
[[nodiscard]] Result<SaveHeader> readSaveHeader(std::span<const std::byte> headerBytes, std::uint64_t fileSize);

// One section's bytes (exactly header.<section>.length of them).
[[nodiscard]] Result<SaveMetadata> readSaveMetadata(const SaveHeader& header, std::span<const std::byte> section);
// NotFound without a thumbnail; InvalidData when it is damaged or too large.
[[nodiscard]] Result<Image> readSaveThumbnail(const SaveHeader& header, std::span<const std::byte> section);
// The decompressed, decoded snapshot; Incompatible for another encoding or schema version,
// InvalidData when the payload is damaged or does not match the metadata's compatibility record. Not validated against a game: GameSession does that.
[[nodiscard]] Result<SessionSnapshot> readSaveSnapshot(const SaveHeader& header, std::span<const std::byte> section,
                                                       const SaveMetadata& metadata);

// The same over a whole file in memory.
[[nodiscard]] Result<SaveMetadata> readSaveMetadata(std::span<const std::byte> file);
[[nodiscard]] Result<Image> readSaveThumbnail(std::span<const std::byte> file);
[[nodiscard]] Result<SessionSnapshot> readSaveSnapshot(std::span<const std::byte> file);

// DEFLATE (zlib format) of `data`, and back with at most `expectedSize` bytes of output that
// must be exactly reached at the end of the stream, with no input left over.
[[nodiscard]] Result<std::vector<std::byte>> deflateBytes(std::span<const std::byte> data);
[[nodiscard]] Result<std::vector<std::byte>> inflateBytes(std::span<const std::byte> data, std::uint64_t expectedSize);

// The snapshot section of an encoding: DEFLATE when asked for and it makes the bytes smaller,
// otherwise the encoding itself (Stored), so the section is never larger than the encoding.
struct StoredSnapshot {
    SaveCompression compression = SaveCompression::Stored;
    std::vector<std::byte> bytes;
};
[[nodiscard]] Result<StoredSnapshot> storeSnapshot(std::span<const std::byte> encoded, SaveCompression compression);

} // namespace schuimm::adventure

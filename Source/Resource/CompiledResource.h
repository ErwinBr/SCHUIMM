#pragma once

// The container shared by the generated binary resources of the game build (compiled clips,
// rooms, interfaces, ...; ResourceFormats.md, "Generated binary formats"): a 32-byte header,
// then the format's body.
//
//   magic          4 bytes, the format's own ("SCKC", "SCRM", ...)
//   major, minor   u16 each: another major, or a newer minor than the engine reads, is
//                  Unsupported (rebuild the compiled assets)
//   flags          u32, 0
//   file size      u32, the whole file
//   CRC-32         u32 of bytes 32..end (Core/Common/Crc32.h)
//   reserved       12 bytes, 0
//
// All integers little-endian. The writer is deterministic: equal bodies give equal files.

#include "Core/Common/BinaryIO.h"
#include "Core/Common/Error.h"
#include "Resource/AssetPath.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace schuimm {

inline constexpr std::size_t compiledResourceHeaderSize = 32;

struct CompiledFormat {
    std::array<char, 4> magic;
    std::uint16_t major;
    std::uint16_t minor;
    std::uint64_t maxBytes;  // The largest file the reader accepts.
    std::string_view what;   // In messages: "compiled clip", "compiled room", ...
};

// Writes the header with a zero size and checksum; the body follows in `out`.
void beginCompiledResource(ByteWriter& out, const CompiledFormat& format);
// Patches the size and checksum of what beginCompiledResource started and returns the file.
[[nodiscard]] std::vector<std::byte> finishCompiledResource(ByteWriter&& out);

// Checks the header (magic, version, flags, size, reserved bytes, checksum) and returns the body.
// Errors: "<sourceName>: <what>: <reason>", InvalidData for a damaged or foreign file and
// Unsupported for another format version.
[[nodiscard]] Result<std::span<const std::byte>> openCompiledResource(std::span<const std::byte> data,
                                                                      const CompiledFormat& format,
                                                                      std::string_view sourceName);

// The compiled file of an authored resource: `source` with `authoredSuffix` replaced by
// `compiledSuffix` ("Actors/Puppet/walk.clip.json" -> "Actors/Puppet/walk.clipb").
// InvalidArgument "'<source>' is not <kind> (*<authoredSuffix>)" for another file.
[[nodiscard]] Result<AssetPath> compiledResourcePath(const AssetPath& source, std::string_view authoredSuffix,
                                                     std::string_view compiledSuffix, std::string_view kind);

} // namespace schuimm

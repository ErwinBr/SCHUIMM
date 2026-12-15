#include "Resource/GameArchive.h"

#include "Core/Common/BinaryIO.h"
#include "Core/Common/Crc32.h"
#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"

#include <algorithm>
#include <array>

namespace schuimm {

namespace {

constexpr std::array<std::byte, 4> magic{std::byte{'S'}, std::byte{'C'}, std::byte{'G'}, std::byte{'A'}};
constexpr std::size_t headerCrcOffset = 44; // The header CRC covers bytes 0 .. 43.

void put32(std::vector<std::byte>& out, std::size_t at, std::uint32_t value)
{
    for (int i = 0; i < 4; ++i) out[at + i] = static_cast<std::byte>((value >> (8 * i)) & 0xFFu);
}

void put64(std::vector<std::byte>& out, std::size_t at, std::uint64_t value)
{
    for (int i = 0; i < 8; ++i) out[at + i] = static_cast<std::byte>((value >> (8 * i)) & 0xFFu);
}

} // namespace

const GameArchiveEntry* GameArchiveIndex::find(const AssetPath& path) const noexcept
{
    const auto found = std::lower_bound(entries_.begin(), entries_.end(), path,
                                        [](const GameArchiveEntry& entry, const AssetPath& p) { return entry.path < p; });
    return found != entries_.end() && found->path == path ? &*found : nullptr;
}

Result<std::shared_ptr<const GameArchiveIndex>> openGameArchive(std::string_view file)
{
    if (!path::isAbsolute(file)) {
        return makeError(ErrorCode::InvalidArgument,
                         concat("game file '", file, "' is not an absolute path; the current working directory is never used"));
    }
    const std::string name(file);
    const auto damaged = [&](std::string_view reason) {
        return makeError(ErrorCode::InvalidData, concat("game file '", name, "': ", reason));
    };
    auto info = fs::fileInfo(name);
    if (!info) return makeError(info.error().code, concat("game file '", name, "' cannot be opened: ", info.error().message));
    if (info->type != fs::FileType::Regular) return makeError(ErrorCode::InvalidArgument, concat("game file '", name, "' is not a file"));
    auto header = fs::readFileRange(name, 0, gameArchiveHeaderSize);
    if (!header) return makeError(header.error().code, concat("game file '", name, "' cannot be read: ", header.error().message));
    if (header->size() < magic.size() || !std::equal(magic.begin(), magic.end(), header->begin())) {
        return damaged("not a SCHUIMM game archive");
    }
    if (header->size() < gameArchiveHeaderSize) {
        return damaged(concat("is truncated: ", info->size, " bytes, shorter than the ", gameArchiveHeaderSize, "-byte header"));
    }
    ByteReader in(*header);
    std::uint32_t magicWord = 0;
    (void)in.u32(magicWord); // Checked above.
    std::uint16_t major = 0, minor = 0;
    std::uint32_t flags = 0, reserved = 0, indexCrc = 0, headerCrc = 0;
    std::uint64_t fileSize = 0, indexOffset = 0, indexSize = 0;
    (void)in.u16(major);
    (void)in.u16(minor);
    (void)in.u32(flags);
    (void)in.u32(reserved);
    (void)in.u64(fileSize);
    (void)in.u64(indexOffset);
    (void)in.u64(indexSize);
    (void)in.u32(indexCrc);
    (void)in.u32(headerCrc);
    if (major != gameArchiveFormatMajor || minor > gameArchiveFormatMinor) {
        return makeError(ErrorCode::Unsupported,
                         concat("game file '", name, "': game archive version ", major, ".", minor,
                                " is not supported (this engine reads ", gameArchiveFormatMajor, ".", gameArchiveFormatMinor,
                                "); build the game again"));
    }
    if (crc32(std::span<const std::byte>(*header).first(headerCrcOffset)) != headerCrc) {
        return damaged("the header is damaged (checksum mismatch)");
    }
    if (flags != 0 || reserved != 0 ||
        std::any_of(header->begin() + 48, header->end(), [](std::byte b) { return b != std::byte{0}; })) {
        return damaged("unknown flags or reserved bytes set");
    }
    if (fileSize != info->size) {
        if (info->size < fileSize) {
            return damaged(concat("is truncated: the header says ", fileSize, " bytes, the file has ", info->size));
        }
        return damaged(concat("has ", info->size - fileSize, " bytes after its stated end (", fileSize, " bytes)"));
    }
    if (indexOffset < gameArchiveHeaderSize || indexOffset > fileSize || indexSize != fileSize - indexOffset ||
        indexSize > maxGameArchiveIndexBytes) {
        return damaged(concat("the index (", indexSize, " bytes at ", indexOffset, ") does not end the file"));
    }
    auto index = fs::readFileRange(name, indexOffset, indexSize);
    if (!index) return makeError(index.error().code, concat("game file '", name, "' cannot be read: ", index.error().message));
    if (index->size() != indexSize) return damaged("is truncated: the index is shorter than stated");
    if (crc32(*index) != indexCrc) return damaged("the index is damaged (checksum mismatch)");

    ByteReader entries(*index, indexOffset);
    std::uint32_t count = 0;
    if (!entries.u32(count)) return damaged("the index is empty");
    if (count > maxGameArchiveEntries) return damaged(concat(count, " entries exceed the limit of ", maxGameArchiveEntries));
    if (!entries.plausibleCount(count, 24)) return damaged(concat("the index cannot hold ", count, " entries"));
    std::vector<GameArchiveEntry> out;
    out.reserve(count);
    std::uint64_t next = gameArchiveHeaderSize;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::string text;
        std::uint64_t offset = 0, size = 0;
        std::uint32_t crc = 0;
        if (!entries.string(text, 4096) || !entries.u64(offset) || !entries.u64(size) || !entries.u32(crc)) {
            return damaged(concat("index entry ", i, " is incomplete"));
        }
        auto parsed = AssetPath::parse(text);
        if (!parsed) return damaged(concat("index entry ", i, ": ", parsed.error().message));
        GameArchiveEntry entry{std::move(*parsed), offset, size, crc};
        if (!out.empty() && !(out.back().path < entry.path)) {
            return damaged(concat("index entry ", i, " ('", entry.path.view(), "') is out of order or repeated"));
        }
        if (entry.offset != next || entry.size > indexOffset - entry.offset) {
            return damaged(concat("index entry ", i, " ('", entry.path.view(), "'): bytes ", entry.offset, " + ", entry.size,
                                  " do not follow the previous entry inside the data"));
        }
        next = entry.offset + entry.size;
        out.push_back(std::move(entry));
    }
    if (!entries.atEnd()) return damaged("the index has trailing bytes");
    if (next != indexOffset) return damaged(concat("the data ends at ", next, ", not at the index (", indexOffset, ")"));
    return std::make_shared<const GameArchiveIndex>(name, std::move(out));
}

Result<std::vector<std::byte>> readGameArchiveEntry(const GameArchiveIndex& archive, const GameArchiveEntry& entry)
{
    auto bytes = fs::readFileRange(archive.file(), entry.offset, entry.size);
    if (!bytes) return std::unexpected(bytes.error());
    if (bytes->size() != entry.size) {
        return makeError(ErrorCode::InvalidData,
                         concat("game file '", archive.file(), "': entry '", entry.path.view(), "' is truncated"));
    }
    if (crc32(*bytes) != entry.crc) {
        return makeError(ErrorCode::InvalidData,
                         concat("game file '", archive.file(), "': entry '", entry.path.view(), "' is damaged (checksum mismatch)"));
    }
    return bytes;
}

Result<std::vector<std::byte>> encodeGameArchive(std::span<const GameArchiveInput> files)
{
    if (files.size() > maxGameArchiveEntries) {
        return makeError(ErrorCode::InvalidArgument, concat(files.size(), " files exceed the archive limit of ", maxGameArchiveEntries));
    }
    ByteWriter index;
    index.u32(static_cast<std::uint32_t>(files.size()));
    std::uint64_t offset = gameArchiveHeaderSize;
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (i > 0 && !(files[i - 1].path < files[i].path)) {
            return makeError(ErrorCode::InvalidArgument,
                             concat("archive files are not sorted without duplicates at '", files[i].path.view(), "'"));
        }
        index.string(files[i].path.view());
        index.u64(offset);
        index.u64(files[i].bytes.size());
        index.u32(crc32(files[i].bytes));
        offset += files[i].bytes.size();
    }
    std::vector<std::byte> indexBytes = index.take();
    std::vector<std::byte> out(gameArchiveHeaderSize);
    out.reserve(offset + indexBytes.size());
    for (const GameArchiveInput& file : files) out.insert(out.end(), file.bytes.begin(), file.bytes.end());
    out.insert(out.end(), indexBytes.begin(), indexBytes.end());
    std::copy(magic.begin(), magic.end(), out.begin());
    out[4] = static_cast<std::byte>(gameArchiveFormatMajor & 0xFFu);
    out[5] = static_cast<std::byte>(gameArchiveFormatMajor >> 8);
    out[6] = static_cast<std::byte>(gameArchiveFormatMinor & 0xFFu);
    out[7] = static_cast<std::byte>(gameArchiveFormatMinor >> 8);
    put64(out, 16, out.size());
    put64(out, 24, offset);
    put64(out, 32, indexBytes.size());
    put32(out, 40, crc32(indexBytes));
    put32(out, headerCrcOffset, crc32(std::span<const std::byte>(out).first(headerCrcOffset)));
    return out;
}

} // namespace schuimm

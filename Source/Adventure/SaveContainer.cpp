#include "Adventure/SaveContainer.h"

#include "Adventure/GameResource.h"
#include "Adventure/SessionSnapshotCodec.h"
#include "Core/Common/BinaryIO.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Text/Utf8.h"
#include "Resource/Image/ImageDecoder.h"
#include "Script/Bytecode/Crc32.h"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <limits>

namespace schuimm::adventure {

namespace {

constexpr std::array<char, 8> magic{'S', 'C', 'H', 'U', 'I', 'M', 'M', 'S'};
constexpr std::uint8_t flagThumbnail = 1;
constexpr std::size_t inflateChunk = 1u << 20;

std::unexpected<Error> damaged(std::string_view message) { return makeError(ErrorCode::InvalidData, concat("save file damaged: ", message)); }

std::uint32_t crcOf(std::span<const std::byte> bytes) { return script::crc32(bytes); }

bool fitsAfter(std::uint64_t offset, std::uint64_t length, std::uint64_t fileSize) noexcept
{
    return offset <= fileSize && length <= fileSize - offset;
}

std::vector<std::byte> encodeMetadata(const SaveMetadata& metadata)
{
    ByteWriter out;
    out.string(metadata.id);
    out.string(metadata.name);
    out.i64(metadata.timestampNanoseconds);
    out.i64(metadata.playtimeNanoseconds);
    encodeCompatibility(out, metadata.compatibility);
    return out.take();
}

} // namespace

bool isValidSaveId(std::string_view id) noexcept
{
    if (id.empty() || id.size() > maxSaveIdLength) return false;
    for (const char ch : id) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
        if (!ok) return false;
    }
    for (const std::string_view reserved : {"con", "prn", "aux", "nul"}) {
        if (id == reserved) return false;
    }
    if (id.size() == 4 && (id.starts_with("com") || id.starts_with("lpt")) && id[3] >= '1' && id[3] <= '9') return false;
    return true;
}

// --- compression -------------------------------------------------------------------------------------

Result<std::vector<std::byte>> deflateBytes(std::span<const std::byte> data)
{
    if constexpr (sizeof(std::size_t) > sizeof(uLong)) { // 64-bit Windows: uLong is 32 bits.
        if (data.size() > std::numeric_limits<uLong>::max()) return makeError(ErrorCode::InvalidArgument, "too much data to compress");
    }
    std::vector<std::byte> out(compressBound(static_cast<uLong>(data.size())));
    uLongf size = static_cast<uLongf>(out.size());
    const int result = compress2(reinterpret_cast<Bytef*>(out.data()), &size, reinterpret_cast<const Bytef*>(data.data()),
                                 static_cast<uLong>(data.size()), Z_DEFAULT_COMPRESSION);
    if (result != Z_OK) return makeError(ErrorCode::IoFailure, concat("compressing the snapshot failed (zlib ", result, ")"));
    out.resize(size);
    return out;
}

Result<StoredSnapshot> storeSnapshot(std::span<const std::byte> encoded, SaveCompression compression)
{
    if (compression == SaveCompression::Deflate) {
        auto compressed = deflateBytes(encoded);
        if (!compressed) return std::unexpected(compressed.error());
        // Incompressible bytes only grow under DEFLATE (and could pass the reader's limit).
        if (compressed->size() < encoded.size()) return StoredSnapshot{SaveCompression::Deflate, std::move(*compressed)};
    }
    return StoredSnapshot{SaveCompression::Stored, std::vector<std::byte>(encoded.begin(), encoded.end())};
}

Result<std::vector<std::byte>> inflateBytes(std::span<const std::byte> data, std::uint64_t expectedSize)
{
    if (expectedSize > maxSaveSnapshotBytes) return damaged("the snapshot is larger than any save may be");
    z_stream stream{};
    if (inflateInit(&stream) != Z_OK) return makeError(ErrorCode::IoFailure, "the decompressor could not start");
    std::vector<std::byte> out;
    // The output grows as the stream really produces it, never past `expectedSize`: a declared
    // size alone allocates nothing.
    std::size_t consumed = 0;
    std::byte extra{}; // The one-byte probe past the declared size; outlives each inflate call.
    int result = Z_OK;
    while (result != Z_STREAM_END) {
        const bool probing = out.size() >= expectedSize;
        if (probing) {
            // Room for one more byte only: a stream that produces it is longer than declared.
            stream.next_out = reinterpret_cast<Bytef*>(&extra);
            stream.avail_out = 1;
        } else {
            const std::size_t grow = static_cast<std::size_t>(std::min<std::uint64_t>(inflateChunk, expectedSize - out.size()));
            const std::size_t at = out.size();
            out.resize(at + grow);
            stream.next_out = reinterpret_cast<Bytef*>(out.data() + at);
            stream.avail_out = static_cast<uInt>(grow);
        }
        const std::size_t room = stream.avail_out;
        const std::size_t input = std::min<std::size_t>(data.size() - consumed, std::numeric_limits<uInt>::max());
        stream.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(data.data() + consumed));
        stream.avail_in = static_cast<uInt>(input);
        result = inflate(&stream, Z_NO_FLUSH);
        consumed += input - stream.avail_in;
        const std::size_t produced = room - stream.avail_out;
        if (!probing) out.resize(out.size() - room + produced);
        if (probing && produced > 0) {
            inflateEnd(&stream);
            return damaged("the snapshot decompresses to more than its declared size");
        }
        if (result == Z_STREAM_END) break;
        if (result != Z_OK && result != Z_BUF_ERROR) {
            inflateEnd(&stream);
            return damaged("the compressed snapshot is corrupt");
        }
        if (produced == 0 && consumed == data.size()) {
            inflateEnd(&stream);
            return damaged("the compressed snapshot is truncated");
        }
    }
    inflateEnd(&stream);
    if (consumed != data.size()) return damaged("unexpected data after the compressed snapshot");
    if (out.size() != expectedSize) return damaged("the snapshot decompresses to fewer bytes than declared");
    return out;
}

// --- writing -----------------------------------------------------------------------------------------

Result<std::vector<std::byte>> writeSaveContainer(const SaveMetadata& metadata, std::span<const std::byte> thumbnailPng,
                                                  const SessionSnapshot& snapshot, SaveCompression compression)
{
    if (!isValidSaveId(metadata.id)) return makeError(ErrorCode::InvalidArgument, concat("'", metadata.id, "' is not a save identifier"));
    if (metadata.name.size() > maxSaveNameBytes || !utf8::isValid(metadata.name)) {
        return makeError(ErrorCode::InvalidArgument, concat("a save name must be valid UTF-8 of at most ", maxSaveNameBytes, " bytes"));
    }
    if (metadata.playtimeNanoseconds < 0) return makeError(ErrorCode::InvalidArgument, "a negative playtime");
    if (!(metadata.compatibility == snapshot.compatibility)) {
        return makeError(ErrorCode::InvalidArgument, "the metadata's compatibility differs from the snapshot's");
    }
    if (thumbnailPng.size() > maxSaveThumbnailBytes) return makeError(ErrorCode::InvalidArgument, "the thumbnail is too large");
    if (!thumbnailPng.empty()) {
        // The reader's limits: a thumbnail it would refuse is not written.
        auto info = readImageInfo(thumbnailPng, "save thumbnail");
        if (!info) return makeError(ErrorCode::InvalidArgument, concat("the thumbnail: ", info.error().message));
        if (info->size.width < 1 || info->size.height < 1 || info->size.width > maxThumbnailSize || info->size.height > maxThumbnailSize) {
            return makeError(ErrorCode::InvalidArgument, concat("the thumbnail is ", info->size.width, " x ", info->size.height,
                                                                " pixels: at most ", maxThumbnailSize, " x ", maxThumbnailSize));
        }
    }
    const std::vector<std::byte> meta = encodeMetadata(metadata);
    if (meta.size() > maxSaveMetadataBytes) return makeError(ErrorCode::InvalidArgument, "the save metadata is too large");
    const std::vector<std::byte> encoded = encodeSessionSnapshot(snapshot);
    if (encoded.size() > maxSaveSnapshotBytes) return makeError(ErrorCode::InvalidArgument, "the snapshot is too large to save");
    auto section = storeSnapshot(encoded, compression);
    if (!section) return std::unexpected(section.error());
    compression = section->compression;
    const std::vector<std::byte>& stored = section->bytes;
    if (stored.size() > maxSaveSnapshotBytes) return makeError(ErrorCode::InvalidArgument, "the snapshot is too large to save");

    const std::uint64_t metadataOffset = saveHeaderSize;
    const std::uint64_t thumbnailOffset = thumbnailPng.empty() ? 0 : metadataOffset + meta.size();
    const std::uint64_t snapshotOffset = metadataOffset + meta.size() + thumbnailPng.size();
    ByteWriter out;
    for (const char ch : magic) out.u8(static_cast<std::uint8_t>(ch));
    out.u16(saveContainerVersion);
    out.u16(static_cast<std::uint16_t>(saveHeaderSize));
    out.u32(snapshotEncodingVersion);
    out.u32(snapshot.compatibility.schemaVersion);
    out.u8(static_cast<std::uint8_t>(compression));
    out.u8(thumbnailPng.empty() ? 0 : flagThumbnail);
    out.u16(0);
    out.u64(metadataOffset);
    out.u64(meta.size());
    out.u64(thumbnailOffset);
    out.u64(thumbnailPng.size());
    out.u64(snapshotOffset);
    out.u64(stored.size());
    out.u64(encoded.size());
    out.u32(crcOf(meta));
    out.u32(thumbnailPng.empty() ? 0 : crcOf(thumbnailPng));
    out.u32(crcOf(stored));
    out.u32(crcOf(std::span(out.data()).first(saveHeaderSize - 4)));
    out.bytes(meta);
    out.bytes(thumbnailPng);
    out.bytes(stored);
    std::vector<std::byte> file = out.take();

    // A container this writer produces is one its structural reader accepts (the snapshot itself
    // is not inflated again: it is the encoding just made, or its DEFLATE stream).
    auto header = readSaveHeader(file, file.size());
    if (!header) return makeError(ErrorCode::InvalidState, concat("the save would not be readable: ", header.error().message));
    auto check = readSaveMetadata(*header, std::span<const std::byte>(file).subspan(static_cast<std::size_t>(header->metadata.offset),
                                                                                    static_cast<std::size_t>(header->metadata.length)));
    if (!check) return makeError(ErrorCode::InvalidState, concat("the save would not be readable: ", check.error().message));
    return file;
}

// --- reading -----------------------------------------------------------------------------------------

Result<SaveHeader> readSaveHeader(std::span<const std::byte> headerBytes, std::uint64_t fileSize)
{
    if (headerBytes.size() < saveHeaderSize || fileSize < saveHeaderSize) return damaged("shorter than a save file header");
    headerBytes = headerBytes.first(saveHeaderSize);
    for (std::size_t i = 0; i < magic.size(); ++i) {
        if (headerBytes[i] != static_cast<std::byte>(magic[i])) return makeError(ErrorCode::InvalidData, "not a SCHUIMM save file");
    }
    ByteReader in(headerBytes.subspan(magic.size()), magic.size());
    SaveHeader header;
    std::uint16_t headerSize = 0;
    std::uint8_t compression = 0;
    std::uint8_t flags = 0;
    std::uint16_t reserved = 0;
    std::uint32_t headerCrc = 0;
    // The fixed layout always reads completely: the span holds all saveHeaderSize bytes.
    (void)(in.u16(header.containerVersion) && in.u16(headerSize) && in.u32(header.encodingVersion) && in.u32(header.schemaVersion) &&
           in.u8(compression) && in.u8(flags) && in.u16(reserved) && in.u64(header.metadata.offset) && in.u64(header.metadata.length) &&
           in.u64(header.thumbnail.offset) && in.u64(header.thumbnail.length) && in.u64(header.snapshot.offset) &&
           in.u64(header.snapshot.length) && in.u64(header.snapshotSize) && in.u32(header.metadata.crc) && in.u32(header.thumbnail.crc) &&
           in.u32(header.snapshot.crc) && in.u32(headerCrc));
    if (header.containerVersion != saveContainerVersion) {
        return makeError(ErrorCode::Incompatible, concat("save file container version ", header.containerVersion, " is not supported"));
    }
    if (headerSize != saveHeaderSize || crcOf(headerBytes.first(saveHeaderSize - 4)) != headerCrc) return damaged("the header");
    if (compression > static_cast<std::uint8_t>(SaveCompression::Deflate)) return damaged("an unknown compression method");
    header.compression = static_cast<SaveCompression>(compression);
    if ((flags & ~flagThumbnail) != 0 || reserved != 0) return damaged("unknown header flags");
    header.hasThumbnail = (flags & flagThumbnail) != 0;

    // Sections in a fixed order, back to back: metadata, thumbnail (if any), snapshot, end of file.
    const SaveSection& meta = header.metadata;
    if (meta.offset != saveHeaderSize || meta.length == 0 || meta.length > maxSaveMetadataBytes || !fitsAfter(meta.offset, meta.length, fileSize)) {
        return damaged("the metadata section");
    }
    std::uint64_t next = meta.offset + meta.length;
    const SaveSection& thumb = header.thumbnail;
    if (header.hasThumbnail) {
        if (thumb.offset != next || thumb.length == 0 || thumb.length > maxSaveThumbnailBytes || !fitsAfter(thumb.offset, thumb.length, fileSize)) {
            return damaged("the thumbnail section");
        }
        next = thumb.offset + thumb.length;
    } else if (thumb.offset != 0 || thumb.length != 0 || thumb.crc != 0) {
        return damaged("a thumbnail section without the thumbnail flag");
    }
    const SaveSection& snapshot = header.snapshot;
    if (snapshot.offset != next || snapshot.length == 0 || snapshot.length > maxSaveSnapshotBytes ||
        !fitsAfter(snapshot.offset, snapshot.length, fileSize) || snapshot.offset + snapshot.length != fileSize) {
        return damaged("the snapshot section");
    }
    if (header.snapshotSize == 0 || header.snapshotSize > maxSaveSnapshotBytes ||
        (header.compression == SaveCompression::Stored && header.snapshotSize != snapshot.length)) {
        return damaged("the snapshot size");
    }
    return header;
}

Result<SaveMetadata> readSaveMetadata(const SaveHeader& header, std::span<const std::byte> section)
{
    if (section.size() != header.metadata.length) return damaged("the metadata section is truncated");
    if (crcOf(section) != header.metadata.crc) return damaged("the metadata checksum");
    script::snapshot::SnapshotDecoder in(section, maxSaveMetadataBytes);
    SaveMetadata metadata;
    const bool ok = in.string(metadata.id, "the save id") && in.string(metadata.name, "the save name") &&
                    in.i64(metadata.timestampNanoseconds, "the save time") && in.i64(metadata.playtimeNanoseconds, "the playtime") &&
                    decodeCompatibility(in, metadata.compatibility) && in.finish();
    if (!ok) return damaged(concat("the metadata: ", in.error().message));
    if (!isValidSaveId(metadata.id) || metadata.name.size() > maxSaveNameBytes || metadata.playtimeNanoseconds < 0) {
        return damaged("the metadata values");
    }
    return metadata;
}

Result<Image> readSaveThumbnail(const SaveHeader& header, std::span<const std::byte> section)
{
    if (!header.hasThumbnail) return makeError(ErrorCode::NotFound, "the save has no thumbnail");
    if (section.size() != header.thumbnail.length) return damaged("the thumbnail section is truncated");
    if (crcOf(section) != header.thumbnail.crc) return damaged("the thumbnail checksum");
    // The size first, from the PNG header: nothing large is decoded for a damaged one.
    auto info = readImageInfo(section, "save thumbnail");
    if (!info) return damaged(concat("the thumbnail: ", info.error().message));
    if (info->size.width < 1 || info->size.height < 1 || info->size.width > maxThumbnailSize || info->size.height > maxThumbnailSize) {
        return damaged(concat("a thumbnail of ", info->size.width, " x ", info->size.height, " pixels"));
    }
    auto image = decodeImage(section, "save thumbnail");
    if (!image) return damaged(concat("the thumbnail: ", image.error().message));
    return image;
}

Status checkSaveVersions(const SaveHeader& header)
{
    // Checked here, not with the header: a catalogue still lists saves made by other builds.
    if (header.encodingVersion != snapshotEncodingVersion) {
        return makeError(ErrorCode::Incompatible, concat("save file snapshot encoding ", header.encodingVersion, " is not supported"));
    }
    if (header.schemaVersion != snapshotSchemaVersion) {
        return makeError(ErrorCode::Incompatible, concat("save file snapshot schema ", header.schemaVersion, " is not supported"));
    }
    return {};
}

Result<SessionSnapshot> readSaveSnapshot(const SaveHeader& header, std::span<const std::byte> section, const SaveMetadata& metadata)
{
    if (auto versions = checkSaveVersions(header); !versions) return std::unexpected(versions.error());
    if (section.size() != header.snapshot.length) return damaged("the snapshot section is truncated");
    if (crcOf(section) != header.snapshot.crc) return damaged("the snapshot checksum");
    std::vector<std::byte> inflated;
    std::span<const std::byte> encoded = section;
    if (header.compression == SaveCompression::Deflate) {
        auto bytes = inflateBytes(section, header.snapshotSize);
        if (!bytes) return std::unexpected(bytes.error());
        inflated = std::move(*bytes);
        encoded = inflated;
    }
    auto snapshot = decodeSessionSnapshot(encoded);
    if (!snapshot) return damaged(snapshot.error().message);
    if (!(snapshot->compatibility == metadata.compatibility)) return damaged("the snapshot does not match its metadata");
    if (snapshot->playtimeNanoseconds != metadata.playtimeNanoseconds) return damaged("the snapshot's playtime differs from its metadata");
    return snapshot;
}

namespace {

std::span<const std::byte> sectionOf(std::span<const std::byte> file, const SaveSection& section)
{
    return file.subspan(static_cast<std::size_t>(section.offset), static_cast<std::size_t>(section.length));
}

} // namespace

Result<SaveMetadata> readSaveMetadata(std::span<const std::byte> file)
{
    auto header = readSaveHeader(file, file.size());
    if (!header) return std::unexpected(header.error());
    return readSaveMetadata(*header, sectionOf(file, header->metadata));
}

Result<Image> readSaveThumbnail(std::span<const std::byte> file)
{
    auto header = readSaveHeader(file, file.size());
    if (!header) return std::unexpected(header.error());
    return readSaveThumbnail(*header, sectionOf(file, header->thumbnail));
}

Result<SessionSnapshot> readSaveSnapshot(std::span<const std::byte> file)
{
    auto header = readSaveHeader(file, file.size());
    if (!header) return std::unexpected(header.error());
    auto metadata = readSaveMetadata(*header, sectionOf(file, header->metadata));
    if (!metadata) return std::unexpected(metadata.error());
    return readSaveSnapshot(*header, sectionOf(file, header->snapshot), *metadata);
}

} // namespace schuimm::adventure

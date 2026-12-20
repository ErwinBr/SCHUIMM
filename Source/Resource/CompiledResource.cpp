#include "Resource/CompiledResource.h"

#include "Resource/ResourceName.h"
#include "Core/Common/Crc32.h"
#include "Core/Common/StringBuilder.h"

#include <algorithm>
#include <string>
#include <utility>

namespace schuimm {

namespace {

std::uint16_t loadU16(std::span<const std::byte> data, std::size_t at)
{
    return static_cast<std::uint16_t>(static_cast<unsigned>(data[at]) | (static_cast<unsigned>(data[at + 1]) << 8));
}

std::uint32_t loadU32(std::span<const std::byte> data, std::size_t at)
{
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) value |= static_cast<std::uint32_t>(data[at + i]) << (8 * i);
    return value;
}

} // namespace

void beginCompiledResource(ByteWriter& out, const CompiledFormat& format)
{
    for (const char c : format.magic) out.u8(static_cast<std::uint8_t>(c));
    out.u16(format.major);
    out.u16(format.minor);
    out.u32(0); // Flags.
    out.u32(0); // File size, patched by finishCompiledResource.
    out.u32(0); // CRC-32, likewise.
    for (int i = 0; i < 12; ++i) out.u8(0);
}

std::vector<std::byte> finishCompiledResource(ByteWriter&& out)
{
    out.patchU32(12, static_cast<std::uint32_t>(out.size()));
    out.patchU32(16, crc32(std::span<const std::byte>(out.data()).subspan(compiledResourceHeaderSize)));
    return out.take();
}

Result<std::span<const std::byte>> openCompiledResource(std::span<const std::byte> data, const CompiledFormat& format,
                                                        std::string_view sourceName)
{
    const auto fail = [&](ErrorCode code, std::string reason) {
        return std::unexpected(Error{code, concat(sourceName, ": ", format.what, ": ", reason)});
    };
    if (data.size() < compiledResourceHeaderSize) {
        return fail(ErrorCode::InvalidData, concat("truncated header (", data.size(), " bytes)"));
    }
    if (!std::equal(format.magic.begin(), format.magic.end(), data.begin(),
                    [](char c, std::byte b) { return static_cast<std::byte>(c) == b; })) {
        return fail(ErrorCode::InvalidData, concat("not a ", format.what, " (wrong magic)"));
    }
    const std::uint16_t major = loadU16(data, 4);
    const std::uint16_t minor = loadU16(data, 6);
    if (major != format.major || minor > format.minor) {
        return fail(ErrorCode::Unsupported,
                    concat("format ", major, ".", minor, " is not supported (this engine reads ", format.major, ".0 to ",
                           format.major, ".", format.minor,
                           "); rebuild the game's compiled assets with schuimmc --game ... --compiled-assets"));
    }
    if (loadU32(data, 8) != 0) return fail(ErrorCode::InvalidData, "unknown flags");
    if (loadU32(data, 12) != data.size()) {
        return fail(ErrorCode::InvalidData,
                    concat("declared size ", loadU32(data, 12), " does not match the file size ", data.size()));
    }
    if (data.size() > format.maxBytes) return fail(ErrorCode::InvalidData, "file too large");
    for (std::size_t i = 20; i < compiledResourceHeaderSize; ++i) {
        if (data[i] != std::byte{0}) return fail(ErrorCode::InvalidData, "reserved header bytes are not zero");
    }
    const auto body = data.subspan(compiledResourceHeaderSize);
    if (crc32(body) != loadU32(data, 16)) return fail(ErrorCode::InvalidData, "checksum mismatch (the file is damaged)");
    return body;
}

Result<AssetPath> compiledResourcePath(const AssetPath& source, std::string_view authoredSuffix,
                                       std::string_view compiledSuffix, std::string_view kind)
{
    const std::string_view text = source.view();
    if (!hasResourceSuffix(text, authoredSuffix)) {
        return makeError(ErrorCode::InvalidArgument, concat("'", text, "' is not ", kind, " (*", authoredSuffix, ")"));
    }
    return AssetPath::parse(concat(text.substr(0, text.size() - authoredSuffix.size()), compiledSuffix));
}

} // namespace schuimm

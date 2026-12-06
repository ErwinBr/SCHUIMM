#include "Core/Common/BinaryIO.h"

#include "Core/Common/CheckedMath.h"
#include "Core/Text/Utf8.h"

#include <limits>

namespace schuimm {

bool ByteReader::string(std::string& out, std::size_t maxLength)
{
    std::uint32_t length = 0;
    if (!u32(length) || length > maxLength || !text(length, out)) return false;
    return utf8::isValid(out);
}

bool ByteReader::plausibleCount(std::uint64_t count, std::size_t minimumSize) const noexcept
{
    if (count > std::numeric_limits<std::size_t>::max()) return false;
    const std::optional<std::size_t> bytes = checkedMul(static_cast<std::size_t>(count), minimumSize);
    return bytes && *bytes <= remaining();
}

} // namespace schuimm

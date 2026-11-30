#include "Core/Text/ColorCode.h"

namespace schuimm {

namespace {

int hexDigit(char c) noexcept
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

} // namespace

std::optional<std::uint32_t> parseColorCode(std::string_view text) noexcept
{
    if ((text.size() != 7 && text.size() != 9) || text.front() != '#') return std::nullopt;
    std::uint32_t value = 0;
    for (std::size_t i = 1; i < text.size(); ++i) {
        const int digit = hexDigit(text[i]);
        if (digit < 0) return std::nullopt;
        value = (value << 4) | static_cast<std::uint32_t>(digit);
    }
    if (text.size() == 7) value = (value << 8) | 0xFFu;
    return value;
}

std::string formatColorCode(std::uint32_t rgba)
{
    static constexpr char digits[] = "0123456789ABCDEF";
    const bool opaque = (rgba & 0xFFu) == 0xFFu;
    std::string text = "#";
    for (int shift = 28; shift >= (opaque ? 8 : 0); shift -= 4) text += digits[(rgba >> shift) & 0xFu];
    return text;
}

} // namespace schuimm

#include "Core/Common/Identifier.h"

namespace schuimm {

bool isValidIdentifier(std::string_view text) noexcept
{
    if (text.empty()) return false;
    const auto isLetter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
    if (!isLetter(text[0])) return false;
    for (char c : text) {
        if (!isLetter(c) && !(c >= '0' && c <= '9')) return false;
    }
    return true;
}

} // namespace schuimm

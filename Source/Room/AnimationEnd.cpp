#include "Room/AnimationEnd.h"

#include "Core/Common/StringBuilder.h"

#include <algorithm>

namespace schuimm::room {

namespace {

bool isIdentifier(std::string_view text) noexcept
{
    if (text.empty()) return false;
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
    if (!letter(text.front())) return false;
    return std::all_of(text.begin(), text.end(), [&](char c) { return letter(c) || (c >= '0' && c <= '9'); });
}

} // namespace

const char* animationEndName(AnimationEnd end) noexcept
{
    return end == AnimationEnd::Release ? "release" : "hold";
}

std::optional<AnimationEnd> parseAnimationEnd(std::string_view name) noexcept
{
    if (name == "hold") return AnimationEnd::Hold;
    if (name == "release") return AnimationEnd::Release;
    return std::nullopt;
}

Status checkChannelNames(std::span<const std::string> names)
{
    if (names.size() + 1 > maxAnimationChannels) {
        return makeError(ErrorCode::InvalidData, concat("at most ", maxAnimationChannels - 1,
                                                        " channels besides base, found ", names.size()));
    }
    for (std::size_t i = 0; i < names.size(); ++i) {
        const std::string& name = names[i];
        if (!isIdentifier(name)) {
            return makeError(ErrorCode::InvalidData, concat("[", i, "]: invalid channel name '", name,
                                                            "' (letters, digits and '_' only, not starting with a digit)"));
        }
        if (name == baseChannel) {
            return makeError(ErrorCode::InvalidData, concat("[", i, "]: 'base' is always there: do not declare it"));
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (names[j] == name) {
                return makeError(ErrorCode::InvalidData, concat("[", i, "]: channel '", name, "' is declared twice"));
            }
        }
    }
    return {};
}

} // namespace schuimm::room

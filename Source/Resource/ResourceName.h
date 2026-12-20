#pragma once

#include <string_view>

namespace schuimm {
// A logical resource has a nonempty filename stem and an exact, case-sensitive suffix.
constexpr bool hasResourceSuffix(std::string_view path, std::string_view suffix) noexcept
{
    const auto name = path.substr(path.find_last_of('/') + 1);
    return name.size() > suffix.size() && name.ends_with(suffix);
}
} // namespace schuimm

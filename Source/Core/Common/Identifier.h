#pragma once

#include <string_view>

namespace schuimm {

// An authored identifier (ids, names of clips, nodes, channels, ...): ASCII letters, digits and
// '_', not starting with a digit, not empty. The JSON loaders and the compiled resource readers
// apply the same rule.
[[nodiscard]] bool isValidIdentifier(std::string_view text) noexcept;

} // namespace schuimm

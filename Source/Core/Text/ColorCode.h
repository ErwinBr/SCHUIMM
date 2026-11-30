#pragma once

// Colour codes as designers write them: "#RRGGBB" (opaque) or "#RRGGBBAA", hexadecimal digits in
// either case. Stored packed as 0xRRGGBBAA with straight alpha.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace schuimm {

[[nodiscard]] std::optional<std::uint32_t> parseColorCode(std::string_view text) noexcept;
// "#RRGGBB" for an opaque colour, "#RRGGBBAA" otherwise; upper-case digits.
[[nodiscard]] std::string formatColorCode(std::uint32_t rgba);

} // namespace schuimm

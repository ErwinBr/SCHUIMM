#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace schuimm {

// CRC-32 (IEEE 802.3, reflected polynomial 0xEDB88320), as used by zlib and PNG.
[[nodiscard]] std::uint32_t crc32(std::span<const std::byte> data, std::uint32_t previous = 0) noexcept;

} // namespace schuimm

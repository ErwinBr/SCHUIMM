#pragma once

// SHA-256 (FIPS 180-4), for deterministic content fingerprints (session snapshot compatibility,
// Snapshots.md). Not a security boundary: it identifies content, it does not authenticate it.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace schuimm {

using Sha256Digest = std::array<std::uint8_t, 32>;

class Sha256 {
public:
    Sha256() noexcept;

    void update(std::span<const std::byte> data) noexcept;
    void update(std::string_view text) noexcept;
    // Ends the hash; the object must not be updated afterwards.
    [[nodiscard]] Sha256Digest finish() noexcept;

    [[nodiscard]] static Sha256Digest of(std::span<const std::byte> data) noexcept;
    [[nodiscard]] static Sha256Digest of(std::string_view text) noexcept;

private:
    void compress(const std::uint8_t* block) noexcept;

    std::array<std::uint32_t, 8> state_{};
    std::array<std::uint8_t, 64> buffer_{};
    std::size_t buffered_ = 0;
    std::uint64_t length_ = 0; // Bytes hashed so far.
};

// Lower-case hexadecimal, 64 characters.
[[nodiscard]] std::string toHex(const Sha256Digest& digest);

} // namespace schuimm

#pragma once

// Portable unsigned 128-bit intermediate arithmetic for the few places that multiply two 64-bit
// quantities and divide again: animation playback speed (AnimationPlayer) and normalized phase
// mapping. Written with 32-bit limbs, so it is the same on MSVC, Apple Clang, Clang and GCC (no
// __int128). Every function is exact: no rounding happens except the documented floor.

#include <cstdint>

namespace schuimm::wide {

struct U128 {
    std::uint64_t high = 0;
    std::uint64_t low = 0;

    friend constexpr bool operator==(const U128&, const U128&) = default;
};

// a * b, exactly.
[[nodiscard]] constexpr U128 multiply(std::uint64_t a, std::uint64_t b) noexcept
{
    const std::uint64_t a0 = a & 0xFFFF'FFFFu, a1 = a >> 32;
    const std::uint64_t b0 = b & 0xFFFF'FFFFu, b1 = b >> 32;
    const std::uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    // Each partial product fits 64 bits; the middle sum carries at most 2 into the high word.
    const std::uint64_t middle = (p00 >> 32) + (p01 & 0xFFFF'FFFFu) + (p10 & 0xFFFF'FFFFu);
    return {p11 + (p01 >> 32) + (p10 >> 32) + (middle >> 32), (middle << 32) | (p00 & 0xFFFF'FFFFu)};
}

// value + addend, exactly (the sum of a product of two 64-bit numbers and a 64-bit number never
// exceeds 128 bits).
[[nodiscard]] constexpr U128 add(U128 value, std::uint64_t addend) noexcept
{
    const std::uint64_t low = value.low + addend;
    return {value.high + (low < value.low ? 1u : 0u), low};
}

struct Quotient {
    std::uint64_t quotient = 0;  // Saturated at UINT64_MAX when `saturated`.
    std::uint64_t remainder = 0; // Exact also when saturated.
    bool saturated = false;      // The true quotient does not fit 64 bits.
};

// floor(value / divisor) and value mod divisor; divisor must not be 0. Restoring long division,
// one bit at a time: 128 steps, constant time.
[[nodiscard]] constexpr Quotient divide(U128 value, std::uint64_t divisor) noexcept
{
    Quotient result;
    result.saturated = value.high >= divisor;
    std::uint64_t remainder = 0;
    std::uint64_t quotient = 0;
    for (int bit = 127; bit >= 0; --bit) {
        const std::uint64_t next = bit >= 64 ? (value.high >> (bit - 64)) & 1u : (value.low >> bit) & 1u;
        // remainder < divisor <= 2^64 - 1, so remainder * 2 + next may need 65 bits: track the carry.
        const bool carry = (remainder >> 63) != 0;
        remainder = (remainder << 1) | next;
        if (carry || remainder >= divisor) {
            remainder -= divisor;
            if (bit < 64) quotient |= std::uint64_t{1} << bit;
        }
    }
    result.remainder = remainder;
    result.quotient = result.saturated ? ~std::uint64_t{0} : quotient;
    return result;
}

// floor((a * b + addend) / divisor) with its remainder; divisor must not be 0.
[[nodiscard]] constexpr Quotient mulAddDiv(std::uint64_t a, std::uint64_t b, std::uint64_t addend,
                                           std::uint64_t divisor) noexcept
{
    return divide(add(multiply(a, b), addend), divisor);
}

} // namespace schuimm::wide

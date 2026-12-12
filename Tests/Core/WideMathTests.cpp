#include "TestFramework.h"

#include "Core/Common/WideMath.h"

#include <cstdint>
#include <limits>

using namespace schuimm;
using namespace schuimm::wide;

namespace {

constexpr std::uint64_t maximum = std::numeric_limits<std::uint64_t>::max();

#if defined(__SIZEOF_INT128__)
// A deterministic spread of 64-bit values: small, large, near powers of two.
std::uint64_t sample(std::uint64_t& state)
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    const unsigned bits = static_cast<unsigned>(state % 64) + 1;
    return bits == 64 ? state : state & ((std::uint64_t{1} << bits) - 1);
}
#endif

} // namespace

SCHUIMM_TEST(WideMath_MultiplyAddAndDivideKnownValues)
{
    CHECK(multiply(0, maximum) == (U128{0, 0}));
    CHECK(multiply(maximum, maximum) == (U128{maximum - 1, 1}));
    CHECK(multiply(std::uint64_t{1} << 32, std::uint64_t{1} << 32) == (U128{1, 0}));
    CHECK(add(U128{0, maximum}, 1) == (U128{1, 0}));
    const Quotient q = divide(U128{1, 0}, 3); // 2^64 / 3.
    CHECK_EQ(q.quotient, std::uint64_t{6148914691236517205});
    CHECK_EQ(q.remainder, std::uint64_t{1});
    CHECK(!q.saturated);
    const Quotient big = divide(U128{5, 7}, 5);
    CHECK(big.saturated);
    CHECK_EQ(big.quotient, maximum);
    CHECK_EQ(big.remainder, std::uint64_t{2});
    // floor((maximum * maximum + maximum) / maximum) = maximum + 1: saturated, remainder exact.
    const Quotient over = mulAddDiv(maximum, maximum, maximum, maximum);
    CHECK(over.saturated);
    CHECK_EQ(over.remainder, std::uint64_t{0});
    const Quotient fits = mulAddDiv(maximum, maximum - 1, 5, maximum);
    CHECK(!fits.saturated);
    CHECK_EQ(fits.quotient, maximum - 1);
    CHECK_EQ(fits.remainder, std::uint64_t{5});
    // A divisor above 2^63 exercises the carry of the long division.
    const Quotient carry = mulAddDiv(maximum - 3, 3, 0, maximum - 1);
    CHECK_EQ(carry.quotient, std::uint64_t{2});
    CHECK_EQ(carry.remainder, maximum - 7);
}

#if defined(__SIZEOF_INT128__)
// Where the compiler has 128-bit integers, they are the reference.
SCHUIMM_TEST(WideMath_MatchesNative128BitArithmetic)
{
    __extension__ typedef unsigned __int128 Native; // __extension__: allowed under -Wpedantic.
    std::uint64_t state = 0x9E37'79B9'7F4A'7C15u;
    for (int i = 0; i < 20000; ++i) {
        const std::uint64_t a = sample(state), b = sample(state), addend = sample(state);
        std::uint64_t divisor = sample(state);
        if (divisor == 0) divisor = 1;
        const Native exact = static_cast<Native>(a) * b + addend;
        const U128 product = add(multiply(a, b), addend);
        CHECK(product.high == static_cast<std::uint64_t>(exact >> 64));
        CHECK(product.low == static_cast<std::uint64_t>(exact));
        const Quotient q = mulAddDiv(a, b, addend, divisor);
        const Native quotient = exact / divisor;
        CHECK(q.remainder == static_cast<std::uint64_t>(exact % divisor));
        CHECK(q.saturated == (quotient > maximum));
        if (!q.saturated) CHECK(q.quotient == static_cast<std::uint64_t>(quotient));
    }
}
#endif

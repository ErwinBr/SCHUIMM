#include "TestFramework.h"

#include "Core/Common/Sha256.h"

#include <string>

using namespace schuimm;

// FIPS 180-4 / NIST CAVS example vectors.
SCHUIMM_TEST(Sha256_KnownVectors)
{
    CHECK_EQ(toHex(Sha256::of(std::string_view())),
             std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    CHECK_EQ(toHex(Sha256::of("abc")), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    CHECK_EQ(toHex(Sha256::of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
             std::string("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
    const std::string million(1'000'000, 'a');
    CHECK_EQ(toHex(Sha256::of(million)), std::string("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
}

SCHUIMM_TEST(Sha256_SplitUpdatesGiveTheSameDigest)
{
    std::string text;
    for (int i = 0; i < 300; ++i) text += static_cast<char>('a' + i % 26);
    const Sha256Digest whole = Sha256::of(text);
    // Every split around the 55/56/64-byte padding and block boundaries.
    for (std::size_t split = 0; split <= text.size(); ++split) {
        Sha256 hash;
        hash.update(std::string_view(text).substr(0, split));
        hash.update(std::string_view(text).substr(split));
        if (hash.finish() != whole) {
            CHECK(false);
            return;
        }
    }
    for (std::size_t length = 50; length < 70; ++length) { // Padding edge cases differ per length.
        CHECK(Sha256::of(std::string_view(text).substr(0, length)) != Sha256::of(std::string_view(text).substr(0, length + 1)));
    }
}

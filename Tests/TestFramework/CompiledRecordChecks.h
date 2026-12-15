#pragma once

// Checks shared by the tests of compiled resource records (Resource/CompiledResource.h,
// Resource/RecordIO.h): what every reader must reject.

#include "TestFramework.h"

#include "Core/Common/Crc32.h"
#include "Core/Common/Error.h"
#include "Core/Common/StringBuilder.h"
#include "Resource/CompiledResource.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace schuimm::test {

// The size and checksum of a record whose body a test changed.
inline void resealRecord(std::vector<std::byte>& bytes)
{
    for (std::size_t i = 0; i < 4; ++i) bytes[12 + i] = static_cast<std::byte>((bytes.size() >> (8 * i)) & 0xFFu);
    const std::uint32_t crc = crc32(std::span<const std::byte>(bytes).subspan(compiledResourceHeaderSize));
    for (std::size_t i = 0; i < 4; ++i) bytes[16 + i] = static_cast<std::byte>((crc >> (8 * i)) & 0xFFu);
}

// That `error` has `code` and contains `expected`; prints the message otherwise.
inline void checkErrorMentions(const Error& error, ErrorCode code, std::string_view expected)
{
    CHECK(error.code == code);
    if (error.message.find(expected) == std::string::npos) {
        std::printf("    expected '%.*s' in: %s\n", static_cast<int>(expected.size()), expected.data(), error.message.c_str());
        CHECK(false);
    }
}

// An invalid value the writer still writes (it trusts its input): the reader must reject it with
// `expected` in the message (InvalidData).
template <class T, class Encode, class Decode>
void checkRecordRejected(T value, const std::type_identity_t<std::function<void(T&)>>& change, std::string_view expected,
                         Encode encode, Decode decode)
{
    change(value);
    auto decoded = decode(encode(value), "Test/resource.json");
    REQUIRE(!decoded.has_value());
    checkErrorMentions(decoded.error(), ErrorCode::InvalidData, expected);
}

// Every truncation (resealed, so the body is read), a flipped byte, a trailing byte and a newer
// minor version. `what` is the kind in messages ("compiled actor").
template <class Decode>
void checkRecordDamageRejected(const std::vector<std::byte>& good, std::string_view what, Decode decode)
{
    for (std::size_t size = compiledResourceHeaderSize; size < good.size(); ++size) {
        std::vector<std::byte> cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(size));
        resealRecord(cut);
        auto decoded = decode(cut, "Test/resource.json");
        REQUIRE(!decoded.has_value());
        CHECK(decoded.error().code == ErrorCode::InvalidData);
    }
    std::vector<std::byte> flipped = good;
    flipped[flipped.size() / 2] ^= std::byte{0x40};
    auto damaged = decode(flipped, "Test/resource.json");
    REQUIRE(!damaged.has_value());
    checkErrorMentions(damaged.error(), ErrorCode::InvalidData, concat("Test/resource.json: ", what, ": checksum mismatch"));

    std::vector<std::byte> longer = good;
    longer.push_back(std::byte{0});
    resealRecord(longer);
    auto trailing = decode(longer, "Test/resource.json");
    REQUIRE(!trailing.has_value());
    checkErrorMentions(trailing.error(), ErrorCode::InvalidData, "1 unexpected bytes");

    std::vector<std::byte> future = good;
    future[6] = std::byte{1};
    auto unsupported = decode(future, "Test/resource.json");
    REQUIRE(!unsupported.has_value());
    // The record's own major version (bytes 4-5), with a newer minor.
    const unsigned major = static_cast<unsigned>(good[4]) | (static_cast<unsigned>(good[5]) << 8);
    checkErrorMentions(unsupported.error(), ErrorCode::Unsupported, concat("format ", major, ".1 is not supported"));
}

} // namespace schuimm::test

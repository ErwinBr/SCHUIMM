// Ogg Vorbis decoding (stb_vorbis): full decoding, streaming, rewinding and malformed files.

#include "Core/Common/StringBuilder.h"
#include "Resource/Audio/VorbisDecoder.h"
#include "TestAssets.h"
#include "TestFramework.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace schuimm;
using namespace schuimm::test;

namespace {

std::vector<std::byte> oggBytes(std::string_view name)
{
    auto bytes = testAssetLocator().readBytes(assetPath(concat("Audio/", name)));
    REQUIRE(bytes.has_value());
    return std::move(*bytes);
}

float peak(std::span<const float> samples)
{
    float level = 0.0f;
    for (const float s : samples) level = std::max(level, std::fabs(s));
    return level;
}

} // namespace

SCHUIMM_TEST(Vorbis_DecodesAWholeFile)
{
    const auto bytes = oggBytes("tone_stereo_44100_2s.ogg");
    auto sound = decodeVorbis(bytes, "tone.ogg");
    REQUIRE(sound.has_value());
    CHECK_EQ(sound->channels(), 2);
    CHECK_EQ(sound->sampleRate(), 44100);
    CHECK(std::fabs(sound->durationSeconds() - 2.0) < 0.05);
    // A 0.5-amplitude sine tone: lossy, but its level survives.
    const float level = peak(sound->samples());
    CHECK(level > 0.4f);
    CHECK(level < 0.6f);
    auto duration = vorbisDuration(bytes, "tone.ogg");
    REQUIRE(duration.has_value());
    CHECK(std::fabs(*duration - sound->durationSeconds()) < 1e-6);
    auto shortSound = decodeVorbis(oggBytes("tone_stereo_22050_quarter.ogg"), "short.ogg");
    REQUIRE(shortSound.has_value());
    CHECK_EQ(shortSound->sampleRate(), 22050);
    CHECK(std::fabs(shortSound->durationSeconds() - 0.25) < 0.03);
}

SCHUIMM_TEST(Vorbis_StreamsInPiecesAndRewinds)
{
    const auto bytes = oggBytes("tone_stereo_44100_2s.ogg");
    const auto whole = decodeVorbis(bytes, "tone.ogg");
    REQUIRE(whole.has_value());
    auto stream = VorbisStream::open(bytes, "tone.ogg");
    REQUIRE(stream.has_value());
    VorbisStream& s = **stream;
    CHECK_EQ(s.channels(), 2);
    CHECK_EQ(s.sampleRate(), 44100);
    CHECK_EQ(s.frameCount(), whole->frameCount());
    // Read in uneven pieces: the same samples as decoding at once.
    std::vector<float> streamed;
    std::vector<float> chunk(1000 * 2);
    for (std::size_t piece = 1;; piece = piece % 7 + 1) {
        const std::size_t frames = s.read(chunk.data(), 137 * piece);
        streamed.insert(streamed.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(frames * 2));
        if (frames == 0) break;
    }
    REQUIRE(streamed.size() == whole->samples().size());
    CHECK(std::equal(streamed.begin(), streamed.end(), whole->samples().begin()));
    CHECK_EQ(s.read(chunk.data(), 10), std::size_t{0}); // Over.
    // Rewinding starts again from the first frame.
    REQUIRE(s.rewind());
    CHECK_EQ(s.read(chunk.data(), 10), std::size_t{10});
    CHECK(chunk[0] == whole->samples()[0]);
    CHECK(chunk[19] == whole->samples()[19]);
}

SCHUIMM_TEST(Vorbis_StreamsSeekToAFrame)
{
    const auto bytes = oggBytes("tone_stereo_44100_2s.ogg");
    const auto whole = decodeVorbis(bytes, "tone.ogg");
    REQUIRE(whole.has_value());
    auto stream = VorbisStream::open(bytes, "tone.ogg");
    REQUIRE(stream.has_value());
    VorbisStream& s = **stream;
    std::vector<float> chunk(100 * 2);
    // Anywhere in the stream: the next frames are the recording's from there.
    for (const std::size_t frame : {std::size_t{1}, std::size_t{4410}, std::size_t{50000}, s.frameCount() - 50}) {
        REQUIRE(s.seek(frame));
        const std::size_t got = s.read(chunk.data(), 50);
        CHECK_EQ(got, std::size_t{50});
        float worst = 0.0f;
        for (std::size_t i = 0; i < got * 2; ++i) worst = std::max(worst, std::fabs(chunk[i] - whole->samples()[frame * 2 + i]));
        CHECK(worst < 1e-4f);
    }
    // The very end: nothing more to read, not a failure; past it: refused.
    REQUIRE(s.seek(s.frameCount()));
    CHECK_EQ(s.read(chunk.data(), 10), std::size_t{0});
    CHECK(!s.failed());
    CHECK(!s.seek(s.frameCount() + 1));
    REQUIRE(s.seek(0));
    CHECK_EQ(s.read(chunk.data(), 10), std::size_t{10});
    CHECK(chunk[0] == whole->samples()[0]);
}

SCHUIMM_TEST(Vorbis_MalformedFilesAreRejected)
{
    auto bytes = oggBytes("tone_stereo_44100_2s.ogg");
    const auto fails = [](std::span<const std::byte> data) {
        auto sound = decodeVorbis(data, "broken.ogg");
        return !sound && sound.error().code == ErrorCode::InvalidData && sound.error().message.contains("broken.ogg");
    };
    CHECK(fails({}));
    const std::string text = "not an Ogg file at all";
    CHECK(fails(std::as_bytes(std::span(text.data(), text.size()))));
    CHECK(fails(std::span(bytes).first(40))); // Cut inside the headers.
    CHECK(!VorbisStream::open(std::vector<std::byte>(bytes.begin(), bytes.begin() + 40), "broken.ogg").has_value());
    CHECK(!vorbisDuration(std::span(bytes).first(40), "broken.ogg").has_value());
}

namespace {

// The offsets of the file's Ogg pages ("OggS" capture patterns).
std::vector<std::size_t> pageOffsets(std::span<const std::byte> bytes)
{
    std::vector<std::size_t> pages;
    for (std::size_t i = 0; i + 4 <= bytes.size(); ++i) {
        if (bytes[i] == std::byte{'O'} && bytes[i + 1] == std::byte{'g'} && bytes[i + 2] == std::byte{'g'} &&
            bytes[i + 3] == std::byte{'S'}) {
            pages.push_back(i);
        }
    }
    return pages;
}

// Recomputes the CRC of the Ogg page at `page` (polynomial 0x04C11DB7, not reflected, computed
// with the CRC field zeroed), so a patched page is still a valid page.
void fixPageCrc(std::vector<std::byte>& bytes, std::size_t page)
{
    const auto segments = static_cast<std::size_t>(bytes[page + 26]);
    std::size_t length = 27 + segments;
    for (std::size_t i = 0; i < segments; ++i) length += static_cast<std::size_t>(bytes[page + 27 + i]);
    for (std::size_t i = 22; i < 26; ++i) bytes[page + i] = std::byte{0};
    std::uint32_t crc = 0;
    for (std::size_t i = 0; i < length; ++i) {
        crc ^= static_cast<std::uint32_t>(bytes[page + i]) << 24;
        for (int bit = 0; bit < 8; ++bit) crc = (crc & 0x80000000u) != 0 ? (crc << 1) ^ 0x04C11DB7u : crc << 1;
    }
    for (std::size_t i = 0; i < 4; ++i) bytes[page + 22 + i] = static_cast<std::byte>((crc >> (8 * i)) & 0xFF);
}

} // namespace

SCHUIMM_TEST(Vorbis_TruncatedAndDamagedFilesFail)
{
    const auto bytes = oggBytes("tone_stereo_44100_2s.ogg");
    const auto pages = pageOffsets(bytes);
    REQUIRE(pages.size() >= 4); // Identification, comments and setup, then audio.
    const auto fails = [](std::span<const std::byte> data, std::string_view message) {
        auto sound = decodeVorbis(data, "damaged.ogg");
        if (sound) return false;
        if (!sound.error().message.contains(message)) {
            std::fprintf(stderr, "  got: %s\n", sound.error().message.c_str());
            return false;
        }
        return sound.error().code == ErrorCode::InvalidData;
    };
    // Cut in the middle of a page: never a partly decoded recording.
    CHECK(fails(std::span(bytes).first(pages[pages.size() - 2] + 100), "damaged Ogg Vorbis data"));
    // Cut exactly between two pages: the file no longer has a page marked as the last one.
    CHECK(fails(std::span(bytes).first(pages[pages.size() - 2]), "damaged Ogg Vorbis data"));
    // A damaged audio page (bytes overwritten in its packet data).
    std::vector<std::byte> damaged = bytes;
    const std::size_t middle = pages[pages.size() - 2];
    for (std::size_t i = middle + 60; i < std::min(damaged.size(), middle + 400); ++i) damaged[i] = std::byte{0xA5};
    CHECK(fails(damaged, "damaged Ogg Vorbis data after"));
    // A last page that claims a length far above the limit (its granule position, bytes 6..13 of
    // the page header, with the page's CRC recomputed): refused before anything is reserved.
    std::vector<std::byte> huge = bytes;
    const std::size_t last = pages.back();
    const std::uint64_t granule = 0x20000000; // 536 million frames: 4 GiB of stereo floats.
    for (std::size_t i = 0; i < 8; ++i) huge[last + 6 + i] = static_cast<std::byte>((granule >> (8 * i)) & 0xFF);
    fixPageCrc(huge, last);
    CHECK(fails(huge, "decodes to more than 128 MiB"));
    // Streaming tells a damaged end from a normal one.
    auto stream = VorbisStream::open(std::vector<std::byte>(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(pages[pages.size() - 2] + 100)), "cut.ogg");
    REQUIRE(stream.has_value());
    std::vector<float> out(4096 * 2);
    while ((*stream)->read(out.data(), 4096) > 0) {}
    CHECK((*stream)->failed());
    auto whole = VorbisStream::open(bytes, "tone.ogg");
    REQUIRE(whole.has_value());
    while ((*whole)->read(out.data(), 4096) > 0) {}
    CHECK(!(*whole)->failed());
}

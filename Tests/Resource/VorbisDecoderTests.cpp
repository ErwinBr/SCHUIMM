// Ogg Vorbis decoding (stb_vorbis): full decoding, streaming, rewinding and malformed files.

#include "Core/Common/StringBuilder.h"
#include "Resource/Audio/VorbisDecoder.h"
#include "TestAssets.h"
#include "TestFramework.h"

#include <algorithm>
#include <cmath>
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
    // A file cut inside its audio decodes what is there, without crashing.
    auto cut = decodeVorbis(std::span(bytes).first(bytes.size() / 2), "half.ogg");
    if (cut) CHECK(cut->durationSeconds() < 2.0);
}

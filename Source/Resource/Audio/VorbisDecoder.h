#pragma once

#include "Core/Audio/SoundData.h"
#include "Core/Common/Error.h"

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm {

// Ogg Vorbis decoding (stb_vorbis), from a file held in memory. Mono or stereo streams; other
// channel counts, a sample rate outside SoundData's range and malformed data fail with
// InvalidData naming `sourceName`.

// Decodes the whole file (short recordings, sound effects).
[[nodiscard]] Result<SoundData> decodeVorbis(std::span<const std::byte> data, std::string_view sourceName);

// Decodes a file a little at a time (music, long recordings): only the compressed bytes and the
// decoder's state stay in memory, never the decoded recording. Main thread only.
class VorbisStream {
public:
    // Takes the file's bytes (the decoder reads them for its lifetime).
    [[nodiscard]] static Result<std::unique_ptr<VorbisStream>> open(std::vector<std::byte> data, std::string sourceName);
    ~VorbisStream();
    VorbisStream(const VorbisStream&) = delete;
    VorbisStream& operator=(const VorbisStream&) = delete;

    [[nodiscard]] int channels() const noexcept { return channels_; }
    [[nodiscard]] int sampleRate() const noexcept { return sampleRate_; }
    // Frames in the whole stream (0 if the file does not say).
    [[nodiscard]] std::size_t frameCount() const noexcept { return frames_; }
    // Decodes up to `frames` interleaved frames (channels() samples each) into `out`; fewer only
    // at the end of the stream (0 once it is over).
    [[nodiscard]] std::size_t read(float* out, std::size_t frames);
    // Back to the first frame (for looping). False if the decoder cannot seek.
    [[nodiscard]] bool rewind();

private:
    VorbisStream() = default;
    struct Decoder;
    std::vector<std::byte> data_;
    std::string name_;
    Decoder* decoder_ = nullptr;
    int channels_ = 0;
    int sampleRate_ = 0;
    std::size_t frames_ = 0;
};

// The duration of an Ogg Vorbis file without decoding its audio (validation, headless timing).
[[nodiscard]] Result<double> vorbisDuration(std::span<const std::byte> data, std::string_view sourceName);

} // namespace schuimm

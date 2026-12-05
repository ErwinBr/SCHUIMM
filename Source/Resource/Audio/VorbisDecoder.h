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

// The most memory a whole-file decode may produce: 128 MiB of float samples, about 6 minutes of
// stereo at 44.1 kHz. A small compressed file can decode to far more (silence compresses very
// well), so the limit is checked against the length the file states before anything is reserved,
// and again while decoding in case the stated length is wrong. Longer recordings stream.
inline constexpr std::size_t maxDecodedVorbisBytes = std::size_t{128} * 1024 * 1024;

// Decodes the whole file (short recordings, sound effects). A file that decodes to more than
// maxDecodedVorbisBytes, or that ends early or with a decoding error (a truncated or damaged
// file), fails with InvalidData: a partly decoded recording is never returned.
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
    // at the end of the stream (0 once it is over). A decoding error also ends it; failed() then
    // tells the two apart.
    [[nodiscard]] std::size_t read(float* out, std::size_t frames);
    [[nodiscard]] bool failed() const noexcept { return failed_; }
    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    // Back to the first frame (for looping). False if the decoder cannot seek.
    [[nodiscard]] bool rewind();
    // To frame `frame` (a playback that starts part-way); the next read() starts there. False if
    // the decoder cannot seek there (past the end, damaged data).
    [[nodiscard]] bool seek(std::size_t frame);

private:
    VorbisStream() = default;
    struct Decoder;
    std::vector<std::byte> data_;
    std::string name_;
    Decoder* decoder_ = nullptr;
    int channels_ = 0;
    int sampleRate_ = 0;
    std::size_t frames_ = 0;
    std::size_t decoded_ = 0; // Frames read since the start (or the last rewind).
    bool failed_ = false;
    bool atEnd_ = false; // Sought to the very end: nothing more to read.
};

// The duration of an Ogg Vorbis file without decoding its audio (validation, headless timing).
[[nodiscard]] Result<double> vorbisDuration(std::span<const std::byte> data, std::string_view sourceName);

} // namespace schuimm

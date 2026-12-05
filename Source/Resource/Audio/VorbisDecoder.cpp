// The only engine file that includes stb_vorbis.

#include "Resource/Audio/VorbisDecoder.h"

#include "Core/Common/StringBuilder.h"

#include <climits>

#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

namespace schuimm {

struct VorbisStream::Decoder {
    stb_vorbis* handle = nullptr;
};

namespace {

// A stb_vorbis decoder over memory, closed on destruction.
struct Opened {
    stb_vorbis* handle = nullptr;
    ~Opened()
    {
        if (handle != nullptr) stb_vorbis_close(handle);
    }
};

Result<stb_vorbis*> openMemory(std::span<const std::byte> data, std::string_view sourceName)
{
    if (data.empty() || data.size() > static_cast<std::size_t>(INT_MAX)) {
        return makeError(ErrorCode::InvalidData, concat(sourceName, ": not an Ogg Vorbis file (", data.size(), " bytes)"));
    }
    int error = 0;
    stb_vorbis* handle = stb_vorbis_open_memory(reinterpret_cast<const unsigned char*>(data.data()), static_cast<int>(data.size()),
                                                &error, nullptr);
    if (handle == nullptr) {
        return makeError(ErrorCode::InvalidData, concat(sourceName, ": not a valid Ogg Vorbis file (stb_vorbis error ", error, ")"));
    }
    const stb_vorbis_info info = stb_vorbis_get_info(handle);
    if (info.channels < 1 || info.channels > SoundData::maxChannels) {
        stb_vorbis_close(handle);
        return makeError(ErrorCode::InvalidData, concat(sourceName, ": ", info.channels, " channels (mono or stereo only)"));
    }
    if (static_cast<int>(info.sample_rate) < SoundData::minSampleRate || static_cast<int>(info.sample_rate) > SoundData::maxSampleRate) {
        stb_vorbis_close(handle);
        return makeError(ErrorCode::InvalidData, concat(sourceName, ": unsupported sample rate ", info.sample_rate, " Hz"));
    }
    return handle;
}

} // namespace

Result<SoundData> decodeVorbis(std::span<const std::byte> data, std::string_view sourceName)
{
    auto handle = openMemory(data, sourceName);
    if (!handle) return std::unexpected(handle.error());
    Opened opened{*handle};
    const stb_vorbis_info info = stb_vorbis_get_info(opened.handle);
    const auto channels = static_cast<std::size_t>(info.channels);
    const auto tooLarge = [&](std::size_t frames) {
        return makeError(ErrorCode::InvalidData,
                         concat(sourceName, ": decodes to more than ", maxDecodedVorbisBytes / (1024 * 1024),
                                " MiB (", frames, " frames); recordings that long must stream"));
    };
    const std::size_t maxFrames = maxDecodedVorbisBytes / (sizeof(float) * channels);
    // The length the file states (from its last page); 0 if it states none.
    const auto length = static_cast<std::size_t>(stb_vorbis_stream_length_in_samples(opened.handle));
    if (length > maxFrames) return tooLarge(length);
    std::vector<float> samples;
    samples.reserve(length * channels);
    std::vector<float> chunk(4096 * channels);
    for (;;) {
        const int frames = stb_vorbis_get_samples_float_interleaved(opened.handle, info.channels, chunk.data(), static_cast<int>(chunk.size()));
        if (frames <= 0) break;
        if (samples.size() / channels + static_cast<std::size_t>(frames) > maxFrames) return tooLarge(samples.size() / channels + static_cast<std::size_t>(frames));
        samples.insert(samples.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(frames) * info.channels);
    }
    // The end of the data is not necessarily the end of the recording: a decoding error, or fewer
    // frames than the file states, means a damaged or truncated file.
    const std::size_t decoded = samples.size() / channels;
    if (const int error = stb_vorbis_get_error(opened.handle); error != VORBIS__no_error) {
        return makeError(ErrorCode::InvalidData, concat(sourceName, ": damaged Ogg Vorbis data after ", decoded,
                                                        " frames (stb_vorbis error ", error, ")"));
    }
    if (length > 0 && decoded < length) {
        return makeError(ErrorCode::InvalidData, concat(sourceName, ": truncated or damaged Ogg Vorbis file (", decoded,
                                                        " of ", length, " frames decoded)"));
    }
    if (samples.empty()) return makeError(ErrorCode::InvalidData, concat(sourceName, ": the Ogg Vorbis file has no audio"));
    return SoundData::create(info.channels, static_cast<int>(info.sample_rate), std::move(samples));
}

Result<std::unique_ptr<VorbisStream>> VorbisStream::open(std::vector<std::byte> data, std::string sourceName)
{
    std::unique_ptr<VorbisStream> stream(new VorbisStream());
    stream->data_ = std::move(data);
    stream->name_ = std::move(sourceName);
    auto handle = openMemory(stream->data_, stream->name_);
    if (!handle) return std::unexpected(handle.error());
    stream->decoder_ = new Decoder{*handle};
    const stb_vorbis_info info = stb_vorbis_get_info(*handle);
    stream->channels_ = info.channels;
    stream->sampleRate_ = static_cast<int>(info.sample_rate);
    stream->frames_ = stb_vorbis_stream_length_in_samples(*handle);
    return stream;
}

VorbisStream::~VorbisStream()
{
    if (decoder_ != nullptr) {
        stb_vorbis_close(decoder_->handle);
        delete decoder_;
    }
}

std::size_t VorbisStream::read(float* out, std::size_t frames)
{
    if (atEnd_) return 0;
    std::size_t done = 0;
    while (done < frames) {
        const std::size_t want = std::min<std::size_t>(frames - done, 1u << 16);
        const int got = stb_vorbis_get_samples_float_interleaved(decoder_->handle, channels_, out + done * static_cast<std::size_t>(channels_),
                                                                 static_cast<int>(want * static_cast<std::size_t>(channels_)));
        if (got <= 0) {
            // The end, or an error: a decoding error, or fewer frames than the file states.
            failed_ = failed_ || stb_vorbis_get_error(decoder_->handle) != VORBIS__no_error || (frames_ > 0 && decoded_ + done < frames_);
            break;
        }
        done += static_cast<std::size_t>(got);
    }
    decoded_ += done;
    return done;
}

bool VorbisStream::rewind()
{
    decoded_ = 0;
    atEnd_ = false;
    return stb_vorbis_seek_start(decoder_->handle) != 0;
}

bool VorbisStream::seek(std::size_t frame)
{
    if (frame == 0) return rewind();
    if (frames_ > 0 && frame > frames_) return false;
    if (frame == frames_) {
        decoded_ = frame;
        atEnd_ = true;
        return true;
    }
    atEnd_ = false;
    if (frame > 0xFFFFFFFFu || stb_vorbis_seek(decoder_->handle, static_cast<unsigned>(frame)) == 0) return false;
    decoded_ = frame;
    return true;
}

Result<double> vorbisDuration(std::span<const std::byte> data, std::string_view sourceName)
{
    auto handle = openMemory(data, sourceName);
    if (!handle) return std::unexpected(handle.error());
    Opened opened{*handle};
    const stb_vorbis_info info = stb_vorbis_get_info(opened.handle);
    const unsigned frames = stb_vorbis_stream_length_in_samples(opened.handle);
    if (frames == 0) return makeError(ErrorCode::InvalidData, concat(sourceName, ": the Ogg Vorbis file has no audio"));
    return static_cast<double>(frames) / static_cast<double>(info.sample_rate);
}

} // namespace schuimm

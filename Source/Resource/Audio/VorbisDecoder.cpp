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
    const int channels = info.channels;
    std::vector<float> samples;
    if (const unsigned length = stb_vorbis_stream_length_in_samples(opened.handle); length > 0) {
        samples.reserve(static_cast<std::size_t>(length) * static_cast<std::size_t>(channels));
    }
    std::vector<float> chunk(4096 * static_cast<std::size_t>(channels));
    for (;;) {
        const int frames = stb_vorbis_get_samples_float_interleaved(opened.handle, channels, chunk.data(), static_cast<int>(chunk.size()));
        if (frames <= 0) break;
        samples.insert(samples.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(frames) * channels);
    }
    if (samples.empty()) return makeError(ErrorCode::InvalidData, concat(sourceName, ": the Ogg Vorbis file has no audio"));
    return SoundData::create(channels, static_cast<int>(info.sample_rate), std::move(samples));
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
    std::size_t done = 0;
    while (done < frames) {
        const std::size_t want = std::min<std::size_t>(frames - done, 1u << 16);
        const int got = stb_vorbis_get_samples_float_interleaved(decoder_->handle, channels_, out + done * static_cast<std::size_t>(channels_),
                                                                 static_cast<int>(want * static_cast<std::size_t>(channels_)));
        if (got <= 0) break;
        done += static_cast<std::size_t>(got);
    }
    return done;
}

bool VorbisStream::rewind()
{
    return stb_vorbis_seek_start(decoder_->handle) != 0;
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

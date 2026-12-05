#include "Audio/AudioDevice.h"

#include "Core/Common/Assert.h"
#include "Core/Common/StringBuilder.h"

#include <algorithm>
#include <cmath>

namespace schuimm {

namespace {
constexpr const char* category = "Audio";

float sanitiseVolume(float volume)
{
    return std::isfinite(volume) ? std::max(0.0f, volume) : 0.0f;
}

float sanitisePan(float pan)
{
    return std::isfinite(pan) ? std::clamp(pan, -1.0f, 1.0f) : 0.0f;
}
} // namespace

const char* toString(PlaybackState state) noexcept
{
    switch (state) {
    case PlaybackState::Stopped: return "Stopped";
    case PlaybackState::Playing: return "Playing";
    case PlaybackState::Paused: return "Paused";
    }
    return "?";
}

AudioDevice::AudioDevice(std::unique_ptr<AudioBackend> backend, Logger& logger)
    : backend_(std::move(backend))
    , logger_(logger)
    , mixer_(std::make_unique<Mixer>())
    , sampleRate_(backend_->sampleRate())
    , backendName_(backend_->backendName())
    , deviceName_(backend_->deviceName())
{
}

Result<std::unique_ptr<AudioDevice>> AudioDevice::create(std::unique_ptr<AudioBackend> backend, Logger& logger)
{
    if (!backend) {
        return makeError(ErrorCode::InvalidArgument, "an audio backend is required");
    }
    if (backend->sampleRate() < SoundData::minSampleRate || backend->sampleRate() > SoundData::maxSampleRate) {
        return makeError(ErrorCode::Unsupported, concat("unsupported device sample rate ", backend->sampleRate(), " Hz"));
    }
    std::unique_ptr<AudioDevice> device(new AudioDevice(std::move(backend), logger));
    if (auto status = device->backend_->start(&AudioDevice::render, device->mixer_.get()); !status) {
        return std::unexpected(status.error());
    }
    device->started_ = true;
    logger.info(category, concat("Audio device started: ", device->backendName_, ", '", device->deviceName_, "', ",
                                 device->sampleRate_, " Hz stereo, ", Mixer::voiceCount, " voices"));
    return device;
}

AudioDevice::~AudioDevice()
{
    // Stop the audio thread before the mixer and the sounds it reads go away.
    if (started_) {
        backend_->stop();
    }
    logger_.info(category, "Audio device stopped");
}

void AudioDevice::render(void* user, float* out, std::uint32_t frames)
{
    static_cast<Mixer*>(user)->mix(out, frames);
}

Result<std::shared_ptr<const Sound>> AudioDevice::createSound(const SoundData& data) const
{
    if (data.isEmpty()) {
        return makeError(ErrorCode::InvalidArgument, "cannot create a sound from empty data");
    }
    const std::size_t sourceFrames = data.frameCount();
    const std::span<const float> source = data.samples();
    const bool mono = data.channels() == 1;
    const auto sampleAt = [&](std::size_t frame, int channel) {
        return mono ? source[frame] : source[frame * 2 + static_cast<std::size_t>(channel)];
    };

    const double ratio = static_cast<double>(data.sampleRate()) / sampleRate_;
    const auto frames = static_cast<std::size_t>(std::llround(static_cast<double>(sourceFrames) / ratio));
    std::vector<float> stereo(std::max<std::size_t>(frames, 1) * 2);
    for (std::size_t frame = 0; frame < stereo.size() / 2; ++frame) {
        // Linear interpolation between the two nearest source frames.
        const double position = static_cast<double>(frame) * ratio;
        const auto i0 = std::min(static_cast<std::size_t>(position), sourceFrames - 1);
        const std::size_t i1 = std::min(i0 + 1, sourceFrames - 1);
        const auto t = static_cast<float>(position - static_cast<double>(i0));
        for (int channel = 0; channel < 2; ++channel) {
            const float a = sampleAt(i0, channel);
            const float b = sampleAt(i1, channel);
            stereo[frame * 2 + static_cast<std::size_t>(channel)] = a + (b - a) * t;
        }
    }
    return std::make_shared<const Sound>(sampleRate_, std::move(stereo));
}

AudioDevice::VoiceSlot* AudioDevice::slotFor(SoundInstance instance)
{
    if (!instance.isValid() || instance.voice >= slots_.size()) {
        return nullptr;
    }
    VoiceSlot& slot = slots_[instance.voice];
    return slot.generation == instance.generation && slot.state != PlaybackState::Stopped ? &slot : nullptr;
}

const AudioDevice::VoiceSlot* AudioDevice::slotFor(SoundInstance instance) const
{
    return const_cast<AudioDevice*>(this)->slotFor(instance);
}

std::optional<std::uint32_t> AudioDevice::freeVoice()
{
    update(); // reclaim voices that ended since the last frame
    const auto free = std::find_if(slots_.begin(), slots_.end(), [](const VoiceSlot& slot) { return !slot.inUse; });
    if (free == slots_.end()) return std::nullopt;
    return static_cast<std::uint32_t>(free - slots_.begin());
}

SoundInstance AudioDevice::publish(std::uint32_t voice, const PlaybackSettings& settings, std::uint32_t startFrame)
{
    VoiceSlot& slot = slots_[voice];
    // The mixer starts a playback when the voice's generation changes, so the new one must
    // differ from the voice's previous one (only relevant when the counter wraps) and from 0,
    // which means "nothing played yet".
    std::uint32_t generation = nextGeneration_;
    while (generation == 0 || generation == slot.generation) {
        ++generation;
    }
    nextGeneration_ = generation + 1;
    SCHUIMM_ASSERT(mixer_->endedGeneration(static_cast<int>(voice)) == slot.generation,
                   "a voice is reused only after the mixer has finished with it");
    slot.generation = generation;
    slot.state = settings.startPaused ? PlaybackState::Paused : PlaybackState::Playing;
    slot.volume = sanitiseVolume(settings.volume);
    slot.pan = sanitisePan(settings.pan);
    slot.inUse = true;
    slot.startFrame = startFrame;
    Mixer::Playback playback;
    playback.sound = slot.sound.get();
    playback.stream = slot.streaming ? slot.streaming->buffer.get() : nullptr;
    playback.volume = slot.volume;
    playback.pan = slot.pan;
    playback.bus = settings.bus;
    playback.loop = settings.loop && !slot.streaming;
    playback.paused = settings.startPaused;
    playback.startFrame = startFrame;
    mixer_->start(static_cast<int>(voice), generation, playback);
    return {voice, generation};
}

SoundInstance AudioDevice::play(std::shared_ptr<const Sound> sound, PlaybackSettings settings)
{
    if (!sound) {
        return {};
    }
    if (sound->sampleRate() != sampleRate_) {
        logger_.warning(category, concat("Sound for ", sound->sampleRate(), " Hz cannot play on a ", sampleRate_,
                                         " Hz device; create it with this device's createSound()"));
        return {};
    }
    const auto voice = freeVoice();
    if (!voice) return {};
    // The first frame: within the loop, or at most the end (it then ends at once).
    std::uint32_t startFrame = 0;
    if (std::isfinite(settings.startSeconds) && settings.startSeconds > 0.0) {
        const auto frames = static_cast<std::uint64_t>(std::llround(std::min(settings.startSeconds, 1e9) * sampleRate_));
        const std::uint64_t length = sound->frameCount();
        startFrame = static_cast<std::uint32_t>(settings.loop && length > 0 ? frames % length : std::min(frames, length));
    }
    VoiceSlot& slot = slots_[*voice];
    slot.sound = std::move(sound);
    slot.streaming.reset();
    return publish(*voice, settings, startFrame);
}

SoundInstance AudioDevice::stream(std::unique_ptr<AudioStreamSource> source, PlaybackSettings settings, double bufferSeconds)
{
    if (!source || source->channels() < 1 || source->channels() > 2 || source->sampleRate() < SoundData::minSampleRate ||
        source->sampleRate() > SoundData::maxSampleRate) {
        logger_.warning(category, "A stream needs a mono or stereo source with a supported sample rate");
        return {};
    }
    const auto voice = freeVoice();
    if (!voice) return {};
    auto streaming = std::make_unique<Streaming>();
    streaming->ratio = static_cast<double>(source->sampleRate()) / sampleRate_;
    streaming->loop = settings.loop;
    streaming->source = std::move(source);
    if (std::isfinite(settings.startSeconds) && settings.startSeconds > 0.0) {
        AudioStreamSource& from = *streaming->source;
        auto frame = static_cast<std::size_t>(std::llround(std::min(settings.startSeconds, 1e9) * from.sampleRate()));
        if (const std::size_t length = from.frameCount(); length > 0) frame = settings.loop ? frame % length : std::min(frame, length);
        if (from.seek(frame)) {
            streaming->startSeconds = static_cast<double>(frame) / from.sampleRate();
        } else {
            logger_.warning(category, concat("The stream '", from.name(), "' cannot start part-way: it plays from the start"));
            if (!from.rewind()) return {};
        }
    }
    const double seconds = std::isfinite(bufferSeconds) ? std::clamp(bufferSeconds, 0.05, 10.0) : 1.0;
    streaming->buffer = std::make_unique<StreamBuffer>(static_cast<std::size_t>(seconds * sampleRate_));
    fill(*streaming); // Full before the mixer sees it.
    VoiceSlot& slot = slots_[*voice];
    slot.sound.reset();
    slot.streaming = std::move(streaming);
    return publish(*voice, settings);
}

void AudioDevice::fill(Streaming& streaming)
{
    StreamBuffer& buffer = *streaming.buffer;
    const std::size_t writable = buffer.writableFrames();
    if (writable == 0) return;
    const int channels = streaming.source->channels();
    std::vector<float>& converted = streaming.converted;
    converted.clear();
    converted.reserve(writable * 2);
    std::vector<float>& chunk = streaming.chunk;
    constexpr std::size_t chunkFrames = 4096;
    bool over = false;
    while (converted.size() / 2 < writable) {
        std::size_t pendingFrames = streaming.pending.size() / 2;
        const auto i0 = static_cast<std::size_t>(streaming.position);
        if (i0 + 1 >= pendingFrames && !streaming.sourceEnded) {
            // Decode more (rewinding at the end of a looping stream, so the loop is seamless).
            chunk.resize(chunkFrames * static_cast<std::size_t>(channels));
            std::size_t got = streaming.source->read(chunk.data(), chunkFrames);
            const bool damaged = got == 0 && streaming.source->failed();
            if (got == 0 && !damaged && streaming.loop && streaming.source->rewind()) got = streaming.source->read(chunk.data(), chunkFrames);
            if (got == 0) {
                if (damaged || streaming.source->failed()) {
                    logger_.warning(category, concat("The stream '", streaming.source->name(),
                                                     "' ended early: its data is damaged"));
                }
                streaming.sourceEnded = true;
                continue;
            }
            for (std::size_t f = 0; f < got; ++f) {
                const float left = chunk[f * static_cast<std::size_t>(channels)];
                const float right = channels == 2 ? chunk[f * 2 + 1] : left;
                streaming.pending.push_back(left);
                streaming.pending.push_back(right);
            }
            continue;
        }
        if (i0 >= pendingFrames) {
            over = true; // The source ended and every frame of it was converted.
            break;
        }
        // Linear interpolation between the two nearest source frames.
        const std::size_t i1 = std::min(i0 + 1, pendingFrames - 1);
        const auto t = static_cast<float>(streaming.position - static_cast<double>(i0));
        for (int channel = 0; channel < 2; ++channel) {
            const float a = streaming.pending[i0 * 2 + static_cast<std::size_t>(channel)];
            const float b = streaming.pending[i1 * 2 + static_cast<std::size_t>(channel)];
            converted.push_back(a + (b - a) * t);
        }
        streaming.position += streaming.ratio;
        // Drop converted source frames now and then (keeps `pending` small).
        if (i0 >= chunkFrames) {
            streaming.pending.erase(streaming.pending.begin(), streaming.pending.begin() + static_cast<std::ptrdiff_t>(i0 * 2));
            streaming.position -= static_cast<double>(i0);
            pendingFrames -= i0;
        }
    }
    buffer.write(converted.data(), converted.size() / 2);
    if (over) buffer.finish();
}

void AudioDevice::stop(SoundInstance instance)
{
    if (VoiceSlot* slot = slotFor(instance)) {
        slot->state = PlaybackState::Stopped; // the sound is released once the mixer confirms
        mixer_->setControl(static_cast<int>(instance.voice), Mixer::Control::Stopped);
    }
}

void AudioDevice::pause(SoundInstance instance)
{
    if (VoiceSlot* slot = slotFor(instance); slot != nullptr && slot->state == PlaybackState::Playing) {
        slot->state = PlaybackState::Paused;
        mixer_->setControl(static_cast<int>(instance.voice), Mixer::Control::Paused);
    }
}

void AudioDevice::resume(SoundInstance instance)
{
    if (VoiceSlot* slot = slotFor(instance); slot != nullptr && slot->state == PlaybackState::Paused) {
        slot->state = PlaybackState::Playing;
        mixer_->setControl(static_cast<int>(instance.voice), Mixer::Control::Playing);
    }
}

void AudioDevice::setPan(SoundInstance instance, float pan)
{
    if (VoiceSlot* slot = slotFor(instance)) {
        slot->pan = sanitisePan(pan);
        mixer_->setPan(static_cast<int>(instance.voice), slot->pan);
    }
}

float AudioDevice::pan(SoundInstance instance) const
{
    const VoiceSlot* slot = slotFor(instance);
    return slot != nullptr ? slot->pan : 0.0f;
}

std::uint32_t AudioDevice::underruns(SoundInstance instance) const
{
    if (!instance.isValid() || instance.voice >= slots_.size()) return 0;
    const VoiceSlot& slot = slots_[instance.voice];
    return slot.generation == instance.generation && slot.streaming ? slot.streaming->buffer->underruns() : 0;
}

std::optional<double> AudioDevice::playbackPosition(SoundInstance instance) const
{
    const VoiceSlot* slot = slotFor(instance);
    if (slot == nullptr || mixer_->endedGeneration(static_cast<int>(instance.voice)) == instance.generation) return std::nullopt;
    const Mixer::Position position = mixer_->position(static_cast<int>(instance.voice));
    const bool started = position.generation == slot->generation;
    if (slot->streaming) {
        const Streaming& streaming = *slot->streaming;
        // The mixer's count wraps at 2^32 frames; update() keeps the full count, so only the
        // frames since then are added here.
        const std::uint64_t consumed = started ? streaming.consumed + static_cast<std::uint32_t>(position.frame - streaming.lastConsumed) : 0;
        return streaming.startSeconds + static_cast<double>(consumed) / sampleRate_;
    }
    return static_cast<double>(started ? position.frame : slot->startFrame) / sampleRate_;
}

void AudioDevice::setBusVolume(AudioBus bus, float volume)
{
    busVolumes_[static_cast<std::size_t>(bus)] = sanitiseVolume(volume);
    mixer_->setBusVolume(bus, busVolumes_[static_cast<std::size_t>(bus)]);
}

void AudioDevice::setVolume(SoundInstance instance, float volume)
{
    if (VoiceSlot* slot = slotFor(instance)) {
        slot->volume = sanitiseVolume(volume);
        mixer_->setVolume(static_cast<int>(instance.voice), slot->volume);
    }
}

PlaybackState AudioDevice::state(SoundInstance instance) const
{
    // Reflect playbacks that ended on the audio thread even if update() was not called yet.
    const VoiceSlot* slot = slotFor(instance);
    if (slot == nullptr || mixer_->endedGeneration(static_cast<int>(instance.voice)) == instance.generation) {
        return PlaybackState::Stopped;
    }
    return slot->state;
}

float AudioDevice::volume(SoundInstance instance) const
{
    const VoiceSlot* slot = slotFor(instance);
    return slot != nullptr ? slot->volume : 0.0f;
}

void AudioDevice::setMasterVolume(float volume)
{
    masterVolume_ = sanitiseVolume(volume);
    mixer_->setMasterVolume(masterVolume_);
}

void AudioDevice::stopAll()
{
    for (std::uint32_t voice = 0; voice < slots_.size(); ++voice) {
        stop({voice, slots_[voice].generation});
    }
}

void AudioDevice::pauseAll()
{
    pausedAll_ = true;
    mixer_->setAllPaused(true);
}

void AudioDevice::resumeAll()
{
    pausedAll_ = false;
    mixer_->setAllPaused(false);
}

void AudioDevice::update()
{
    for (std::size_t voice = 0; voice < slots_.size(); ++voice) {
        VoiceSlot& slot = slots_[voice];
        if (slot.inUse && mixer_->endedGeneration(static_cast<int>(voice)) == slot.generation) {
            slot.inUse = false;
            slot.state = PlaybackState::Stopped;
            slot.sound.reset(); // main thread: freeing memory is fine here
            slot.streaming.reset();
        } else if (slot.inUse && slot.streaming && slot.state != PlaybackState::Stopped) {
            Streaming& streaming = *slot.streaming;
            if (const Mixer::Position position = mixer_->position(static_cast<int>(voice)); position.generation == slot.generation) {
                streaming.consumed += static_cast<std::uint32_t>(position.frame - streaming.lastConsumed);
                streaming.lastConsumed = position.frame;
            }
            fill(streaming); // Decoding happens here, never on the audio thread.
        }
    }
}

int AudioDevice::activeVoiceCount() const noexcept
{
    int count = 0;
    for (std::size_t voice = 0; voice < slots_.size(); ++voice) {
        const VoiceSlot& slot = slots_[voice];
        if (slot.inUse && slot.state != PlaybackState::Stopped &&
            mixer_->endedGeneration(static_cast<int>(voice)) != slot.generation) {
            ++count;
        }
    }
    return count;
}

} // namespace schuimm

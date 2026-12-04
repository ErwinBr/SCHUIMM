#include "Adventure/GameAudio.h"

#include "Core/Common/StringBuilder.h"
#include "Resource/Audio/VorbisDecoder.h"
#include "Resource/Audio/WavDecoder.h"
#include "Script/Runtime/EntityHandles.h"

#include <algorithm>
#include <cmath>

namespace schuimm::adventure {

namespace {

// A VorbisStream as a device stream source.
class VorbisSource final : public AudioStreamSource {
public:
    explicit VorbisSource(std::unique_ptr<VorbisStream> stream)
        : stream_(std::move(stream))
    {
    }
    int channels() const override { return stream_->channels(); }
    int sampleRate() const override { return stream_->sampleRate(); }
    std::size_t read(float* out, std::size_t frames) override { return stream_->read(out, frames); }
    bool rewind() override { return stream_->rewind(); }
    bool failed() const override { return stream_->failed(); }
    std::string_view name() const override { return stream_->name(); }

private:
    std::unique_ptr<VorbisStream> stream_;
};

AudioBus deviceBus(ScriptAudioBus bus) noexcept
{
    switch (bus) {
    case ScriptAudioBus::Music: return AudioBus::Music;
    case ScriptAudioBus::Speech: return AudioBus::Speech;
    default: return AudioBus::Effects;
    }
}

} // namespace

GameAudio::GameAudio(const AssetLocator& locator, std::vector<AudioDefinition> recordings, AudioDevice* device,
                     Logger* logger)
    : locator_(locator)
    , definitions_(std::move(recordings))
    , device_(device)
    , logger_(logger)
{
    applyBusVolumes(); // A new session starts with every bus at full volume.
}

GameAudio::~GameAudio()
{
    if (device_ != nullptr) {
        for (const Playback& playback : playbacks_) {
            if (playback.instance.isValid()) device_->stop(playback.instance);
        }
    }
}

bool GameAudio::contains(std::string_view id) const
{
    return std::any_of(definitions_.begin(), definitions_.end(), [id](const AudioDefinition& d) { return d.id == id; });
}

Result<GameAudio::Recording*> GameAudio::recording(std::string_view id)
{
    if (const auto found = recordings_.find(id); found != recordings_.end()) return &found->second;
    const auto definition = std::find_if(definitions_.begin(), definitions_.end(), [id](const AudioDefinition& d) { return d.id == id; });
    if (definition == definitions_.end()) {
        return makeError(ErrorCode::NotFound, concat("unknown audio '", id, "' (declare it in the game's \"audio\")"));
    }
    Recording recording;
    recording.definition = &*definition;
    return &recordings_.emplace(std::string(id), std::move(recording)).first->second;
}

Result<double> GameAudio::duration(Recording& recording)
{
    if (recording.duration) return *recording.duration;
    if (recording.sound) {
        recording.duration = recording.sound->durationSeconds();
        return *recording.duration;
    }
    const AssetPath& file = recording.definition->file;
    auto bytes = locator_.readBytes(file);
    if (!bytes) return std::unexpected(bytes.error());
    if (file.extension() == ".ogg") {
        auto seconds = vorbisDuration(*bytes, file.view());
        if (!seconds) return std::unexpected(seconds.error());
        recording.duration = *seconds;
    } else {
        auto data = decodeWav(*bytes, file.view());
        if (!data) return std::unexpected(data.error());
        recording.duration = data->durationSeconds();
    }
    return *recording.duration;
}

Result<script::ObjectRef> GameAudio::play(std::string_view id, script::ExecutionOwner owner, const Settings& settings)
{
    auto found = recording(id);
    if (!found) return std::unexpected(found.error());
    Recording& recording = **found;
    const AssetPath& file = recording.definition->file;
    Playback playback;
    playback.handle = script::allocateEntityHandle();
    playback.owner = owner;
    playback.bus = settings.bus;
    playback.loop = settings.loop;
    playback.volume = settings.volume;
    playback.pan = settings.pan;
    playback.pause = settings.pause;
    playback.frozen = freezes(playback); // Started in a frozen context (init() during a pause).
    if (device_ != nullptr) {
        const PlaybackSettings deviceSettings{settings.volume, settings.loop, playback.frozen, settings.pan, settings.bus};
        const bool ogg = file.extension() == ".ogg";
        // A whole recording is decoded once and cached; a streamed one is read for each playback.
        std::optional<std::vector<std::byte>> bytes;
        if (!recording.sound) {
            auto read = locator_.readBytes(file);
            if (!read) return std::unexpected(read.error());
            if (ogg && !recording.streamed) recording.streamed = read->size() > streamThresholdBytes;
            bytes = std::move(*read);
        }
        if (ogg && (settings.stream || recording.streamed.value_or(false))) {
            if (!bytes) {
                auto read = locator_.readBytes(file);
                if (!read) return std::unexpected(read.error());
                bytes = std::move(*read);
            }
            auto stream = VorbisStream::open(std::move(*bytes), std::string(file.view()));
            if (!stream) return std::unexpected(stream.error());
            playback.instance = device_->stream(std::make_unique<VorbisSource>(std::move(*stream)), deviceSettings);
        } else {
            if (!recording.sound) {
                auto data = ogg ? decodeVorbis(*bytes, file.view()) : decodeWav(*bytes, file.view());
                if (!data) return std::unexpected(data.error());
                auto sound = device_->createSound(*data);
                if (!sound) return std::unexpected(sound.error());
                recording.sound = std::move(*sound);
            }
            playback.instance = device_->play(recording.sound, deviceSettings);
        }
    }
    if (device_ != nullptr && !playback.instance.isValid()) {
        // Every voice is busy. There is no voice stealing: the caller decides what that means.
        if (settings.requireVoice) {
            return makeError(ErrorCode::InvalidState, concat("no free audio voice for '", id, "'"));
        }
        if (logger_ != nullptr) logger_->warning("Audio", concat("No free audio voice for '", id, "': it plays silently"));
    }
    if (!playback.instance.isValid()) {
        // No device, or every voice busy: the playback runs silently for its duration.
        auto seconds = duration(recording);
        if (!seconds) return std::unexpected(seconds.error());
        playback.remaining = *seconds;
    }
    const script::ObjectRef handle = playback.handle;
    playbacks_.push_back(std::move(playback));
    return handle;
}

GameAudio::Playback* GameAudio::find(script::ObjectRef sound)
{
    for (Playback& playback : playbacks_) {
        if (playback.handle == sound && !playback.ended) return &playback;
    }
    return nullptr;
}

const GameAudio::Playback* GameAudio::find(script::ObjectRef sound) const
{
    return const_cast<GameAudio*>(this)->find(sound);
}

void GameAudio::stop(script::ObjectRef sound)
{
    if (Playback* playback = find(sound)) {
        if (playback->instance.isValid()) device_->stop(playback->instance);
        playback->ended = true; // Its waiters complete at the next update().
    }
}

bool GameAudio::freezes(const Playback& playback) const
{
    return playback.pause && frozen_ && frozen_(*playback.pause);
}

void GameAudio::pause(script::ObjectRef sound)
{
    if (Playback* playback = find(sound); playback != nullptr && !playback->paused) {
        playback->paused = true;
        if (playback->instance.isValid() && !playback->frozen) device_->pause(playback->instance);
    }
}

void GameAudio::resume(script::ObjectRef sound)
{
    if (Playback* playback = find(sound); playback != nullptr && playback->paused) {
        playback->paused = false;
        if (playback->instance.isValid() && !playback->frozen) device_->resume(playback->instance);
    }
}

bool GameAudio::isFrozen(script::ObjectRef sound) const
{
    const Playback* playback = find(sound);
    return playback != nullptr && playback->frozen;
}

void GameAudio::setVolume(script::ObjectRef sound, float volume)
{
    if (Playback* playback = find(sound)) {
        playback->volume = volume;
        if (playback->instance.isValid()) device_->setVolume(playback->instance, volume);
    }
}

void GameAudio::setPan(script::ObjectRef sound, float pan)
{
    if (Playback* playback = find(sound)) {
        playback->pan = pan;
        if (playback->instance.isValid()) device_->setPan(playback->instance, pan);
    }
}

bool GameAudio::isPlaying(script::ObjectRef sound) const
{
    const Playback* playback = find(sound);
    return playback != nullptr && !playback->paused;
}

bool GameAudio::isPaused(script::ObjectRef sound) const
{
    const Playback* playback = find(sound);
    return playback != nullptr && playback->paused;
}

bool GameAudio::isLooping(script::ObjectRef sound) const
{
    const Playback* playback = find(sound);
    return playback != nullptr && playback->loop;
}

bool GameAudio::isActive(script::ObjectRef sound) const
{
    return find(sound) != nullptr;
}

bool GameAudio::isAudible(script::ObjectRef sound) const
{
    const Playback* playback = find(sound);
    return playback != nullptr && playback->instance.isValid();
}

float GameAudio::volume(script::ObjectRef sound) const
{
    const Playback* playback = find(sound);
    return playback != nullptr ? playback->volume : 0.0f;
}

float GameAudio::pan(script::ObjectRef sound) const
{
    const Playback* playback = find(sound);
    return playback != nullptr ? playback->pan : 0.0f;
}

SoundInstance GameAudio::instance(script::ObjectRef sound) const
{
    const Playback* playback = find(sound);
    return playback != nullptr ? playback->instance : SoundInstance{};
}

script::CompletionRef GameAudio::endToken(script::ObjectRef sound)
{
    Playback* playback = find(sound);
    if (playback == nullptr) return {};
    if (!playback->token) playback->token = script::CompletionToken::create();
    return playback->token;
}

void GameAudio::setBusVolume(ScriptAudioBus bus, float volume)
{
    buses_[static_cast<std::size_t>(bus)] = volume;
    applyBusVolumes();
}

void GameAudio::applyBusVolumes()
{
    if (device_ == nullptr) return;
    device_->setMasterVolume(buses_[static_cast<std::size_t>(ScriptAudioBus::Master)]);
    for (const ScriptAudioBus bus : {ScriptAudioBus::Music, ScriptAudioBus::Effects, ScriptAudioBus::Speech}) {
        device_->setBusVolume(deviceBus(bus), buses_[static_cast<std::size_t>(bus)]);
    }
}

void GameAudio::syncFrozen()
{
    for (Playback& playback : playbacks_) {
        if (playback.ended) continue;
        if (const bool frozen = freezes(playback); frozen != playback.frozen) {
            // The device voice is held while frozen or paused; only a change touches it.
            playback.frozen = frozen;
            if (playback.instance.isValid() && !playback.paused) {
                if (frozen) {
                    device_->pause(playback.instance);
                } else {
                    device_->resume(playback.instance);
                }
            }
        }
    }
}

void GameAudio::update(double deltaSeconds, std::vector<script::CompletionRef>& recorded)
{
    syncFrozen();
    for (Playback& playback : playbacks_) {
        if (playback.ended) continue;
        if (playback.instance.isValid()) {
            // The device knows when its voice ended; the handle's generation keeps a newer
            // playback on the same voice from looking like this one.
            if (device_->state(playback.instance) == PlaybackState::Stopped) playback.ended = true;
        } else if (!playback.paused && !playback.frozen && !playback.loop) {
            playback.remaining -= deltaSeconds;
            if (playback.remaining <= 0.0) playback.ended = true;
        }
    }
    // Ended playbacks complete their waits (played out or stopped) and are forgotten.
    std::erase_if(playbacks_, [&](Playback& playback) {
        if (!playback.ended) return false;
        if (playback.token && playback.token->isPending()) {
            playback.token->recordCompleted();
            recorded.push_back(playback.token);
        }
        return true;
    });
}

void GameAudio::stopAll(std::string_view reason, std::vector<script::CompletionRef>& recorded)
{
    for (Playback& playback : playbacks_) {
        if (playback.instance.isValid() && !playback.ended) device_->stop(playback.instance);
        if (playback.token && playback.token->isPending()) {
            playback.token->recordCancelled(std::string(reason));
            recorded.push_back(playback.token);
        }
    }
    playbacks_.clear();
}

void GameAudio::stopOwned(const std::function<bool(script::ExecutionOwner)>& ended, std::string_view reason,
                          std::vector<script::CompletionRef>& recorded)
{
    std::erase_if(playbacks_, [&](Playback& playback) {
        if (playback.owner == script::noExecutionOwner || !ended(playback.owner)) return false;
        if (playback.instance.isValid() && !playback.ended) device_->stop(playback.instance);
        if (playback.token && playback.token->isPending()) {
            playback.token->recordCancelled(std::string(reason));
            recorded.push_back(playback.token);
        }
        return true;
    });
}

} // namespace schuimm::adventure

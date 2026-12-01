#include "Adventure/MusicPlayer.h"

#include <algorithm>
#include <utility>

namespace schuimm::adventure {

MusicPlayer::MusicPlayer(GameAudio& audio)
    : audio_(audio)
{
}

MusicPlayer::~MusicPlayer()
{
    release(incoming_);
    release(outgoing_);
}

Status MusicPlayer::start(Voice& voice, std::string_view id, float gain)
{
    GameAudio::Settings settings;
    settings.loop = true;
    settings.bus = AudioBus::Music;
    settings.volume = gain;
    settings.stream = true;
    // Music belongs to no script: only this player stops it (and the session's end).
    auto sound = audio_.play(id, script::noExecutionOwner, settings);
    if (!sound) return std::unexpected(sound.error());
    voice.active = true;
    voice.track = std::string(id);
    voice.sound = *sound;
    voice.gain = gain;
    voice.target = gain;
    voice.rate = 0.0;
    return {};
}

void MusicPlayer::release(Voice& voice)
{
    if (voice.active) audio_.stop(voice.sound);
    voice = Voice{};
}

void MusicPlayer::fade(Voice& voice, float target, double seconds)
{
    voice.target = target;
    voice.rate = seconds > 0.0 ? 1.0 / seconds : 0.0;
    if (seconds <= 0.0) voice.gain = target;
    apply(voice);
}

void MusicPlayer::apply(const Voice& voice)
{
    audio_.setVolume(voice.sound, voice.gain);
}

Status MusicPlayer::play(std::string_view id, double fadeSeconds)
{
    if (id == track_) return {}; // The logical track already: whatever it is doing goes on.
    if (outgoing_.active && outgoing_.track == id) {
        // Still fading out: it comes back from where it is, without restarting.
        std::swap(incoming_, outgoing_);
    } else {
        // Start the new track first: if it cannot play, nothing changes.
        Voice next;
        if (auto started = start(next, id, fadeSeconds > 0.0 ? 0.0f : 1.0f); !started) return started;
        release(outgoing_);
        std::swap(outgoing_, incoming_);
        std::swap(incoming_, next);
    }
    resume(); // Another track while paused resumes the music.
    track_ = std::string(id);
    fade(incoming_, 1.0f, fadeSeconds);
    if (outgoing_.active) {
        fade(outgoing_, 0.0f, fadeSeconds);
        if (outgoing_.gain <= 0.0f) release(outgoing_);
    }
    return {};
}

void MusicPlayer::stop(double fadeSeconds)
{
    track_.clear();
    if (incoming_.active) {
        release(outgoing_);
        std::swap(outgoing_, incoming_);
    }
    if (outgoing_.active) {
        fade(outgoing_, 0.0f, fadeSeconds);
        if (outgoing_.gain <= 0.0f) release(outgoing_);
    }
    if (!outgoing_.active) paused_ = false; // Nothing left to pause.
}

void MusicPlayer::pause()
{
    if (paused_ || (!incoming_.active && !outgoing_.active)) return;
    paused_ = true;
    if (incoming_.active) audio_.pause(incoming_.sound);
    if (outgoing_.active) audio_.pause(outgoing_.sound);
}

void MusicPlayer::resume()
{
    if (!paused_) return;
    paused_ = false;
    if (incoming_.active) audio_.resume(incoming_.sound);
    if (outgoing_.active) audio_.resume(outgoing_.sound);
}

Status MusicPlayer::restart()
{
    if (track_.empty()) return {};
    Voice next;
    if (auto started = start(next, track_, 1.0f); !started) return started;
    release(outgoing_);
    release(incoming_);
    paused_ = false;
    std::swap(incoming_, next);
    return {};
}

void MusicPlayer::update(double deltaSeconds)
{
    if (paused_ || deltaSeconds <= 0.0) return;
    const auto advance = [&](Voice& voice) {
        if (!voice.active || voice.gain == voice.target) return;
        const auto step = static_cast<float>(voice.rate * deltaSeconds);
        voice.gain = voice.gain < voice.target ? std::min(voice.target, voice.gain + step)
                                               : std::max(voice.target, voice.gain - step);
        apply(voice);
    };
    advance(incoming_);
    advance(outgoing_);
    if (outgoing_.active && outgoing_.gain <= 0.0f) release(outgoing_); // Faded out: stopped and released.
}

int MusicPlayer::voiceCount() const noexcept
{
    return (incoming_.active ? 1 : 0) + (outgoing_.active ? 1 : 0);
}

std::optional<MusicPlayer::VoiceState> MusicPlayer::incoming() const
{
    if (!incoming_.active) return std::nullopt;
    return VoiceState{incoming_.track, incoming_.sound, incoming_.gain};
}

std::optional<MusicPlayer::VoiceState> MusicPlayer::outgoing() const
{
    if (!outgoing_.active) return std::nullopt;
    return VoiceState{outgoing_.track, outgoing_.sound, outgoing_.gain};
}

} // namespace schuimm::adventure

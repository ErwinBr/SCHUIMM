#include "Adventure/MusicPlayer.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace schuimm::adventure {

MusicPlayer::MusicPlayer(GameAudio& audio)
    : audio_(audio)
{
}

MusicPlayer::~MusicPlayer()
{
    for (Voice& voice : voices_) release(voice);
}

Status MusicPlayer::start(Voice& voice, std::string_view id, float gain)
{
    GameAudio::Settings settings;
    settings.loop = true;
    settings.bus = AudioBus::Music;
    settings.volume = gain;
    settings.stream = true;
    settings.requireVoice = true; // Never replace music by music nobody hears.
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
    // The whole remaining distance in `seconds`, wherever the gain is now.
    voice.rate = seconds > 0.0 ? std::abs(static_cast<double>(target - voice.gain)) / seconds : 0.0;
    if (seconds <= 0.0) voice.gain = target;
    apply(voice);
}

void MusicPlayer::apply(const Voice& voice)
{
    audio_.setVolume(voice.sound, voice.gain);
}

const MusicPlayer::Voice* MusicPlayer::current() const
{
    if (track_.empty()) return nullptr;
    for (const Voice& voice : voices_) {
        if (voice.active && voice.track == track_) return &voice;
    }
    return nullptr;
}

Status MusicPlayer::play(std::string_view id, double fadeSeconds)
{
    if (id == track_) return {}; // The logical track already: whatever it is doing goes on.
    Voice* chosen = nullptr;
    for (Voice& voice : voices_) {
        if (voice.active && voice.track == id) chosen = &voice; // Still fading out: it comes back.
    }
    if (chosen == nullptr) {
        // The new voice starts first: if the device has no voice for it, nothing changes.
        Voice next;
        if (auto started = start(next, id, fadeSeconds > 0.0 ? 0.0f : 1.0f); !started) return started;
        // Its place: a free slot, or the quieter of the two (it stops at once). On a tie the one
        // that is not the logical track goes.
        Voice* slot = nullptr;
        for (Voice& voice : voices_) {
            if (!voice.active) slot = &voice;
        }
        if (slot == nullptr) {
            const Voice* logical = current();
            Voice& a = voices_[0];
            Voice& b = voices_[1];
            if (a.gain != b.gain) {
                slot = a.gain < b.gain ? &a : &b;
            } else {
                slot = &a == logical ? &b : &a;
            }
            release(*slot);
        }
        std::swap(*slot, next);
        chosen = slot;
        if (paused_) audio_.pause(chosen->sound); // resume() below resumes every voice together.
    }
    resume(); // Another track while paused resumes the music.
    track_ = std::string(id);
    fade(*chosen, 1.0f, fadeSeconds);
    for (Voice& voice : voices_) {
        if (&voice == chosen || !voice.active) continue;
        fade(voice, 0.0f, fadeSeconds);
        if (voice.gain <= 0.0f) release(voice);
    }
    return {};
}

void MusicPlayer::stop(double fadeSeconds)
{
    track_.clear();
    // Every voice fades out from where it is: a crossfade in progress fades out as a whole.
    for (Voice& voice : voices_) {
        if (!voice.active) continue;
        fade(voice, 0.0f, fadeSeconds);
        if (voice.gain <= 0.0f) release(voice);
    }
    if (voiceCount() == 0) paused_ = false; // Nothing left to pause.
}

void MusicPlayer::pause()
{
    if (paused_ || voiceCount() == 0) return;
    paused_ = true;
    for (const Voice& voice : voices_) {
        if (voice.active) audio_.pause(voice.sound);
    }
}

void MusicPlayer::resume()
{
    if (!paused_) return;
    paused_ = false;
    for (const Voice& voice : voices_) {
        if (voice.active) audio_.resume(voice.sound);
    }
}

Status MusicPlayer::restart()
{
    if (track_.empty()) return {};
    Voice next;
    if (auto started = start(next, track_, 1.0f); !started) return started; // Nothing changes.
    for (Voice& voice : voices_) release(voice);
    paused_ = false;
    std::swap(voices_[0], next);
    return {};
}

void MusicPlayer::update(double deltaSeconds)
{
    if (paused_ || deltaSeconds <= 0.0) return;
    for (Voice& voice : voices_) {
        if (!voice.active || voice.gain == voice.target) continue;
        const auto step = static_cast<float>(voice.rate * deltaSeconds);
        if (std::abs(voice.target - voice.gain) <= step + 1e-5f) {
            voice.gain = voice.target; // Arrived (without float residue that would never reach 0).
        } else {
            voice.gain += voice.gain < voice.target ? step : -step;
        }
        apply(voice);
        if (voice.target <= 0.0f && voice.gain <= 0.0f) release(voice); // Faded out: stopped and released.
    }
}

MusicPlayer::Saved MusicPlayer::capture() const
{
    Saved saved;
    saved.track = track_;
    saved.paused = paused_;
    for (std::size_t i = 0; i < voices_.size(); ++i) {
        const Voice& voice = voices_[i];
        saved.voices[i] = {voice.active, voice.track, voice.sound, voice.gain, voice.target, voice.rate};
    }
    return saved;
}

void MusicPlayer::restore(const Saved& saved)
{
    track_ = saved.track;
    paused_ = saved.paused;
    for (std::size_t i = 0; i < voices_.size(); ++i) {
        const SavedVoice& voice = saved.voices[i];
        voices_[i] = voice.active ? Voice{true, voice.track, voice.sound, voice.gain, voice.target, voice.rate} : Voice{};
    }
}

int MusicPlayer::voiceCount() const noexcept
{
    return static_cast<int>(std::count_if(voices_.begin(), voices_.end(), [](const Voice& v) { return v.active; }));
}

std::optional<MusicPlayer::VoiceState> MusicPlayer::state(const Voice* voice)
{
    if (voice == nullptr || !voice->active) return std::nullopt;
    return VoiceState{voice->track, voice->sound, voice->gain};
}

std::optional<MusicPlayer::VoiceState> MusicPlayer::incoming() const
{
    return state(current());
}

std::optional<MusicPlayer::VoiceState> MusicPlayer::outgoing() const
{
    const Voice* logical = current();
    // The louder of the voices that are not the logical track.
    const Voice* best = nullptr;
    for (const Voice& voice : voices_) {
        if (!voice.active || &voice == logical) continue;
        if (best == nullptr || voice.gain > best->gain) best = &voice;
    }
    return state(best);
}

} // namespace schuimm::adventure

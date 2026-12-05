#pragma once

// The game session's one logical music channel (Audio.md, "Music"). Music belongs to the session:
// it survives room changes and stops when the session ends; no room starts or stops it.
//
// Internally the music plays on at most two looping, streamed playbacks (voices) on the MUSIC
// bus: the logical track's voice and, during a crossfade or a fade-out, one that is fading out.
// Fades are linear ramps of each voice's own volume, set once per update and smoothed per audio
// buffer by the mixer, so they combine with the MUSIC and MASTER bus volumes by multiplication.
//
// Rules:
//   * play(id) for the logical track does nothing: not while it fades in, not while paused.
//   * play(id) for another track fades it in while every other voice fades out. A track that is
//     still fading out comes back from its current gain without restarting. A new track that
//     needs a voice while both are in use takes the place of the quieter one, which stops at once.
//   * stop() fades every voice out; the logical track is "" at once.
//   * A fade of `seconds` takes that long from wherever the voice's gain is; 0 is immediate.
//   * Pausing pauses both voices and their fades; a request for another track resumes.
//   * A request that cannot get a voice from the device is refused (an error) and changes
//     nothing. Without a device the voices are simulated, as every playback is.

#include "Adventure/GameAudio.h"
#include "Core/Common/Error.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::adventure {

class MusicPlayer {
public:
    explicit MusicPlayer(GameAudio& audio);
    ~MusicPlayer(); // Stops both voices.
    MusicPlayer(const MusicPlayer&) = delete;
    MusicPlayer& operator=(const MusicPlayer&) = delete;

    // `fadeSeconds` must be finite and >= 0 (checked by the natives).
    [[nodiscard]] Status play(std::string_view id, double fadeSeconds);
    void stop(double fadeSeconds);
    void pause();
    void resume();
    // Starts the logical track again from the beginning at full gain (playing); nothing without one.
    [[nodiscard]] Status restart();

    [[nodiscard]] const std::string& track() const noexcept { return track_; } // "" without one.
    [[nodiscard]] bool isPaused() const noexcept { return paused_; }

    // Advances the fades (AdventureRuntime::update, before GameAudio::update).
    void update(double deltaSeconds);

    // Tests: the playbacks in use (0 to 2) and their gains.
    [[nodiscard]] int voiceCount() const noexcept;
    struct VoiceState {
        std::string track;
        script::ObjectRef sound;
        float gain = 0.0f;
    };
    // The logical track's voice, and the other voice (fading out).
    [[nodiscard]] std::optional<VoiceState> incoming() const;
    [[nodiscard]] std::optional<VoiceState> outgoing() const;

    // Session snapshots: the logical track, the pause and both voices (their playbacks are
    // GameAudio's and are restored there first, with their volumes).
    struct SavedVoice {
        bool active = false;
        std::string track;
        script::ObjectRef sound;
        float gain = 0.0f;
        float target = 0.0f;
        double rate = 0.0;
    };
    struct Saved {
        std::string track;
        bool paused = false;
        std::array<SavedVoice, 2> voices;
    };
    [[nodiscard]] Saved capture() const;
    void restore(const Saved& saved);

private:
    // Plain members with a flag, not std::optional: GCC -O3 misreads moved optionals of strings
    // as uninitialised (-Wmaybe-uninitialized).
    struct Voice {
        bool active = false;
        std::string track;
        script::ObjectRef sound;
        float gain = 0.0f;
        float target = 0.0f;
        double rate = 0.0; // Gain per second towards the target.
    };

    [[nodiscard]] Status start(Voice& voice, std::string_view id, float gain);
    void release(Voice& voice);
    void fade(Voice& voice, float target, double seconds);
    void apply(const Voice& voice);
    [[nodiscard]] const Voice* current() const;
    [[nodiscard]] static std::optional<VoiceState> state(const Voice* voice);

    GameAudio& audio_;
    std::string track_;
    std::array<Voice, 2> voices_;
    bool paused_ = false;
};

} // namespace schuimm::adventure

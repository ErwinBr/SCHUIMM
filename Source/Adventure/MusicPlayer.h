#pragma once

// The game session's one logical music channel (Audio.md, "Music"). Music belongs to the session:
// it survives room changes and stops when the session ends; no room starts or stops it.
//
// Internally a track plays on at most two looping, streamed playbacks on the MUSIC bus: the
// incoming voice (the logical track) and, during a crossfade or fade-out, the outgoing voice.
// Fades are linear ramps of each voice's own volume, set once per update and smoothed per audio
// buffer by the mixer, so they combine with the MUSIC and MASTER bus volumes by multiplication.
//
// Rules:
//   * play(id) for the logical track does nothing: not while it fades in, not while paused.
//   * play(id) for another track: the old incoming voice fades out from its current gain while
//     the new one fades in; an older outgoing voice is dropped at once. A track that is still
//     fading out (after stop() or a crossfade) is not restarted: it fades back in from its gain.
//   * A fade of `seconds` moves a voice's gain by 1/seconds per second; 0 is immediate.
//   * Pausing pauses both voices and their fades; a request for another track resumes.

#include "Adventure/GameAudio.h"
#include "Core/Common/Error.h"

#include <optional>
#include <string>
#include <string_view>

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
    [[nodiscard]] std::optional<VoiceState> incoming() const;
    [[nodiscard]] std::optional<VoiceState> outgoing() const;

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

    GameAudio& audio_;
    std::string track_;
    Voice incoming_;
    Voice outgoing_;
    bool paused_ = false;
};

} // namespace schuimm::adventure

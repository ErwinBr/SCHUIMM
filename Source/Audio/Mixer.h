#pragma once

#include "Audio/Sound.h"
#include "Audio/StreamBuffer.h"

#include <array>
#include <atomic>
#include <cstdint>

namespace schuimm {

// The category a playback is mixed in. Its gain is the playback's volume times its bus volume
// times the master volume (Audio.md, "Buses").
enum class AudioBus : std::uint8_t { Effects, Speech, Music };
inline constexpr int audioBusCount = 3;
[[nodiscard]] const char* toString(AudioBus bus) noexcept;

// The real-time half of the audio system. mix() runs on the audio thread; every other member
// is for the main thread. They share fixed per-voice state through atomics, so mix() never
// blocks, allocates, frees memory or performs I/O, and nothing the main thread sets can be
// lost: there is no queue that could fill up.
//
// Protocol (see Documentation/Architecture/Audio.md, "Threading model"):
// * Controls are state, not events: the desired run state (playing, paused, stopped), volume
//   and pan of each voice, the bus volumes, the master volume and "all paused". mix() reads the
//   latest values once per period; earlier values are simply superseded. Gains are ramped over
//   one period, so changes never click.
// * A playback is published with start(): its source (a whole Sound or a StreamBuffer), loop
//   flag, bus, volume, pan and run state are written first, then its generation (release).
//   mix() starts a playback whenever a voice's generation differs from the one it last started
//   there.
// * The main thread may call start() for a voice only after endedGeneration(voice) equals the
//   voice's previous generation (or nothing was ever played on it), and only with a different
//   generation. mix() writes the ended generation only after it has started and finished that
//   playback, so a published playback can never be overwritten before mix() has seen it.
//
// Voices refer to sounds and stream buffers by raw pointer; keeping each alive while a voice may
// still read it is the job of the owner (AudioDevice), which releases them only after the
// voice's ended generation shows that mix() has let go.
//
// Pan is a balance: at 0 both channels keep their gain (a stereo recording plays exactly as
// recorded); towards +1 the left channel fades out linearly, towards -1 the right one. Sounds
// are stereo by the time they play (mono is duplicated when converted), so the same law applies.
class Mixer {
public:
    static constexpr int voiceCount = 32;
    static constexpr int channels = 2;
    // Streaming voices read their buffer in pieces of this many frames.
    static constexpr std::uint32_t streamChunkFrames = 1024;

    enum class Control : std::uint8_t { Stopped, Playing, Paused };

    struct Playback {
        const Sound* sound = nullptr;  // A whole sound, or
        StreamBuffer* stream = nullptr; // a streaming buffer the main thread keeps filled.
        float volume = 1.0f;
        float pan = 0.0f;
        AudioBus bus = AudioBus::Effects;
        bool loop = false; // Whole sounds only (a stream loops by its producer).
        bool paused = false;
        std::uint32_t startFrame = 0; // Whole sounds: the first frame played (< the sound's length).
    };

    // Where a voice's playback is, as mix() last left it (packed in one lock-free word).
    // `generation` is the playback it belongs to: a different one means mix() has not started
    // the voice's current playback yet. `frame` is the next frame of a whole sound, or the number
    // of device frames a stream has consumed so far (modulo 2^32).
    struct Position {
        std::uint32_t generation = 0;
        std::uint32_t frame = 0;
    };

    // --- Main thread -----------------------------------------------------------------------
    // Publishes a new playback on `voice` (see the protocol above).
    void start(int voice, std::uint32_t generation, const Playback& playback) noexcept;
    // Desired state, volume and pan of the voice's current playback.
    void setControl(int voice, Control control) noexcept;
    void setVolume(int voice, float volume) noexcept;
    void setPan(int voice, float pan) noexcept;
    void setBusVolume(AudioBus bus, float volume) noexcept
    {
        busVolumes_[static_cast<std::size_t>(bus)].store(volume, std::memory_order_relaxed);
    }
    void setMasterVolume(float volume) noexcept { masterVolume_.store(volume, std::memory_order_relaxed); }
    void setAllPaused(bool paused) noexcept { allPaused_.store(paused, std::memory_order_relaxed); }
    // The generation of the voice's last playback that mix() has finished with (ended
    // naturally or was stopped). The voice's sound is no longer read once this equals the
    // generation that was played.
    [[nodiscard]] std::uint32_t endedGeneration(int voice) const noexcept
    {
        return ended_[static_cast<std::size_t>(voice)].load(std::memory_order_acquire);
    }

    [[nodiscard]] Position position(int voice) const noexcept
    {
        const std::uint64_t packed = positions_[static_cast<std::size_t>(voice)].load(std::memory_order_acquire);
        return {static_cast<std::uint32_t>(packed), static_cast<std::uint32_t>(packed >> 32)};
    }

    // --- Audio thread ----------------------------------------------------------------------
    // Writes `frames` interleaved stereo frames to `out` (overwriting it).
    void mix(float* out, std::uint32_t frames) noexcept;

private:
    // Written by the main thread, read by mix().
    struct Shared {
        std::atomic<std::uint32_t> generation{0}; // published last; 0 = nothing played yet
        std::atomic<const Sound*> sound{nullptr};
        std::atomic<StreamBuffer*> stream{nullptr};
        std::atomic<bool> loop{false};
        std::atomic<AudioBus> bus{AudioBus::Effects};
        std::atomic<Control> control{Control::Stopped};
        std::atomic<float> volume{1.0f};
        std::atomic<float> pan{0.0f};
        std::atomic<std::uint32_t> startFrame{0};
    };

    // Owned by mix().
    struct Voice {
        const Sound* sound = nullptr;
        StreamBuffer* stream = nullptr;
        std::size_t position = 0;     // next frame (whole sounds)
        std::uint32_t consumed = 0;   // device frames read from the stream (wraps)
        std::uint32_t generation = 0; // last playback started on this voice
        float gainLeft = 1.0f;        // gains reached at the end of the previous buffer
        float gainRight = 1.0f;
        AudioBus bus = AudioBus::Effects;
        bool loop = false;
        bool active = false;
    };

    static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
    static_assert(std::atomic<const Sound*>::is_always_lock_free);
    static_assert(std::atomic<StreamBuffer*>::is_always_lock_free);
    static_assert(std::atomic<bool>::is_always_lock_free);
    static_assert(std::atomic<AudioBus>::is_always_lock_free);
    static_assert(std::atomic<Control>::is_always_lock_free);
    static_assert(std::atomic<float>::is_always_lock_free);
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

    void end(Voice& voice, int index) noexcept;
    void publishPosition(const Voice& voice, int index) noexcept;
    // The left and right gain a voice is heading for: volume x bus x balance.
    [[nodiscard]] std::pair<float, float> targetGains(const Shared& shared, AudioBus bus) const noexcept;

    std::array<Shared, voiceCount> shared_{};
    std::array<Voice, voiceCount> voices_{};
    std::array<std::atomic<std::uint32_t>, voiceCount> ended_{}; // audio -> main
    std::array<std::atomic<std::uint64_t>, voiceCount> positions_{}; // audio -> main (Position)
    std::array<std::atomic<float>, audioBusCount> busVolumes_{1.0f, 1.0f, 1.0f};
    std::atomic<float> masterVolume_{1.0f};
    std::atomic<bool> allPaused_{false};
    float masterGain_ = 1.0f; // owned by mix()
    std::array<float, streamChunkFrames * channels> scratch_{}; // owned by mix()
};

} // namespace schuimm

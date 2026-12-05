#pragma once

#include "Audio/Mixer.h"
#include "Audio/Sound.h"
#include "Core/Audio/SoundData.h"
#include "Core/Common/Error.h"
#include "Core/Logging/Logger.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>
#include <string>

namespace schuimm {

// The platform side of audio output: opens an output stream and calls the render callback
// from its own (real-time) thread. Implemented by MiniaudioBackend; tests use a manual one.
class AudioBackend {
public:
    // Fills `frames` interleaved stereo float frames. Called on the backend's audio thread.
    using RenderCallback = void (*)(void* user, float* out, std::uint32_t frames);

    virtual ~AudioBackend() = default;
    virtual Status start(RenderCallback callback, void* user) = 0;
    // After stop() returns the callback is not running and will not be called again.
    virtual void stop() = 0;
    [[nodiscard]] virtual int sampleRate() const = 0;
    [[nodiscard]] virtual std::string backendName() const = 0;
    [[nodiscard]] virtual std::string deviceName() const = 0;
};

enum class PlaybackState {
    Stopped,
    Playing,
    Paused,
};

[[nodiscard]] const char* toString(PlaybackState state) noexcept;

struct PlaybackSettings {
    float volume = 1.0f; // linear gain, >= 0
    bool loop = false;
    bool startPaused = false;
    float pan = 0.0f;    // -1 (left) .. 0 (as recorded) .. 1 (right); clamped
    AudioBus bus = AudioBus::Effects;
    // Where in the recording the playback starts, in seconds (a restored playback). Past the end
    // it ends at once; a looping playback starts at the same place within its loop.
    double startSeconds = 0.0;
};

// A recording decoded a little at a time for a streaming playback (AudioDevice::stream). Main
// thread only: AudioDevice::update() reads it to keep the playback's buffer filled.
class AudioStreamSource {
public:
    virtual ~AudioStreamSource() = default;
    [[nodiscard]] virtual int channels() const = 0;   // 1 or 2
    [[nodiscard]] virtual int sampleRate() const = 0;
    // Up to `frames` interleaved frames; fewer only at the end (0 once it is over).
    [[nodiscard]] virtual std::size_t read(float* out, std::size_t frames) = 0;
    // Back to the start (for looping); false if impossible (the stream then ends).
    [[nodiscard]] virtual bool rewind() = 0;
    // To source frame `frame` (a playback that starts part-way); false if impossible.
    [[nodiscard]] virtual bool seek(std::size_t frame) { return frame == 0 && rewind(); }
    // Frames in the whole recording; 0 if unknown.
    [[nodiscard]] virtual std::size_t frameCount() const { return 0; }
    // Whether the source ended because its data is damaged (not at its real end). A damaged
    // stream ends, without looping, and the device logs a warning naming it.
    [[nodiscard]] virtual bool failed() const { return false; }
    [[nodiscard]] virtual std::string_view name() const { return {}; }
};

// Handle of one playback. A value: copying it does not copy the playback. Once the playback
// has ended the handle is stale: state() reports Stopped and control calls do nothing.
struct SoundInstance {
    static constexpr std::uint32_t invalidVoice = 0xFFFFFFFFu;
    std::uint32_t voice = invalidVoice;
    std::uint32_t generation = 0;

    [[nodiscard]] bool isValid() const noexcept { return voice != invalidVoice; }
    friend bool operator==(const SoundInstance&, const SoundInstance&) = default;
};

// Audio output: owns the backend stream and the mixer, and manages playbacks.
//
// Threading: every member function must be called from one thread (the main thread). Mixing
// runs on the backend's audio thread, which only executes Mixer::mix(); see Mixer for how the
// two communicate without locks. Nothing here blocks on the audio thread, so playback control
// never stalls the main loop, and no control call can be lost: each one sets state that the
// next audio period applies. state() and volume() report that state.
//
// Ownership: sounds are shared (std::shared_ptr<const Sound>). A playing voice keeps its sound
// alive; it is released by update() on the main thread once the audio thread has finished with
// it, never on the audio thread. Sounds do not reference the device and may outlive it.
// The device must be destroyed before the platform layer; destruction stops the stream first.
//
// Up to Mixer::voiceCount sounds play at the same time; play() returns an invalid instance when
// all voices are busy.
class AudioDevice {
public:
    // Starts `backend`. `logger` must outlive the device.
    [[nodiscard]] static Result<std::unique_ptr<AudioDevice>> create(std::unique_ptr<AudioBackend> backend, Logger& logger);
    ~AudioDevice();

    AudioDevice(const AudioDevice&) = delete;
    AudioDevice& operator=(const AudioDevice&) = delete;

    [[nodiscard]] int sampleRate() const noexcept { return sampleRate_; }
    [[nodiscard]] const std::string& backendName() const noexcept { return backendName_; }
    [[nodiscard]] const std::string& deviceName() const noexcept { return deviceName_; }

    // Converts decoded data to the device format (stereo, device sample rate; linear
    // resampling). Main thread work: call it at load time, not per frame.
    [[nodiscard]] Result<std::shared_ptr<const Sound>> createSound(const SoundData& data) const;

    [[nodiscard]] SoundInstance play(std::shared_ptr<const Sound> sound, PlaybackSettings settings = {});
    // Plays a recording decoded while it plays: about `bufferSeconds` of it is kept decoded
    // ahead (update() refills it), never the whole. It is converted to the device format on the
    // way (linear resampling). Looping rewinds the source. An invalid instance when all voices
    // are busy or the source is unusable.
    [[nodiscard]] SoundInstance stream(std::unique_ptr<AudioStreamSource> source, PlaybackSettings settings = {},
                                       double bufferSeconds = 1.0);
    void stop(SoundInstance instance);
    void pause(SoundInstance instance);
    void resume(SoundInstance instance);
    void setVolume(SoundInstance instance, float volume);
    void setPan(SoundInstance instance, float pan);
    [[nodiscard]] PlaybackState state(SoundInstance instance) const;
    [[nodiscard]] float volume(SoundInstance instance) const;
    [[nodiscard]] float pan(SoundInstance instance) const;
    // How often a streaming playback found its buffer empty before its end (diagnostics, tests).
    [[nodiscard]] std::uint32_t underruns(SoundInstance instance) const;
    // Where the playback is in its recording, in seconds: what has been heard, never what a
    // stream has decoded ahead. Within the current iteration of a looping whole sound; a
    // looping stream counts on past its end (the caller wraps it by the recording's duration).
    // Empty for a playback that ended (or a stale handle).
    [[nodiscard]] std::optional<double> playbackPosition(SoundInstance instance) const;

    void setBusVolume(AudioBus bus, float volume);
    [[nodiscard]] float busVolume(AudioBus bus) const noexcept { return busVolumes_[static_cast<std::size_t>(bus)]; }

    void setMasterVolume(float volume);
    [[nodiscard]] float masterVolume() const noexcept { return masterVolume_; }
    void stopAll();
    // Silences all output without changing the playbacks' own state (e.g. while suspended).
    void pauseAll();
    void resumeAll();
    [[nodiscard]] bool isPausedAll() const noexcept { return pausedAll_; }

    // Refills the streaming playbacks' buffers, collects playbacks that ended and releases their
    // sounds and sources. Call once per frame.
    void update();

    // Playbacks that have not ended (playing or paused).
    [[nodiscard]] int activeVoiceCount() const noexcept;

private:
    // A streaming playback's producer side: its source and the conversion state.
    struct Streaming {
        std::unique_ptr<AudioStreamSource> source;
        std::unique_ptr<StreamBuffer> buffer;
        std::vector<float> pending;   // Source frames decoded, as stereo, not yet converted.
        std::vector<float> chunk;     // fill()'s scratch buffers, kept so filling allocates nothing
        std::vector<float> converted; // once they have grown to their working size.
        double position = 0.0;      // In `pending`, in source frames.
        double ratio = 1.0;         // Source frames per device frame.
        double startSeconds = 0.0;  // Where in the recording the playback started.
        std::uint64_t consumed = 0; // Device frames the mixer had read at the last update(),
        std::uint32_t lastConsumed = 0; // extended from its wrapping 32-bit count.
        bool loop = false;
        bool sourceEnded = false;
    };

    struct VoiceSlot {
        std::shared_ptr<const Sound> sound; // keeps the sound alive while the mixer may read it
        std::unique_ptr<Streaming> streaming; // the same for a streaming playback
        std::uint32_t generation = 0;
        std::uint32_t startFrame = 0; // A whole sound's first frame.
        PlaybackState state = PlaybackState::Stopped;
        float volume = 1.0f;
        float pan = 0.0f;
        bool inUse = false; // until the mixer confirmed it is done with the sound
    };

    AudioDevice(std::unique_ptr<AudioBackend> backend, Logger& logger);
    static void render(void* user, float* out, std::uint32_t frames);
    VoiceSlot* slotFor(SoundInstance instance);
    [[nodiscard]] std::optional<std::uint32_t> freeVoice();
    SoundInstance publish(std::uint32_t voice, const PlaybackSettings& settings, std::uint32_t startFrame = 0);
    void fill(Streaming& streaming);
    [[nodiscard]] const VoiceSlot* slotFor(SoundInstance instance) const;

    std::unique_ptr<AudioBackend> backend_;
    Logger& logger_;
    std::unique_ptr<Mixer> mixer_; // on the heap: its address is shared with the audio thread
    std::array<VoiceSlot, Mixer::voiceCount> slots_{};
    std::uint32_t nextGeneration_ = 1;
    float masterVolume_ = 1.0f;
    std::array<float, audioBusCount> busVolumes_{1.0f, 1.0f, 1.0f};
    bool pausedAll_ = false;
    bool started_ = false;
    int sampleRate_ = 0;
    std::string backendName_;
    std::string deviceName_;
};

} // namespace schuimm

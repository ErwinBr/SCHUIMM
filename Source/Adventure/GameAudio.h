#pragma once

// The recordings of a game session (GameResource::audio) and their playbacks (Audio.md,
// "Adventure audio"). A script's `sound` value is a playback handle: a process-unique id that is
// never reused, so a stale handle can never control a newer playback.
//
//   * Recordings are loaded when first played, never at startup. A WAV file and a short Ogg
//     Vorbis file are decoded whole (and cached); a long Ogg Vorbis file is streamed: only its
//     compressed bytes and about a second of decoded audio are in memory while it plays.
//   * With an AudioDevice playbacks are heard; without one (headless sessions, tests) they are
//     simulated: they run silently on the game clock for the recording's duration, so scripts
//     behave the same. With a device whose voices are all busy, a playback is either refused
//     (Settings::requireVoice, for music) or simulated with a warning (effects, voices); callers
//     that need to know ask isAudible() (speech shows its text instead).
//   * Each playback belongs to the execution owner of the coroutine that started it. When that
//     owner ends (its room is destroyed, the session ends) the playback stops and waits on it
//     are cancelled. Finishing the coroutine itself stops nothing.
//   * A playback that ended (naturally or stopped) is forgotten once its waiters are told:
//     queries on its handle report a terminal playback.
//   * Game pausing: a playback started with a pause context (Settings::pause, the context of the
//     coroutine or speech line that started it) is frozen while that context is (the freeze
//     predicate, set by the session). Freezing is separate from pause()/resume(): the voice is
//     held while either applies, so resume() during a game pause does not unfreeze it, and a
//     game resume does not undo pause(). Music has no pause context and never freezes.

#include "Adventure/GameResource.h"
#include "Audio/AudioDevice.h"
#include "Core/Logging/Logger.h"
#include "Core/Common/Error.h"
#include "Resource/AssetLocator.h"
#include "Script/Runtime/Completion.h"
#include "Script/Runtime/RuntimeTypes.h"
#include "Script/Runtime/Value.h"

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::adventure {

// The script enum AudioBus: MASTER, MUSIC, EFFECTS, SPEECH (in this order).
enum class ScriptAudioBus : std::uint8_t { Master, Music, Effects, Speech };

class GameAudio {
public:
    // Ogg Vorbis files larger than this are streamed instead of decoded whole.
    static constexpr std::size_t streamThresholdBytes = 256 * 1024;

    GameAudio(const AssetLocator& locator, std::vector<AudioDefinition> recordings, AudioDevice* device,
              Logger* logger = nullptr);
    ~GameAudio();
    GameAudio(const GameAudio&) = delete;
    GameAudio& operator=(const GameAudio&) = delete;

    [[nodiscard]] bool contains(std::string_view id) const;
    [[nodiscard]] AudioDevice* device() const noexcept { return device_; }

    struct Settings {
        bool loop = false;
        AudioBus bus = AudioBus::Effects;
        float volume = 1.0f;
        float pan = 0.0f;
        bool stream = false;       // Always stream (music), whatever the file's size.
        bool requireVoice = false; // With a device: refuse (InvalidState) instead of simulating.
        std::optional<script::PauseContext> pause = std::nullopt; // Unset: never frozen (music).
    };
    // Whether a pause context is frozen now (AdventureContext::frozen); unset: nothing freezes.
    using FreezePredicate = std::function<bool(const script::PauseContext&)>;
    void setFreezePredicate(FreezePredicate frozen) { frozen_ = std::move(frozen); }
    // Frozen by the game pause now (as of the last syncFrozen() or update(), or since it started).
    [[nodiscard]] bool isFrozen(script::ObjectRef sound) const;
    // Starts a playback of recording `id` for `owner`. NotFound for an unknown id; the loader's
    // error for a file that cannot be read or decoded. When a device has no free voice the
    // playback is refused (requireVoice) or simulated for its duration with a warning.
    [[nodiscard]] Result<script::ObjectRef> play(std::string_view id, script::ExecutionOwner owner, const Settings& settings);

    // Controls: no effect on a playback that ended (or a handle the session never gave out).
    void stop(script::ObjectRef sound);
    void pause(script::ObjectRef sound);
    void resume(script::ObjectRef sound);
    void setVolume(script::ObjectRef sound, float volume);
    void setPan(script::ObjectRef sound, float pan);
    [[nodiscard]] bool isPlaying(script::ObjectRef sound) const;
    [[nodiscard]] bool isPaused(script::ObjectRef sound) const;
    [[nodiscard]] bool isLooping(script::ObjectRef sound) const;
    [[nodiscard]] bool isActive(script::ObjectRef sound) const; // Playing or paused.
    // Whether the playback is heard: false for a simulated one (no device, or no free voice).
    [[nodiscard]] bool isAudible(script::ObjectRef sound) const;
    [[nodiscard]] float volume(script::ObjectRef sound) const;  // 0 once ended.
    [[nodiscard]] float pan(script::ObjectRef sound) const;

    // A completion token that resolves when the playback ends (completed when it plays out or
    // is stopped, cancelled when its owner ends). Null for an ended playback.
    [[nodiscard]] script::CompletionRef endToken(script::ObjectRef sound);

    void setBusVolume(ScriptAudioBus bus, float volume);
    [[nodiscard]] float busVolume(ScriptAudioBus bus) const noexcept { return buses_[static_cast<std::size_t>(bus)]; }

    // Finds playbacks that ended (the device's state, or the game clock when silent) and
    // records their outcome in `recorded` (AdventureRuntime::update, before publish()).
    void update(double deltaSeconds, std::vector<script::CompletionRef>& recorded);
    // Holds or releases device voices to match the freeze predicate now (a pause change made by
    // a script), without advancing time or recording outcomes; update() also calls it first.
    void syncFrozen();
    // Stops and forgets every playback, music included (a session that stopped, which runs no
    // update() to collect them); their waits are cancelled with `reason`.
    void stopAll(std::string_view reason, std::vector<script::CompletionRef>& recorded);
    // Stops the playbacks of the owners `ended` selects; their waits are cancelled with
    // `reason` (recorded in `recorded`). Playbacks of noExecutionOwner (music) are left alone:
    // only their player stops them, and the destructor.
    void stopOwned(const std::function<bool(script::ExecutionOwner)>& ended, std::string_view reason,
                   std::vector<script::CompletionRef>& recorded);

    [[nodiscard]] std::size_t playbackCount() const noexcept { return playbacks_.size(); }

    // Session snapshots (Snapshots.md, "Audio"): a playback's logical state. `position` is where
    // it is in its recording, in seconds: what has been heard of an audible one, the game time it
    // ran of a simulated one; within the current iteration of a loop.
    struct Saved {
        script::ObjectRef handle;
        std::string recording;
        script::ExecutionOwner owner = script::noExecutionOwner;
        AudioBus bus = AudioBus::Effects;
        bool loop = false;
        bool stream = false;
        bool paused = false;
        bool ended = false; // Stopped or played out, its waits not yet told.
        float volume = 1.0f;
        float pan = 0.0f;
        double position = 0.0;
        std::optional<script::PauseContext> pause;
        script::CompletionRef token;
    };
    // The playbacks, in the order they were started.
    [[nodiscard]] std::vector<Saved> capture() const;
    // A recording's duration in seconds (decoding or reading its header once); validation.
    [[nodiscard]] Result<double> recordingDuration(std::string_view id);
    // Starts a playback again where it was, with the handle it is given: heard at its position
    // when a voice is free, simulated otherwise (music too); paused if it was. Frozen as the
    // freeze predicate says now.
    [[nodiscard]] Status restore(const Saved& saved);
    // The device instance of a playback (tests); invalid for a silent or ended one.
    [[nodiscard]] SoundInstance instance(script::ObjectRef sound) const;

private:
    struct Playback {
        script::ObjectRef handle;
        script::ExecutionOwner owner = script::noExecutionOwner;
        SoundInstance instance;     // Invalid: silent.
        AudioBus bus = AudioBus::Effects;
        bool loop = false;
        bool paused = false;        // pause()/resume().
        bool frozen = false;        // The game pause (see above).
        std::optional<script::PauseContext> pause;
        bool ended = false;         // Stopped or played out; removed at the next update().
        float volume = 1.0f;
        float pan = 0.0f;
        std::string recording;      // The recording's id.
        bool stream = false;        // Settings::stream.
        double duration = 0.0;      // The recording's, in seconds.
        double elapsed = 0.0;       // Silent playbacks: the position, in seconds.
        script::CompletionRef token;
    };
    struct Recording {
        const AudioDefinition* definition = nullptr;
        std::shared_ptr<const Sound> sound; // Decoded for this device (whole recordings).
        std::optional<double> duration;     // Seconds: the recording's own length (GameAudio::duration).
        std::optional<bool> streamed;
    };

    [[nodiscard]] Playback* find(script::ObjectRef sound);
    [[nodiscard]] const Playback* find(script::ObjectRef sound) const;
    [[nodiscard]] Result<Recording*> recording(std::string_view id);
    [[nodiscard]] Result<double> duration(Recording& recording);
    // play() and restore(): a playback of `id` with `handle`, starting at `startSeconds`.
    [[nodiscard]] Result<script::ObjectRef> start(std::string_view id, script::ExecutionOwner owner, const Settings& settings,
                                                  script::ObjectRef handle, double startSeconds, bool paused);
    void applyBusVolumes();
    [[nodiscard]] bool freezes(const Playback& playback) const;

    const AssetLocator& locator_;
    std::vector<AudioDefinition> definitions_;
    std::map<std::string, Recording, std::less<>> recordings_;
    AudioDevice* device_;
    Logger* logger_;
    std::vector<Playback> playbacks_;
    std::array<float, 4> buses_{1.0f, 1.0f, 1.0f, 1.0f};
    FreezePredicate frozen_;
};

} // namespace schuimm::adventure

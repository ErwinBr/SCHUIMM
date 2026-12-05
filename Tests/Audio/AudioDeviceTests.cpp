// Playback management and mixing, driven deterministically through a manual backend: the test
// plays the role of the audio thread by calling render(). No audio hardware is involved.

#include "Audio/AudioDevice.h"
#include "Core/Logging/LogSink.h"
#include "Core/Logging/Logger.h"
#include "TestFramework.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace schuimm;

namespace {

class ManualBackend final : public AudioBackend {
public:
    explicit ManualBackend(int rate, bool* stopped = nullptr)
        : rate_(rate)
        , stopped_(stopped)
    {
    }
    Status start(RenderCallback callback, void* user) override
    {
        callback_ = callback;
        user_ = user;
        return {};
    }
    void stop() override
    {
        if (stopped_ != nullptr) {
            *stopped_ = true;
        }
        callback_ = nullptr;
    }
    int sampleRate() const override { return rate_; }
    std::string backendName() const override { return "Manual"; }
    std::string deviceName() const override { return "test"; }

    // Runs one audio callback and returns its interleaved stereo output.
    std::vector<float> render(std::uint32_t frames)
    {
        std::vector<float> out(frames * 2, 99.0f);
        if (callback_ != nullptr) {
            callback_(user_, out.data(), frames);
        }
        return out;
    }

    // Runs one callback and returns its first (left) sample.
    float firstSample(std::uint32_t frames) { return render(frames)[0]; }

private:
    int rate_;
    bool* stopped_;
    RenderCallback callback_ = nullptr;
    void* user_ = nullptr;
};

struct Fixture {
    Logger logger{LogLevel::Error};
    ManualBackend* backend = nullptr;
    std::unique_ptr<AudioDevice> device;

    explicit Fixture(int rate = 1000)
    {
        auto created = std::make_unique<ManualBackend>(rate);
        backend = created.get();
        device = AudioDevice::create(std::move(created), logger).value();
    }

    // A sound whose frame i has the value i / 1000 (mono, so both channels).
    std::shared_ptr<const Sound> ramp(std::size_t frames)
    {
        std::vector<float> samples(frames);
        for (std::size_t i = 0; i < frames; ++i) samples[i] = static_cast<float>(i) / 1000.0f;
        return device->createSound(SoundData::create(1, device->sampleRate(), std::move(samples)).value()).value();
    }

    // A constant-valued sound of `frames` frames.
    std::shared_ptr<const Sound> constant(float value, std::size_t frames)
    {
        std::vector<float> samples(frames, value);
        return device->createSound(SoundData::create(1, device->sampleRate(), std::move(samples)).value()).value();
    }
};

} // namespace

SCHUIMM_TEST(AudioDevice_CreateSoundConvertsToStereoAtDeviceRate)
{
    Fixture f(2000);
    auto mono = f.device->createSound(SoundData::create(1, 2000, {0.1f, 0.2f}).value());
    REQUIRE(mono.has_value());
    CHECK_EQ((*mono)->frameCount(), std::size_t{2});
    CHECK_EQ((*mono)->data()[0], 0.1f);
    CHECK_EQ((*mono)->data()[1], 0.1f);

    // 1000 Hz -> 2000 Hz: twice the frames, linearly interpolated.
    auto upsampled = f.device->createSound(SoundData::create(2, 1000, {0.0f, 1.0f, 1.0f, 0.0f}).value());
    REQUIRE(upsampled.has_value());
    CHECK_EQ((*upsampled)->frameCount(), std::size_t{4});
    CHECK_EQ((*upsampled)->sampleRate(), 2000);
    CHECK_NEAR((*upsampled)->data()[2], 0.5, 1e-6); // halfway between frame 0 and 1 (left)
    CHECK_NEAR((*upsampled)->data()[3], 0.5, 1e-6);
    CHECK(!f.device->createSound(SoundData{}).has_value());
}

SCHUIMM_TEST(AudioDevice_PlaysAndEndsSounds)
{
    Fixture f;
    auto sound = f.constant(0.25f, 6);
    const SoundInstance instance = f.device->play(sound);
    REQUIRE(instance.isValid());
    CHECK(f.device->state(instance) == PlaybackState::Playing);
    CHECK_EQ(f.device->activeVoiceCount(), 1);

    auto out = f.backend->render(4);
    CHECK_EQ(out[0], 0.25f);
    CHECK_EQ(out[7], 0.25f);
    out = f.backend->render(4); // two frames left, then silence
    CHECK_EQ(out[2], 0.25f);
    CHECK_EQ(out[4], 0.0f);
    CHECK(f.device->state(instance) == PlaybackState::Stopped);

    // The device holds the sound until update() collects the finished voice.
    CHECK(sound.use_count() == 2);
    f.device->update();
    CHECK(sound.use_count() == 1);
    CHECK_EQ(f.device->activeVoiceCount(), 0);
}

SCHUIMM_TEST(AudioDevice_MixesSimultaneousSoundsWithVolumes)
{
    Fixture f;
    auto a = f.constant(0.25f, 100);
    auto b = f.constant(0.5f, 100);
    const SoundInstance first = f.device->play(a, {0.5f});
    const SoundInstance second = f.device->play(b);
    CHECK(!(first == second));
    auto out = f.backend->render(4);
    CHECK_NEAR(out[0], 0.25 * 0.5 + 0.5, 1e-6);

    f.device->setMasterVolume(0.5f);
    out = f.backend->render(4); // ramped over this buffer
    CHECK_NEAR(out[6], (0.125 + 0.5) * 0.5, 1e-6);
    out = f.backend->render(4);
    CHECK_NEAR(out[0], (0.125 + 0.5) * 0.5, 1e-6);

    f.device->setVolume(second, 0.0f);
    CHECK_EQ(f.device->volume(second), 0.0f);
    (void)f.backend->render(4);
    out = f.backend->render(4);
    CHECK_NEAR(out[0], 0.125 * 0.5, 1e-6);
    CHECK_EQ(f.device->masterVolume(), 0.5f);
}

SCHUIMM_TEST(AudioDevice_OutputIsClamped)
{
    Fixture f;
    auto loud = f.constant(0.9f, 10);
    (void)f.device->play(loud);
    (void)f.device->play(loud);
    const auto out = f.backend->render(2);
    CHECK_EQ(out[0], 1.0f);
}

SCHUIMM_TEST(AudioDevice_PauseResumeAndStop)
{
    Fixture f;
    auto sound = f.constant(0.25f, 100);
    const SoundInstance instance = f.device->play(sound, {.volume = 1.0f, .startPaused = true}); // starts paused
    CHECK(f.device->state(instance) == PlaybackState::Paused);
    CHECK_EQ(f.backend->firstSample(2), 0.0f);
    f.device->resume(instance);
    CHECK(f.device->state(instance) == PlaybackState::Playing);
    CHECK_EQ(f.backend->firstSample(2), 0.25f);
    f.device->pause(instance);
    CHECK_EQ(f.backend->firstSample(2), 0.0f);
    f.device->resume(instance);
    CHECK_EQ(f.backend->firstSample(2), 0.25f);

    f.device->stop(instance);
    CHECK(f.device->state(instance) == PlaybackState::Stopped);
    CHECK_EQ(sound.use_count(), 2); // not released before the audio thread confirmed
    CHECK_EQ(f.backend->firstSample(2), 0.0f);
    f.device->update();
    CHECK_EQ(sound.use_count(), 1);

    // Controls on a stale handle do nothing.
    f.device->resume(instance);
    f.device->setVolume(instance, 1.0f);
    CHECK(f.device->state(instance) == PlaybackState::Stopped);
}

SCHUIMM_TEST(AudioDevice_LoopsUntilStopped)
{
    Fixture f;
    std::vector<float> ramp{0.1f, 0.2f, 0.3f};
    auto sound = f.device->createSound(SoundData::create(1, 1000, ramp).value()).value();
    const SoundInstance instance = f.device->play(sound, {1.0f, true});
    const auto out = f.backend->render(7);
    const float expected[] = {0.1f, 0.2f, 0.3f, 0.1f, 0.2f, 0.3f, 0.1f};
    for (std::size_t i = 0; i < 7; ++i) {
        CHECK_EQ(out[i * 2], expected[i]);
    }
    CHECK(f.device->state(instance) == PlaybackState::Playing);
    f.device->stop(instance);
    (void)f.backend->render(1);
    f.device->update();
    CHECK_EQ(f.device->activeVoiceCount(), 0);
}

SCHUIMM_TEST(AudioDevice_PauseAllSilencesWithoutChangingState)
{
    Fixture f;
    auto sound = f.constant(0.25f, 100);
    const SoundInstance instance = f.device->play(sound);
    f.device->pauseAll();
    CHECK(f.device->isPausedAll());
    CHECK_EQ(f.backend->firstSample(4), 0.0f);
    CHECK(f.device->state(instance) == PlaybackState::Playing);
    f.device->resumeAll();
    CHECK_EQ(f.backend->firstSample(4), 0.25f);
    f.device->stopAll();
    (void)f.backend->render(1);
    f.device->update();
    CHECK_EQ(f.device->activeVoiceCount(), 0);
}

SCHUIMM_TEST(AudioDevice_VoicePoolExhaustionAndReuse)
{
    Fixture f;
    auto sound = f.constant(0.01f, 50);
    std::vector<SoundInstance> instances;
    for (int i = 0; i < Mixer::voiceCount; ++i) {
        instances.push_back(f.device->play(sound));
        CHECK(instances.back().isValid());
    }
    CHECK(!f.device->play(sound).isValid()); // every voice is busy
    CHECK_EQ(f.device->activeVoiceCount(), Mixer::voiceCount);

    (void)f.backend->render(50); // all sounds end
    const SoundInstance reused = f.device->play(sound); // play() collects ended voices first
    REQUIRE(reused.isValid());
    // A new playback on a reused voice gets a new generation: the old handle stays stale.
    CHECK(f.device->state(instances[reused.voice]) == PlaybackState::Stopped);
    CHECK(f.device->state(reused) == PlaybackState::Playing);
}

// --- Control state is never lost (no command queue that could fill up) ------------------------

SCHUIMM_TEST(AudioDevice_ManyControlCallsBetweenMixesKeepTheLastValue)
{
    Fixture f;
    auto sound = f.constant(0.5f, 100);
    const SoundInstance instance = f.device->play(sound, {1.0f, true});
    (void)f.backend->render(2);
    // Far more calls than any queue would hold, all within one audio period.
    for (int i = 0; i < 10000; ++i) {
        f.device->setVolume(instance, (i % 2) == 0 ? 0.2f : 0.4f);
        f.device->pause(instance);
        f.device->resume(instance);
        f.device->setMasterVolume((i % 2) == 0 ? 0.1f : 0.9f);
    }
    f.device->setVolume(instance, 0.25f);
    f.device->setMasterVolume(1.0f);
    CHECK(f.device->state(instance) == PlaybackState::Playing);
    CHECK_EQ(f.device->volume(instance), 0.25f);
    (void)f.backend->render(4); // volume ramps to the new value over this buffer
    CHECK_NEAR(f.backend->firstSample(4), 0.5 * 0.25, 1e-6);

    for (int i = 0; i < 10000; ++i) {
        f.device->pause(instance);
        f.device->resume(instance);
    }
    f.device->stop(instance); // the last call wins
    CHECK_EQ(f.backend->firstSample(4), 0.0f);
    f.device->update();
    CHECK_EQ(f.device->activeVoiceCount(), 0);
    CHECK_EQ(sound.use_count(), 1);
}

SCHUIMM_TEST(AudioDevice_PlayThenStopBeforeAnyMixFreesTheVoice)
{
    Fixture f;
    auto sound = f.constant(0.5f, 100);
    const SoundInstance instance = f.device->play(sound, {1.0f, true});
    f.device->stop(instance);
    CHECK(f.device->state(instance) == PlaybackState::Stopped);
    CHECK_EQ(f.backend->firstSample(4), 0.0f); // never heard
    f.device->update();
    CHECK_EQ(f.device->activeVoiceCount(), 0);
    CHECK_EQ(sound.use_count(), 1);
}

SCHUIMM_TEST(AudioDevice_RepeatedPlayAndStopOfAllVoicesNeverLeaks)
{
    Fixture f;
    auto sound = f.constant(0.01f, 1000);
    for (int round = 0; round < 1000; ++round) {
        std::vector<SoundInstance> instances;
        for (int i = 0; i < Mixer::voiceCount; ++i) {
            instances.push_back(f.device->play(sound, {1.0f, true}));
            REQUIRE(instances.back().isValid());
        }
        for (const SoundInstance& instance : instances) {
            f.device->stop(instance);
        }
        (void)f.backend->render(1);
        f.device->update();
        REQUIRE(f.device->activeVoiceCount() == 0);
    }
    CHECK_EQ(sound.use_count(), 1);
}

// --- Every play request is preserved ---------------------------------------------------------

SCHUIMM_TEST(AudioDevice_AllPlaysWithinOneFrameAreHeard)
{
    for (const int count : {2, 8, Mixer::voiceCount}) {
        Fixture f;
        std::vector<std::shared_ptr<const Sound>> sounds;
        std::vector<SoundInstance> instances;
        double expected = 0.0;
        for (int i = 0; i < count; ++i) {
            const float level = static_cast<float>(i + 1) / 1024.0f; // distinct and exact in float
            sounds.push_back(f.constant(level, 100));
            instances.push_back(f.device->play(sounds.back()));
            REQUIRE(instances.back().isValid());
            expected += static_cast<double>(level);
        }
        CHECK_NEAR(f.backend->firstSample(4), expected, 1e-6);
        for (const SoundInstance& instance : instances) {
            CHECK(f.device->state(instance) == PlaybackState::Playing);
        }
        CHECK_EQ(f.device->activeVoiceCount(), count);
    }
}

SCHUIMM_TEST(AudioDevice_SameSoundPlayedManyTimesInOneFrame)
{
    Fixture f;
    auto sound = f.constant(1.0f / 64.0f, 100);
    std::vector<SoundInstance> instances;
    for (int i = 0; i < Mixer::voiceCount; ++i) {
        instances.push_back(f.device->play(sound));
        REQUIRE(instances.back().isValid());
        for (std::size_t j = 0; j + 1 < instances.size(); ++j) {
            CHECK(!(instances[j] == instances.back()));
        }
    }
    CHECK_NEAR(f.backend->firstSample(4), Mixer::voiceCount / 64.0, 1e-6);
}

SCHUIMM_TEST(AudioDevice_PlayStopPlayInOneFrame)
{
    Fixture f;
    auto first = f.constant(0.25f, 100);
    auto second = f.constant(0.5f, 100);
    const SoundInstance a = f.device->play(first);
    f.device->stop(a);
    const SoundInstance b = f.device->play(second);
    REQUIRE(b.isValid());
    CHECK(!(a == b));
    CHECK_EQ(f.backend->firstSample(4), 0.5f); // only the second is heard
    CHECK(f.device->state(a) == PlaybackState::Stopped);
    CHECK(f.device->state(b) == PlaybackState::Playing);
}

SCHUIMM_TEST(AudioDevice_EveryPlayIsHeardExactlyOnceAcrossVoiceReuse)
{
    Fixture f;
    constexpr float level = 1.0f / 1024.0f;
    auto blip = f.constant(level, 1); // one frame: heard in exactly one mix
    long long requested = 0;
    long long heard = 0;
    for (int round = 0; requested < 10000; ++round) {
        const int count = (round % Mixer::voiceCount) + 1;
        for (int i = 0; i < count; ++i) {
            REQUIRE(f.device->play(blip).isValid());
            ++requested;
        }
        const auto out = f.backend->render(2);
        heard += std::llround(out[0] / level);
        CHECK_EQ(out[2], 0.0f); // and only once
        f.device->update();
        REQUIRE(f.device->activeVoiceCount() == 0);
    }
    CHECK_EQ(heard, requested);
}

SCHUIMM_TEST(Mixer_IgnoresARepublishedGeneration)
{
    // Why AudioDevice never reuses a voice's previous generation: the mixer only starts a
    // playback when the generation changes.
    Mixer mixer;
    const Sound sound(1000, {0.5f, 0.5f, 0.5f, 0.5f}); // two frames
    std::vector<float> out(2);
    mixer.start(0, 7, {.sound = &sound});
    mixer.mix(out.data(), 1);
    CHECK_EQ(out[0], 0.5f);
    mixer.mix(out.data(), 1);
    CHECK_EQ(mixer.endedGeneration(0), 7u);
    mixer.start(0, 7, {.sound = &sound});
    mixer.mix(out.data(), 1);
    CHECK_EQ(out[0], 0.0f);
    mixer.start(0, 8, {.sound = &sound});
    mixer.mix(out.data(), 1);
    CHECK_EQ(out[0], 0.5f);
}

SCHUIMM_TEST(AudioDevice_RejectsForeignSoundsAndNull)
{
    Fixture f(1000);
    Fixture other(2000); // sounds are converted for one device's rate
    auto foreign = other.constant(0.5f, 10);
    CHECK(!f.device->play(foreign).isValid());
    CHECK(!f.device->play(nullptr).isValid());
    CHECK(f.device->state(SoundInstance{}) == PlaybackState::Stopped);
}

SCHUIMM_TEST(AudioDevice_DestructionStopsBackendAndSoundsMayOutliveIt)
{
    Logger logger(LogLevel::Error);
    bool stopped = false;
    std::shared_ptr<const Sound> sound;
    {
        auto device = AudioDevice::create(std::make_unique<ManualBackend>(1000, &stopped), logger).value();
        sound = device->createSound(SoundData::create(1, 1000, {0.5f, 0.5f}).value()).value();
        (void)device->play(sound, {1.0f, true});
    }
    CHECK(stopped);
    CHECK_EQ(sound.use_count(), 1);
    CHECK_EQ(sound->frameCount(), std::size_t{2});
}

namespace {

// A stream source of `frames` frames: frame i holds (i + 1) / 10000 on the left and its negation
// on the right (or that value alone, mono), so the order of the output is visible.
class CountingSource final : public AudioStreamSource {
public:
    CountingSource(std::size_t frames, int channels = 2, int rate = 1000)
        : frames_(frames)
        , channels_(channels)
        , rate_(rate)
    {
    }
    int channels() const override { return channels_; }
    int sampleRate() const override { return rate_; }
    std::size_t read(float* out, std::size_t frames) override
    {
        const std::size_t count = std::min(frames, frames_ - position_);
        for (std::size_t i = 0; i < count; ++i) {
            const float value = static_cast<float>(position_ + i + 1) / 10000.0f;
            out[i * static_cast<std::size_t>(channels_)] = value;
            if (channels_ == 2) out[i * 2 + 1] = -value;
        }
        position_ += count;
        reads += count;
        return count;
    }
    bool rewind() override
    {
        ++rewinds;
        if (rewindsSeen != nullptr) ++*rewindsSeen;
        position_ = 0;
        return true;
    }
    bool seek(std::size_t frame) override
    {
        if (frame > frames_) return false;
        position_ = frame;
        return true;
    }
    std::size_t frameCount() const override { return frames_; }
    // A damaged source: its end is a decoding error, not the real end.
    bool failed() const override { return damaged && position_ == frames_; }
    std::string_view name() const override { return "counting.ogg"; }
    std::size_t reads = 0;
    int rewinds = 0;
    bool damaged = false;
    int* rewindsSeen = nullptr; // Counts rewinds where the test can read them after the source is gone.

private:
    std::size_t frames_;
    std::size_t position_ = 0;
    int channels_;
    int rate_;
};

} // namespace

SCHUIMM_TEST(AudioDevice_PanIsABalanceAndBusesScaleTheirVoices)
{
    Fixture f;
    auto sound = f.constant(0.5f, 1000);
    const SoundInstance centred = f.device->play(sound, {.loop = true});
    REQUIRE(centred.isValid());
    auto out = f.backend->render(4);
    CHECK_EQ(out[6], 0.5f); // Centre: both channels as recorded.
    CHECK_EQ(out[7], 0.5f);
    f.device->setPan(centred, 1.0f);
    CHECK_EQ(f.device->pan(centred), 1.0f);
    (void)f.backend->render(4); // Ramp.
    out = f.backend->render(4);
    CHECK_EQ(out[0], 0.0f); // Hard right: the left channel is silent.
    CHECK_EQ(out[1], 0.5f);
    f.device->setPan(centred, -0.5f);
    (void)f.backend->render(4);
    out = f.backend->render(4);
    CHECK_EQ(out[0], 0.5f);
    CHECK_EQ(out[1], 0.25f);
    f.device->setPan(centred, 7.0f); // Clamped.
    CHECK_EQ(f.device->pan(centred), 1.0f);
    f.device->stop(centred);
    (void)f.backend->render(4);
    f.device->update();

    // Buses: effects at half, speech muted; master over everything.
    const SoundInstance effect = f.device->play(sound, {.loop = true});
    const SoundInstance voice = f.device->play(sound, {.loop = true, .bus = AudioBus::Speech});
    f.device->setBusVolume(AudioBus::Effects, 0.5f);
    f.device->setBusVolume(AudioBus::Speech, 0.0f);
    CHECK_EQ(f.device->busVolume(AudioBus::Effects), 0.5f);
    (void)f.backend->render(4);
    out = f.backend->render(4);
    CHECK_EQ(out[0], 0.25f);
    f.device->setMasterVolume(0.5f);
    (void)f.backend->render(4);
    out = f.backend->render(4);
    CHECK_EQ(out[0], 0.125f);
    // A muted voice still plays: it ends on time.
    CHECK(f.device->state(voice) == PlaybackState::Playing);
    f.device->stop(effect);
    f.device->stop(voice);
}

SCHUIMM_TEST(AudioDevice_StreamsPlayInOrderAndEndAfterTheirLastFrame)
{
    Fixture f;
    auto source = std::make_unique<CountingSource>(9000);
    CountingSource& counting = *source;
    const SoundInstance instance = f.device->stream(std::move(source), {}, 1.0); // 1000-frame buffer.
    REQUIRE(instance.isValid());
    CHECK(counting.reads >= 1000);
    CHECK(counting.reads < 9000); // Not the whole recording at once.
    std::vector<float> played;
    for (int period = 0; period < 100 && f.device->state(instance) != PlaybackState::Stopped; ++period) {
        const auto out = f.backend->render(100);
        for (std::size_t i = 0; i < 100; ++i) played.push_back(out[i * 2]);
        f.device->update(); // Refills.
    }
    CHECK(f.device->state(instance) == PlaybackState::Stopped);
    REQUIRE(played.size() >= 9000);
    for (std::size_t i = 0; i < 9000; ++i) {
        if (std::fabs(played[i] - static_cast<float>(i + 1) / 10000.0f) > 1e-6f) {
            CHECK(!"stream frames out of order");
            break;
        }
    }
    CHECK_EQ(f.device->underruns(instance), 0u);
}

SCHUIMM_TEST(AudioDevice_AnUnderrunIsSilenceNotTheEnd)
{
    Fixture f;
    const SoundInstance instance = f.device->stream(std::make_unique<CountingSource>(5000), {}, 0.1); // 100 frames.
    REQUIRE(instance.isValid());
    // Played faster than the main thread refills: silence after the buffer, but still playing.
    auto out = f.backend->render(300);
    CHECK(out[2 * 50] != 0.0f);
    CHECK_EQ(out[2 * 150], 0.0f);
    CHECK(f.device->underruns(instance) >= 1u);
    CHECK(f.device->state(instance) == PlaybackState::Playing);
    // Refilled, it goes on where it was.
    f.device->update();
    out = f.backend->render(10);
    CHECK(std::fabs(out[0] - 101.0f / 10000.0f) < 1e-6f);
    f.device->stop(instance);
    (void)f.backend->render(1);
    f.device->update();
    CHECK(f.device->state(instance) == PlaybackState::Stopped);
}

// Keeps the messages a logger writes.
class KeptMessages final : public LogSink {
public:
    explicit KeptMessages(std::vector<std::string>& messages)
        : messages_(messages)
    {
    }
    void write(const LogRecord&, std::string_view line) override { messages_.emplace_back(line); }

private:
    std::vector<std::string>& messages_;
};

SCHUIMM_TEST(AudioDevice_ADamagedStreamEndsWithAWarningInsteadOfLooping)
{
    std::vector<std::string> messages;
    Logger logger{LogLevel::Warning};
    logger.addSink(std::make_unique<KeptMessages>(messages));
    auto backend = std::make_unique<ManualBackend>(1000);
    ManualBackend& manual = *backend;
    auto device = AudioDevice::create(std::move(backend), logger).value();
    auto source = std::make_unique<CountingSource>(30);
    source->damaged = true;
    int rewinds = 0;
    source->rewindsSeen = &rewinds; // The device releases the source when the playback ends.
    const SoundInstance instance = device->stream(std::move(source), {.loop = true}, 0.05);
    REQUIRE(instance.isValid());
    for (int period = 0; period < 4 && device->state(instance) != PlaybackState::Stopped; ++period) {
        (void)manual.render(50);
        device->update();
    }
    CHECK(device->state(instance) == PlaybackState::Stopped); // Played what it had, then ended.
    CHECK_EQ(rewinds, 0);
    const bool warned = std::any_of(messages.begin(), messages.end(), [](const std::string& m) {
        return m.contains("The stream 'counting.ogg' ended early: its data is damaged");
    });
    CHECK(warned);
}

SCHUIMM_TEST(AudioDevice_LoopingStreamsRewindTheirSourceAndConvertTheRate)
{
    Fixture f(2000);
    auto source = std::make_unique<CountingSource>(10, 1, 1000); // Mono, half the device rate.
    CountingSource& counting = *source;
    const SoundInstance instance = f.device->stream(std::move(source), {.loop = true}, 0.05);
    REQUIRE(instance.isValid());
    std::vector<float> played;
    for (int period = 0; period < 4; ++period) {
        const auto out = f.backend->render(50);
        for (std::size_t i = 0; i < 50; ++i) played.push_back(out[i * 2]);
        CHECK_EQ(out[1], out[0]); // Mono on both channels.
        f.device->update();
    }
    CHECK(counting.rewinds >= 2);
    CHECK(f.device->state(instance) == PlaybackState::Playing);
    // Doubled: each source frame, then the midpoint to the next one.
    CHECK(std::fabs(played[0] - 0.0001f) < 1e-7f);
    CHECK(std::fabs(played[1] - 0.00015f) < 1e-7f);
    CHECK(std::fabs(played[2] - 0.0002f) < 1e-7f);
    // The loop is seamless: after frame 10 comes frame 1 again.
    CHECK(std::fabs(played[20] - 0.0001f) < 1e-7f);
    f.device->stop(instance);
    // Paused streams are not consumed.
    const SoundInstance paused = f.device->stream(std::make_unique<CountingSource>(100), {.startPaused = true});
    (void)f.backend->render(50);
    f.device->resume(paused);
    const auto out = f.backend->render(4);
    CHECK(std::fabs(out[0] - 0.0001f) < 1e-7f);
}

SCHUIMM_TEST(AudioDevice_PlaybackPositionIsWhatWasHeard)
{
    Fixture f; // 1000 Hz: a frame is a millisecond.
    const SoundInstance once = f.device->play(f.ramp(100));
    REQUIRE(once.isValid());
    CHECK_NEAR(*f.device->playbackPosition(once), 0.0, 1e-9); // Not mixed yet.
    (void)f.backend->render(30);
    CHECK_NEAR(*f.device->playbackPosition(once), 0.030, 1e-9);
    f.device->pause(once);
    (void)f.backend->render(30);
    CHECK_NEAR(*f.device->playbackPosition(once), 0.030, 1e-9); // Paused: it stays.
    f.device->resume(once);
    (void)f.backend->render(100); // Plays out.
    CHECK(!f.device->playbackPosition(once).has_value());

    // A loop: within its current iteration.
    const SoundInstance loop = f.device->play(f.ramp(100), {1.0f, true});
    (void)f.backend->render(250);
    CHECK_NEAR(*f.device->playbackPosition(loop), 0.050, 1e-9);
    f.device->stop(loop);
    (void)f.backend->render(10);
    f.device->update();
    CHECK(!f.device->playbackPosition(loop).has_value());
    // A stale handle on a reused voice knows nothing.
    const SoundInstance next = f.device->play(f.ramp(100));
    CHECK_EQ(next.voice, loop.voice);
    CHECK(!f.device->playbackPosition(loop).has_value());
    CHECK(f.device->playbackPosition(next).has_value());
}

SCHUIMM_TEST(AudioDevice_PlaybacksStartAtAnOffset)
{
    Fixture f;
    PlaybackSettings settings;
    settings.startSeconds = 0.040;
    const SoundInstance part = f.device->play(f.ramp(100), settings);
    CHECK_NEAR(*f.device->playbackPosition(part), 0.040, 1e-9);
    auto out = f.backend->render(10);
    CHECK_NEAR(out[0], 0.040, 1e-6); // Frame 40 first.
    CHECK_NEAR(out[18], 0.049, 1e-6);
    CHECK_NEAR(*f.device->playbackPosition(part), 0.050, 1e-9);
    f.device->stop(part);

    // A loop starts at the same place within its loop; past the end of a single play it ends.
    settings.loop = true;
    settings.startSeconds = 0.250;
    const SoundInstance loop = f.device->play(f.ramp(100), settings);
    out = f.backend->render(1);
    CHECK_NEAR(out[0], 0.050, 1e-6);
    f.device->stop(loop);
    settings.loop = false;
    settings.startSeconds = 5.0;
    const SoundInstance over = f.device->play(f.ramp(100), settings);
    out = f.backend->render(4);
    CHECK_EQ(out[0], 0.0f);
    CHECK(f.device->state(over) == PlaybackState::Stopped);
    // Paused at its offset until resumed.
    settings.startSeconds = 0.010;
    settings.startPaused = true;
    const SoundInstance paused = f.device->play(f.ramp(100), settings);
    (void)f.backend->render(20);
    CHECK_NEAR(*f.device->playbackPosition(paused), 0.010, 1e-9);
    f.device->resume(paused);
    out = f.backend->render(1);
    CHECK_NEAR(out[0], 0.010, 1e-6);
}

SCHUIMM_TEST(AudioDevice_AStreamsPositionCountsHeardFramesNotItsReadAhead)
{
    Fixture f;
    auto source = std::make_unique<CountingSource>(9000);
    CountingSource& counting = *source;
    PlaybackSettings settings;
    settings.startSeconds = 2.5;
    const SoundInstance instance = f.device->stream(std::move(source), settings, 1.0);
    REQUIRE(instance.isValid());
    CHECK(counting.reads >= 1000); // A second decoded ahead,
    CHECK_NEAR(*f.device->playbackPosition(instance), 2.5, 1e-9); // none of it heard.
    auto out = f.backend->render(100);
    CHECK_NEAR(out[0], 2501.0 / 10000.0, 1e-6); // Source frame 2500 first.
    CHECK_NEAR(*f.device->playbackPosition(instance), 2.6, 1e-9);
    f.device->update();
    (void)f.backend->render(100);
    CHECK_NEAR(*f.device->playbackPosition(instance), 2.7, 1e-9);

    f.device->stop(instance);

    // A looping stream starts within its loop, and counts on past the end (the caller wraps it).
    auto looping = std::make_unique<CountingSource>(1000);
    settings.loop = true;
    settings.startSeconds = 2.9; // 2900 frames into a 1000-frame loop: frame 900.
    const SoundInstance loop = f.device->stream(std::move(looping), settings, 0.5);
    out = f.backend->render(2);
    CHECK_NEAR(out[2], 902.0 / 10000.0, 1e-6); // The second frame heard is frame 901.
    for (int i = 0; i < 4; ++i) {
        (void)f.backend->render(100);
        f.device->update();
    }
    CHECK_NEAR(*f.device->playbackPosition(loop), 0.9 + 0.402, 1e-9);
}

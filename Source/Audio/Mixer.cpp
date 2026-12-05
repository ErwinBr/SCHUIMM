#include "Audio/Mixer.h"

#include <algorithm>
#include <cstring>

namespace schuimm {

const char* toString(AudioBus bus) noexcept
{
    switch (bus) {
    case AudioBus::Effects: return "effects";
    case AudioBus::Speech: return "speech";
    case AudioBus::Music: return "music";
    }
    return "?";
}

// --- Main thread ---------------------------------------------------------------------------

void Mixer::start(int voice, std::uint32_t generation, const Playback& playback) noexcept
{
    Shared& shared = shared_[static_cast<std::size_t>(voice)];
    shared.sound.store(playback.sound, std::memory_order_relaxed);
    shared.stream.store(playback.stream, std::memory_order_relaxed);
    shared.loop.store(playback.loop, std::memory_order_relaxed);
    shared.bus.store(playback.bus, std::memory_order_relaxed);
    shared.volume.store(playback.volume, std::memory_order_relaxed);
    shared.pan.store(playback.pan, std::memory_order_relaxed);
    shared.control.store(playback.paused ? Control::Paused : Control::Playing, std::memory_order_relaxed);
    shared.startFrame.store(playback.startFrame, std::memory_order_relaxed);
    // Publishes everything above: mix() reads the fields only after it has seen this value.
    shared.generation.store(generation, std::memory_order_release);
}

void Mixer::setControl(int voice, Control control) noexcept
{
    shared_[static_cast<std::size_t>(voice)].control.store(control, std::memory_order_relaxed);
}

void Mixer::setVolume(int voice, float volume) noexcept
{
    shared_[static_cast<std::size_t>(voice)].volume.store(volume, std::memory_order_relaxed);
}

void Mixer::setPan(int voice, float pan) noexcept
{
    shared_[static_cast<std::size_t>(voice)].pan.store(pan, std::memory_order_relaxed);
}

// --- Audio thread --------------------------------------------------------------------------

void Mixer::end(Voice& voice, int index) noexcept
{
    voice.active = false;
    voice.sound = nullptr;
    voice.stream = nullptr;
    // Release: the main thread may free the sound and reuse the voice once it sees this.
    ended_[static_cast<std::size_t>(index)].store(voice.generation, std::memory_order_release);
}

void Mixer::publishPosition(const Voice& voice, int index) noexcept
{
    const std::uint64_t frame = voice.stream != nullptr ? voice.consumed : static_cast<std::uint32_t>(voice.position);
    positions_[static_cast<std::size_t>(index)].store(frame << 32 | voice.generation, std::memory_order_release);
}

std::pair<float, float> Mixer::targetGains(const Shared& shared, AudioBus bus) const noexcept
{
    const float base = shared.volume.load(std::memory_order_relaxed) *
                       busVolumes_[static_cast<std::size_t>(bus)].load(std::memory_order_relaxed);
    const float pan = std::clamp(shared.pan.load(std::memory_order_relaxed), -1.0f, 1.0f);
    return {base * (pan > 0.0f ? 1.0f - pan : 1.0f), base * (pan < 0.0f ? 1.0f + pan : 1.0f)};
}

void Mixer::mix(float* out, std::uint32_t frames) noexcept
{
    std::memset(out, 0, sizeof(float) * static_cast<std::size_t>(frames) * channels);
    // Starts and stops are processed even while all output is paused, so stopped voices are
    // still handed back to the main thread.
    const bool allPaused = allPaused_.load(std::memory_order_relaxed);
    const bool mixing = !allPaused && frames > 0;
    const float inverseFrames = frames > 0 ? 1.0f / static_cast<float>(frames) : 0.0f;

    for (int index = 0; index < voiceCount; ++index) {
        Voice& voice = voices_[static_cast<std::size_t>(index)];
        const Shared& shared = shared_[static_cast<std::size_t>(index)];

        // A new playback was published on this voice.
        const std::uint32_t generation = shared.generation.load(std::memory_order_acquire);
        if (generation != voice.generation) {
            if (voice.active) {
                end(voice, index); // the main thread only reuses ended voices; be defensive
            }
            voice.generation = generation;
            voice.sound = shared.sound.load(std::memory_order_relaxed);
            voice.stream = shared.stream.load(std::memory_order_relaxed);
            voice.loop = shared.loop.load(std::memory_order_relaxed);
            voice.bus = shared.bus.load(std::memory_order_relaxed);
            const auto [left, right] = targetGains(shared, voice.bus);
            voice.gainLeft = left;
            voice.gainRight = right;
            voice.position = voice.stream == nullptr ? shared.startFrame.load(std::memory_order_relaxed) : 0;
            voice.consumed = 0;
            voice.active = voice.stream != nullptr || (voice.sound != nullptr && voice.sound->frameCount() > 0);
            if (!voice.active) {
                end(voice, index);
            }
            publishPosition(voice, index);
        }
        if (!voice.active) {
            continue;
        }

        const Control control = shared.control.load(std::memory_order_relaxed);
        if (control == Control::Stopped) {
            end(voice, index);
            continue;
        }
        if (control == Control::Paused || !mixing) {
            continue;
        }

        // Volume, bus and pan changes are ramped over one buffer to avoid clicks.
        const auto [targetLeft, targetRight] = targetGains(shared, voice.bus);
        const float startLeft = voice.gainLeft;
        const float startRight = voice.gainRight;
        const float stepLeft = (targetLeft - startLeft) * inverseFrames;
        const float stepRight = (targetRight - startRight) * inverseFrames;
        const auto add = [&](std::uint32_t frame, const float* sample) {
            const float step = static_cast<float>(frame + 1);
            out[frame * 2] += sample[0] * (startLeft + stepLeft * step);
            out[frame * 2 + 1] += sample[1] * (startRight + stepRight * step);
        };

        if (voice.stream != nullptr) {
            // Whatever is buffered; an underrun leaves the rest of the period silent.
            std::uint32_t frame = 0;
            while (frame < frames) {
                const std::uint32_t want = std::min(frames - frame, streamChunkFrames);
                const std::size_t got = voice.stream->read(scratch_.data(), want);
                for (std::size_t i = 0; i < got; ++i) add(frame + static_cast<std::uint32_t>(i), scratch_.data() + i * 2);
                frame += static_cast<std::uint32_t>(got);
                voice.consumed += static_cast<std::uint32_t>(got);
                if (got < want) break;
            }
            publishPosition(voice, index);
            voice.gainLeft = targetLeft;
            voice.gainRight = targetRight;
            if (voice.stream->drained()) {
                end(voice, index); // Finished by its producer and played to the last frame.
            }
            continue;
        }

        const float* samples = voice.sound->data();
        const std::size_t length = voice.sound->frameCount();
        for (std::uint32_t frame = 0; frame < frames; ++frame) {
            if (voice.position >= length) {
                if (!voice.loop) {
                    break;
                }
                voice.position = 0;
            }
            add(frame, samples + voice.position * 2);
            ++voice.position;
        }
        voice.gainLeft = targetLeft;
        voice.gainRight = targetRight;
        publishPosition(voice, index);
        if (!voice.loop && voice.position >= length) {
            end(voice, index);
        }
    }

    if (!mixing) {
        return;
    }
    const float masterVolume = masterVolume_.load(std::memory_order_relaxed);
    const float startMaster = masterGain_;
    const float masterStep = (masterVolume - startMaster) * inverseFrames;
    for (std::uint32_t frame = 0; frame < frames; ++frame) {
        const float gain = startMaster + masterStep * static_cast<float>(frame + 1);
        out[frame * 2] = std::clamp(out[frame * 2] * gain, -1.0f, 1.0f);
        out[frame * 2 + 1] = std::clamp(out[frame * 2 + 1] * gain, -1.0f, 1.0f);
    }
    masterGain_ = masterVolume;
}

} // namespace schuimm

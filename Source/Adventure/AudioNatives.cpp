// The sound natives (Adventure.md, "Sounds"): playbacks of the game's named recordings as script
// `sound` handles, their controls, bus volumes and wait(sound).

#include "Adventure/AdventureContext.h"
#include "Adventure/GameAudio.h"
#include "Adventure/GameResource.h"
#include "Adventure/MusicPlayer.h"
#include "Core/Common/StringBuilder.h"
#include "Script/Runtime/ScriptScheduler.h"

#include <cmath>

namespace schuimm::adventure {

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

std::optional<std::string> checkFade(double seconds)
{
    if (!std::isfinite(seconds) || seconds < 0.0 || seconds > maxFadeSeconds)
        return concat("the fade must be between 0 and ", maxFadeSeconds, " seconds, not ", seconds);
    return std::nullopt;
}

std::optional<std::string> checkVolume(double volume)
{
    if (!std::isfinite(volume) || volume < 0.0 || volume > 1.0) return concat("the volume must be between 0 and 1, not ", volume);
    return std::nullopt;
}

} // namespace

script::ExecutionOwner AdventureContext::callerOwner(const NativeContext& context) const
{
    if (context.scheduler != nullptr) {
        if (const auto owner = context.scheduler->owner(context.coroutine)) return *owner;
    }
    return sessionOwner_;
}

void AdventureContext::addAudioNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    natives["play_sound"] = [this](NativeContext& context, Arguments a) {
        if (audio_ == nullptr) return NativeResult::error("the game session has no audio");
        GameAudio::Settings settings;
        settings.loop = a.size() > 1 && a[1].asBool();
        settings.pause = callerPause(context); // The sound freezes with the context that started it.
        auto handle = audio_->play(a[0].asString(), callerOwner(context), settings);
        if (!handle) return NativeResult::error(handle.error().message);
        return NativeResult::returnValue(Value::fromSound(*handle));
    };
    // A sound argument: null is an error; a playback that ended is fine (controls do nothing).
    const auto withSound = [this](auto act) {
        return [this, act](NativeContext&, Arguments a) {
            if (audio_ == nullptr) return NativeResult::error("the game session has no audio");
            if (a[0].asReference().isNull()) return NativeResult::error("the sound reference is null");
            return act(*audio_, a[0].asReference(), a);
        };
    };
    natives["stop_sound"] = withSound([](GameAudio& audio, script::ObjectRef sound, Arguments) {
        audio.stop(sound);
        return NativeResult::returnValue();
    });
    natives["pause_sound"] = withSound([](GameAudio& audio, script::ObjectRef sound, Arguments) {
        audio.pause(sound);
        return NativeResult::returnValue();
    });
    natives["resume_sound"] = withSound([](GameAudio& audio, script::ObjectRef sound, Arguments) {
        audio.resume(sound);
        return NativeResult::returnValue();
    });
    natives["is_playing"] = withSound([](GameAudio& audio, script::ObjectRef sound, Arguments) {
        return NativeResult::returnValue(Value::fromBool(audio.isPlaying(sound)));
    });
    natives["is_paused"] = withSound([](GameAudio& audio, script::ObjectRef sound, Arguments) {
        return NativeResult::returnValue(Value::fromBool(audio.isPaused(sound)));
    });
    natives["get_pan"] = withSound([](GameAudio& audio, script::ObjectRef sound, Arguments) {
        return NativeResult::returnValue(Value::fromFloat(static_cast<double>(audio.pan(sound))));
    });
    natives["set_pan"] = withSound([](GameAudio& audio, script::ObjectRef sound, Arguments a) {
        const double pan = a[1].asFloat();
        if (!std::isfinite(pan) || pan < -1.0 || pan > 1.0) {
            return NativeResult::error(concat("the pan must be between -1 and 1, not ", pan));
        }
        audio.setPan(sound, static_cast<float>(pan));
        return NativeResult::returnValue();
    });
    // set_volume / get_volume: a playback's own volume, or a bus volume (AudioBus).
    natives["set_volume"] = [this](NativeContext& context, Arguments a) {
        if (audio_ == nullptr) return NativeResult::error("the game session has no audio");
        if (const auto problem = checkVolume(a[1].asFloat())) return NativeResult::error(*problem);
        const auto volume = static_cast<float>(a[1].asFloat());
        if (!context.argumentTypes.empty() && context.argumentTypes[0].kind == script::ScriptType::Enum) {
            audio_->setBusVolume(static_cast<ScriptAudioBus>(a[0].enumOrdinal()), volume);
            return NativeResult::returnValue();
        }
        if (a[0].asReference().isNull()) return NativeResult::error("the sound reference is null");
        audio_->setVolume(a[0].asReference(), volume);
        return NativeResult::returnValue();
    };
    natives["get_volume"] = [this](NativeContext& context, Arguments a) {
        if (audio_ == nullptr) return NativeResult::error("the game session has no audio");
        if (!context.argumentTypes.empty() && context.argumentTypes[0].kind == script::ScriptType::Enum) {
            return NativeResult::returnValue(Value::fromFloat(static_cast<double>(audio_->busVolume(static_cast<ScriptAudioBus>(a[0].enumOrdinal())))));
        }
        if (a[0].asReference().isNull()) return NativeResult::error("the sound reference is null");
        return NativeResult::returnValue(Value::fromFloat(static_cast<double>(audio_->volume(a[0].asReference()))));
    };
    natives["wait"] = withSound([](GameAudio& audio, script::ObjectRef sound, Arguments) {
        if (audio.isLooping(sound)) {
            return NativeResult::error("a looping sound never ends by itself; stop it, or wait for something else");
        }
        auto token = audio.endToken(sound);
        if (!token) return NativeResult::returnValue(); // Already ended.
        // Cancelling the waiter leaves the sound playing (no abandon handler).
        return NativeResult::await(std::move(token), false);
    });

    // Music: the session's one logical track (MusicPlayer).
    natives["play_music"] = [this](NativeContext&, Arguments a) {
        if (music_ == nullptr) return NativeResult::error("the game session has no audio");
        const double fade = a.size() > 1 ? a[1].asFloat() : 0.0;
        if (const auto problem = checkFade(fade)) return NativeResult::error(*problem);
        if (auto played = music_->play(a[0].asString(), fade); !played) {
            return NativeResult::error(played.error().message);
        }
        return NativeResult::returnValue();
    };
    natives["stop_music"] = [this](NativeContext&, Arguments a) {
        if (music_ == nullptr) return NativeResult::error("the game session has no audio");
        const double fade = a.empty() ? 0.0 : a[0].asFloat();
        if (const auto problem = checkFade(fade)) return NativeResult::error(*problem);
        music_->stop(fade);
        return NativeResult::returnValue();
    };
    natives["pause_music"] = [this](NativeContext&, Arguments) {
        if (music_ == nullptr) return NativeResult::error("the game session has no audio");
        music_->pause();
        return NativeResult::returnValue();
    };
    natives["resume_music"] = [this](NativeContext&, Arguments) {
        if (music_ == nullptr) return NativeResult::error("the game session has no audio");
        music_->resume();
        return NativeResult::returnValue();
    };
    natives["restart_music"] = [this](NativeContext&, Arguments) {
        if (music_ == nullptr) return NativeResult::error("the game session has no audio");
        if (auto restarted = music_->restart(); !restarted) {
            return NativeResult::error(restarted.error().message);
        }
        return NativeResult::returnValue();
    };
    natives["is_music_paused"] = [this](NativeContext&, Arguments) {
        if (music_ == nullptr) return NativeResult::error("the game session has no audio");
        return NativeResult::returnValue(Value::fromBool(music_->isPaused()));
    };
    natives["get_music"] = [this](NativeContext&, Arguments) {
        if (music_ == nullptr) return NativeResult::error("the game session has no audio");
        return NativeResult::returnValue(Value::fromString(music_->track()));
    };
}

} // namespace schuimm::adventure

// The sound natives (Adventure.md, "Sounds"): playbacks of the game's named recordings as script
// `sound` handles, their controls, bus volumes and wait(sound).

#include "Adventure/AdventureContext.h"
#include "Adventure/GameAudio.h"
#include "Core/Common/StringBuilder.h"
#include "Script/Runtime/ScriptScheduler.h"

#include <cmath>

namespace schuimm::adventure {

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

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
        if (audio_ == nullptr) return NativeResult::error("play_sound(): the game session has no audio");
        GameAudio::Settings settings;
        settings.loop = a.size() > 1 && a[1].asBool();
        auto handle = audio_->play(a[0].asString(), callerOwner(context), settings);
        if (!handle) return NativeResult::error(concat("play_sound(): ", handle.error().message));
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
            return NativeResult::error(concat("set_pan(): the pan must be between -1 and 1, not ", pan));
        }
        audio.setPan(sound, static_cast<float>(pan));
        return NativeResult::returnValue();
    });
    // set_volume / get_volume: a playback's own volume, or a bus volume (AudioBus).
    natives["set_volume"] = [this](NativeContext& context, Arguments a) {
        if (audio_ == nullptr) return NativeResult::error("set_volume(): the game session has no audio");
        if (const auto problem = checkVolume(a[1].asFloat())) return NativeResult::error(concat("set_volume(): ", *problem));
        const auto volume = static_cast<float>(a[1].asFloat());
        if (!context.argumentTypes.empty() && context.argumentTypes[0].kind == script::ScriptType::Enum) {
            audio_->setBusVolume(static_cast<ScriptAudioBus>(a[0].enumOrdinal()), volume);
            return NativeResult::returnValue();
        }
        if (a[0].asReference().isNull()) return NativeResult::error("set_volume(): the sound reference is null");
        audio_->setVolume(a[0].asReference(), volume);
        return NativeResult::returnValue();
    };
    natives["get_volume"] = [this](NativeContext& context, Arguments a) {
        if (audio_ == nullptr) return NativeResult::error("get_volume(): the game session has no audio");
        if (!context.argumentTypes.empty() && context.argumentTypes[0].kind == script::ScriptType::Enum) {
            return NativeResult::returnValue(Value::fromFloat(static_cast<double>(audio_->busVolume(static_cast<ScriptAudioBus>(a[0].enumOrdinal())))));
        }
        if (a[0].asReference().isNull()) return NativeResult::error("get_volume(): the sound reference is null");
        return NativeResult::returnValue(Value::fromFloat(static_cast<double>(audio_->volume(a[0].asReference()))));
    };
    natives["wait"] = withSound([](GameAudio& audio, script::ObjectRef sound, Arguments) {
        if (audio.isLooping(sound)) {
            return NativeResult::error("wait(): a looping sound never ends by itself; stop it, or wait for something else");
        }
        auto token = audio.endToken(sound);
        if (!token) return NativeResult::returnValue(); // Already ended.
        // Cancelling the waiter leaves the sound playing (no abandon handler).
        return NativeResult::await(std::move(token), false);
    });
}

} // namespace schuimm::adventure

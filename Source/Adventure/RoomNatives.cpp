// Room identities and interaction queries (Adventure.md, "Rooms" and "Interaction positions"):
// get_room, get_current_room, get_previous_room, is_transitioning and the interaction-position
// and -direction queries that entry points build on.

#include "Adventure/AdventureContext.h"
#include "Adventure/GameResource.h"
#include "Adventure/InterfaceScene.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Text/ColorCode.h"

#include <cmath>

namespace schuimm::adventure {

namespace {

// Durations of transitions and fades (room and interface): finite, 0 to maxFadeSeconds.
bool validFadeSeconds(double seconds) noexcept { return std::isfinite(seconds) && seconds >= 0.0 && seconds <= maxFadeSeconds; }

std::string fadeSecondsError(double seconds)
{
    return concat("the duration must be between 0 and ", maxFadeSeconds, " seconds, not ", seconds);
}

} // namespace

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

Value vec2Value(Vec2 v) { return Value::fromVec2(static_cast<double>(v.x), static_cast<double>(v.y)); }

} // namespace

void AdventureContext::addRoomNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    natives["get_room"] = [this](NativeContext&, Arguments a) {
        const SessionRoom* room = findRoom(a[0].asString());
        return NativeResult::returnValue(Value::fromRoom(room != nullptr ? room->handle : script::ObjectRef{}));
    };
    natives["get_current_room"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(Value::fromRoom(currentRoom_));
    };
    natives["get_previous_room"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(Value::fromRoom(previousRoom_));
    };
    natives["is_transitioning"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(Value::fromBool(transitioning_));
    };
    // quit_game() and restart_game(): the request is recorded for the host, and the caller ends
    // (it waits on a cancelled completion, delivered at the next publish): nothing after the call
    // runs, whatever the host does next.
    const auto endSession = [this](SessionRequest request, const char* reason) {
        return [this, request, reason](NativeContext&, Arguments) {
            if (request == SessionRequest::Quit || sessionRequest_ == SessionRequest::None) sessionRequest_ = request;
            script::CompletionRef ended = script::CompletionToken::create();
            ended->recordCancelled(reason);
            recorded_.push_back(ended);
            return NativeResult::await(std::move(ended), false);
        };
    };
    natives["quit_game"] = endSession(SessionRequest::Quit, "the game is quitting");
    natives["restart_game"] = endSession(SessionRequest::Restart, "the game is restarting");
    natives["get_entry_point"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(Value::fromObject(entryObject_));
    };
    // change_room(room[, entry]): the transition belongs to the session. The caller waits for it
    // (and resumes after the new room's ready() has been scheduled), but cancelling the caller
    // does not stop it.
    // change_room(room[, entry: string][, effect: Transition[, duration: float[, color: string]]])
    natives["change_room"] = [this](NativeContext& context, Arguments a) {
        if (inRoomInit_ || (exitCoroutine_.isValid() && context.coroutine == exitCoroutine_)) {
            return NativeResult::error("a room's init() and exit() cannot change rooms: they are part of the transition in progress");
        }
        if (a[0].asReference().isNull()) return NativeResult::error("the room reference is null");
        const SessionRoom* target = findRoom(a[0].asReference());
        if (target == nullptr) return NativeResult::error("the room reference is not a room of this game session");
        if (!requestTransition_) return NativeResult::error("no game session is running");
        std::size_t next = 1;
        std::string entry;
        if (next < a.size() && a[next].is(script::ScriptType::String)) entry = std::string(a[next++].asString());
        TransitionOptions options;
        if (next < a.size()) options.effect = static_cast<TransitionEffect>(a[next++].enumOrdinal());
        if (next < a.size()) {
            const double seconds = a[next++].asFloat();
            if (!validFadeSeconds(seconds)) {
                return NativeResult::error(fadeSecondsError(seconds));
            }
            options.duration = seconds;
        }
        if (next < a.size()) {
            const auto color = parseColorCode(a[next].asString());
            if (!color) return NativeResult::error(concat("'", a[next].asString(), "' is not a colour (\"#RRGGBB\" or \"#RRGGBBAA\")"));
            if (!isOpaqueColor(*color)) {
                return NativeResult::error(concat("a transition colour must be opaque (\"#RRGGBB\" or \"#RRGGBBFF\"), not '",
                                                  a[next].asString(), "'"));
            }
            options.color = *color;
        }
        auto token = requestTransition_(*target, std::move(entry), options);
        if (!token) return NativeResult::error(token.error().message);
        if (!*token) return NativeResult::returnValue(); // Ignored: a transition is in progress.
        return NativeResult::await(std::move(*token), false);
    };

    // The interaction pose of interact(): an actor's for its current facing (no fallback), an
    // object's as authored. Interface objects and items have none.
    const auto pose = [this](const Value& target) -> Result<ApproachTarget> {
        auto entity = resolve(target);
        if (!entity) return std::unexpected(entity.error());
        return approachTarget(*entity);
    };
    natives["has_interaction_position"] = [pose](NativeContext&, Arguments a) {
        auto found = pose(a[0]);
        if (!found) return NativeResult::error(found.error().message);
        return NativeResult::returnValue(Value::fromBool(found->position.has_value()));
    };
    natives["get_interaction_position"] = [pose](NativeContext&, Arguments a) {
        auto found = pose(a[0]);
        if (!found) return NativeResult::error(found.error().message);
        if (!found->position) {
            return NativeResult::error("the entity has no interaction position (check has_interaction_position, or use get_position)");
        }
        return NativeResult::returnValue(vec2Value(*found->position));
    };
    natives["has_interaction_direction"] = [pose](NativeContext&, Arguments a) {
        auto found = pose(a[0]);
        if (!found) return NativeResult::error(found.error().message);
        return NativeResult::returnValue(Value::fromBool(found->direction.has_value()));
    };
    natives["get_interaction_direction"] = [pose](NativeContext&, Arguments a) {
        auto found = pose(a[0]);
        if (!found) return NativeResult::error(found.error().message);
        if (!found->direction) {
            return NativeResult::error("the entity has no interaction direction (check has_interaction_direction first)");
        }
        return NativeResult::returnValue(Value::fromEnum(0, directionFromFacing(*found->direction)));
    };
}

// --- Room fades ----------------------------------------------------------------------------------

Result<script::CompletionRef> AdventureContext::fadeRoom(float target, double seconds, std::uint32_t color)
{
    if (roomFade_.transitionOwned) {
        // The transition in progress fades the room; it does not wait for anyone else.
        if (logger_ != nullptr) logger_->warning("Adventure", "fade_in()/fade_out() ignored: a room transition controls the fade");
        return script::CompletionRef{};
    }
    // The last request wins: a fade in progress is cancelled where it is.
    if (roomFade_.token && roomFade_.token->isPending()) {
        roomFade_.token->recordCancelled("replaced");
        recorded_.push_back(std::move(roomFade_.token));
    }
    roomFade_.token = {};
    roomFade_.color = color;
    roomFade_.target = target;
    if (seconds <= 0.0 || roomFade_.amount == target) {
        roomFade_.amount = target;
        roomFade_.rate = 0.0;
        return script::CompletionRef{};
    }
    roomFade_.rate = std::abs(static_cast<double>(target - roomFade_.amount)) / seconds;
    roomFade_.token = script::CompletionToken::create();
    return roomFade_.token;
}

void AdventureContext::takeRoomFade(float target, double seconds, std::uint32_t color)
{
    if (roomFade_.token && roomFade_.token->isPending()) {
        roomFade_.token->recordCancelled("a room transition took over the fade");
        recorded_.push_back(std::move(roomFade_.token));
    }
    roomFade_.token = {};
    roomFade_.transitionOwned = true;
    roomFade_.color = color;
    roomFade_.target = target;
    if (seconds <= 0.0) {
        roomFade_.amount = target;
        roomFade_.rate = 0.0;
    } else {
        roomFade_.rate = std::abs(static_cast<double>(target - roomFade_.amount)) / seconds;
    }
}

void AdventureContext::updateRoomFade(double deltaSeconds)
{
    RoomFade& fade = roomFade_;
    if (fade.amount != fade.target && deltaSeconds > 0.0) {
        const auto step = static_cast<float>(fade.rate * deltaSeconds);
        if (std::abs(fade.target - fade.amount) <= step + 1e-5f) {
            fade.amount = fade.target;
        } else {
            fade.amount += fade.amount < fade.target ? step : -step;
        }
    }
    if (fade.amount == fade.target && fade.token) {
        fade.token->recordCompleted();
        recorded_.push_back(std::move(fade.token));
        fade.token = {};
    }
}

void AdventureContext::addFadeNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    // fade_out([duration[, color]]) / fade_in([duration[, color]]): the room presentation only.
    const auto fade = [this](float target) {
        return [this, target](NativeContext& context, Arguments a) {
            // fade_in(scene, duration) / fade_out(scene, duration): one interface's opacity.
            if (!context.argumentTypes.empty() && context.argumentTypes[0].kind == script::ScriptType::Interface) {
                auto scene = resolveInterface(a[0]);
                if (!scene) return NativeResult::error(scene.error().message);
                const double seconds = a[1].asFloat();
                if (!validFadeSeconds(seconds)) {
                    return NativeResult::error(fadeSecondsError(seconds));
                }
                auto token = (*scene)->fade(target <= 0.0f, seconds, recorded_);
                if (!token) return NativeResult::returnValue();
                return NativeResult::await(std::move(token), false);
            }
            const TransitionSettings defaults = cursorGame_ != nullptr ? cursorGame_->transition : TransitionSettings{};
            double seconds = static_cast<double>(defaults.duration);
            std::uint32_t color = defaults.color;
            if (!a.empty()) {
                seconds = a[0].asFloat();
                if (!validFadeSeconds(seconds)) {
                    return NativeResult::error(fadeSecondsError(seconds));
                }
            }
            if (a.size() > 1) {
                const auto parsed = parseColorCode(a[1].asString());
                if (!parsed) return NativeResult::error(concat("'", a[1].asString(), "' is not a colour (\"#RRGGBB\" or \"#RRGGBBAA\")"));
                color = *parsed;
            }
            auto token = fadeRoom(target, seconds, color);
            if (!token) return NativeResult::error(token.error().message);
            if (!*token) return NativeResult::returnValue();
            // Cancelling the waiter leaves the fade where it is going (no abandon handler).
            return NativeResult::await(std::move(*token), false);
        };
    };
    natives["fade_out"] = fade(1.0f);
    natives["fade_in"] = fade(0.0f);
}

} // namespace schuimm::adventure

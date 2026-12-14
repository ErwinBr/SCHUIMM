// Room transitions (Adventure.md, "Room transitions"): change_room() asks, the coordinator in
// AdventureRuntime::update() carries them out, always between script updates.
//
//   request (in the caller's native call): prepare and check the destination, nothing changes
//   Exit     the departing room's exit() is dispatched (room-owned, it may suspend)
//   Exiting  waiting for exit() to end
//   Swap     the departing room (and its coroutines) is destroyed, the destination created and
//            published, its entry object set, its init() run synchronously; then the transition
//            completes: ready() is scheduled and the requester's token resolved
//
// The first accepted request wins: later ones are ignored (with a warning) until it completes.

#include "Adventure/AdventureRuntime.h"
#include "Adventure/GameResource.h"
#include "Core/Common/Assert.h"
#include "Core/Common/StringBuilder.h"

namespace schuimm::adventure {

namespace {
constexpr const char* category = "Adventure";
}

Result<script::CompletionRef> AdventureRuntime::requestTransition(const AdventureContext::SessionRoom& room, std::string entry,
                                                                  const AdventureContext::TransitionOptions& options)
{
    if (failure_) return makeError(ErrorCode::InvalidState, "the game session has stopped");
    if (transition_) {
        host_.logger().warning(category, concat("change_room(", room.id, ") ignored: a transition is already in progress"));
        return script::CompletionRef{};
    }
    // Everything that can fail is checked now, while the current room is untouched.
    auto prepared = prepareRoom(room.path);
    if (!prepared) return std::unexpected(prepared.error());
    if (!entry.empty()) {
        const auto& objects = prepared->resource->objects;
        if (std::ranges::find(objects, entry, &room::RoomObjectDefinition::id) == objects.end()) {
            return makeError(ErrorCode::NotFound, concat("the room '", room.id, "' has no object '", entry, "' to enter by"));
        }
    }
    TransitionSettings effect = game_.transition;
    if (options.effect) effect.effect = *options.effect;
    if (options.duration) effect.duration = static_cast<float>(*options.duration);
    if (options.color) effect.color = *options.color;
    auto done = script::CompletionToken::create();
    transition_.emplace(Transition{Transition::Phase::Exit, room.path, std::move(*prepared), std::move(entry), {}, done, effect});
    natives_.context().transitioning_ = true;
    return done;
}

void AdventureRuntime::advanceTransition()
{
    if (!transition_) return;
    Transition& t = *transition_;
    AdventureContext& context = natives_.context();
    // Frozen with the active room (or the global context between rooms): no phase advances and
    // no swap starts. Each step that does run completes within this call.
    if (context.frozen(context.roomPauseKey())) return;
    if (t.phase == Transition::Phase::Exit) {
        t.phase = Transition::Phase::Exiting;
        if (room_) {
            t.exited = script::CompletionToken::create();
            auto exit = room_->dispatchRoom("exit", {}, t.exited);
            if (!exit) return fail(concat("room '", room_->resource().id, "': exit(): ", exit.error().message));
            if (exit->handled) {
                context.exitCoroutine_ = exit->handle;
            } else {
                t.exited = {};
            }
        }
    }
    if (t.phase == Transition::Phase::Exiting) {
        if (t.exited && t.exited->isPending()) return; // exit() goes on: the room is fully alive.
        if (t.exited && t.exited->failure() != nullptr) {
            return fail(concat("room '", room_ ? room_->resource().id : std::string("?"), "': exit() failed: ",
                               script::describe(*t.exited->failure())));
        }
        context.exitCoroutine_ = {};
        if (t.effect.effect == TransitionEffect::Fade) {
            // From wherever the room fade is (a fade_out() may have covered it already).
            context.takeRoomFade(1.0f, static_cast<double>(t.effect.duration), t.effect.color);
            t.phase = Transition::Phase::FadingOut;
        } else {
            t.phase = Transition::Phase::Swap;
        }
    }
    if (t.phase == Transition::Phase::FadingOut) {
        if (context.roomFade().amount < 1.0f) return; // The room goes on behind the fade.
        t.phase = Transition::Phase::Swap;
    }
    if (t.phase == Transition::Phase::Swap) {
        // The temporary (non-persistent) interfaces go first, after their exit() handlers; then
        // the departing room (cancelling what it owns); then the next room is created.
        const std::string id = t.destination.resource->id;
        if (!destroyTemporaryScenes()) return;
        if (auto entered = enterPrepared(t.path, t.destination, true); !entered) {
            return fail(concat("room '", id, "' could not be entered: ", entered.error().message));
        }
        if (!t.entry.empty()) {
            if (const auto* object = room_->object(t.entry)) context.entryObject_ = object->handle();
        }
        // init() prepares the room before anyone sees it: synchronously, without suspending.
        context.inRoomInit_ = true;
        auto init = room_->invokeRoom("init");
        context.inRoomInit_ = false;
        if (!init) return fail(concat("room '", id, "': init(): ", init.error().message));
        if (init->handled && init->state != script::CoroutineState::Finished) {
            return fail(concat("room '", id, "': init() ", init->error ? concat("failed: ", script::describe(*init->error))
                                                                        : std::string("was cancelled")));
        }
        if (t.effect.effect == TransitionEffect::Fade) {
            context.takeRoomFade(0.0f, static_cast<double>(t.effect.duration), t.effect.color);
            t.phase = Transition::Phase::FadingIn;
            return;
        }
        completeTransition();
        return;
    }
    if (t.phase == Transition::Phase::FadingIn) {
        if (context.roomFade().amount > 0.0f) return;
        completeTransition();
    }
}

void AdventureRuntime::completeTransition()
{
    AdventureContext& context = natives_.context();
    Transition& t = *transition_;
    const std::string id = t.destination.resource->id;
    {
        // Complete: the transition is over before ready() runs, so ready() may change rooms.
        context.releaseRoomFade();
        script::CompletionRef done = std::move(t.done);
        transition_.reset();
        context.transitioning_ = false;
        ready_ = script::CompletionToken::create();
        auto ready = room_->dispatchRoom("ready", {}, ready_);
        if (!ready) return fail(concat("room '", id, "': ready(): ", ready.error().message));
        if (!ready->handled) ready_ = {};
        done->recordCompleted();
        context.recorded_.push_back(std::move(done)); // Delivered by this update's publish().
    }
}

void AdventureRuntime::watchLifecycle()
{
    if (pendingFailure_) {
        std::string message = std::move(*pendingFailure_);
        pendingFailure_.reset();
        return fail(std::move(message));
    }
    if (startOutcome_ && !startOutcome_->isPending()) {
        const script::CompletionRef ended = std::move(startOutcome_); // Keeps the failure alive below.
        if (const auto* failed = ended->failure()) return fail(concat("start_game() failed: ", script::describe(*failed)));
    }
    if (ready_ && !ready_->isPending()) {
        const script::CompletionRef ended = std::move(ready_); // Keeps the failure alive below.
        const std::string id = room_ ? room_->resource().id : std::string("?");
        if (const auto* failed = ended->failure()) return fail(concat("room '", id, "': ready() failed: ", script::describe(*failed)));
    }
}

void AdventureRuntime::fail(std::string message)
{
    SCHUIMM_VERIFY(!host_.isUpdating(), "a session fails between script updates");
    if (failure_) return;
    host_.logger().error(category, concat("The game session stopped: ", message));
    failure_ = std::move(message);
    stopGameplay("the game session stopped");
}

void AdventureRuntime::stopGameplay(std::string_view reason)
{
    // Like a restart's teardown (GameSession::restart), but the runtime stays for inspection:
    // its interfaces, inventory and failure() remain; nothing of the game runs or plays any more.
    AdventureContext& context = natives_.context();
    if (transition_ && transition_->done && transition_->done->isPending()) {
        transition_->done->recordCancelled(std::string(reason));
        context.recorded_.push_back(transition_->done);
    }
    transition_.reset();
    context.transitioning_ = false;
    context.inRoomInit_ = false;
    context.exitCoroutine_ = {};
    ready_ = {};
    startOutcome_ = {};
    // Every coroutine of the game ends, whoever owns it: the session's (globals, items, the
    // lifecycle handlers), each interface's, then the room's with the room.
    // A fading interface is left opaque, as set_visible() leaves it (cancelling its waiter, or
    // cancelAll below, ends the fade itself).
    for (const auto& scene : interfaces_) {
        if (context.propertyAnimated(scene->handle(), AnimatedProperty::Opacity)) scene->setOpacity(1.0f);
    }
    host_.cancelOwner(owner_);
    for (const auto& scene : interfaces_) host_.cancelOwner(scene->owner());
    for (PendingUnload& pending : pendingUnloads_) {
        if (!pending.done || !pending.done->isPending()) continue;
        pending.done->recordCancelled(std::string(reason));
        context.recorded_.push_back(std::move(pending.done));
    }
    pendingUnloads_.clear();
    if (context.roomFade_.token && context.roomFade_.token->isPending()) {
        context.roomFade_.token->recordCancelled(std::string(reason));
        context.recorded_.push_back(std::move(context.roomFade_.token));
    }
    context.roomFade_ = {};
    leaveRoom();
    // Speech, sounds, walks and animation waits of every owner; then the music, at once.
    context.cancelAll(std::string(reason), true);
    if (music_) music_->stop(0.0);
    if (audio_) audio_->stopAll(reason, context.recorded_);
    context.publish();
}

} // namespace schuimm::adventure

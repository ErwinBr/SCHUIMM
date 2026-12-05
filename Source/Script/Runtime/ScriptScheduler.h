#pragma once

#include "Core/Common/Error.h"
#include "Script/Runtime/Completion.h"
#include "Script/Runtime/Coroutine.h"
#include "Script/Runtime/Interpreter.h"
#include "Script/Runtime/RuntimeTypes.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::script {

namespace snapshot {
class ScriptCapture;
class ScriptRestore;
} // namespace snapshot

// What happens when a coroutine executes more instructions in one update than its budget.
// The outcome of a synchronous invocation (ScriptScheduler::invokeNow).
struct InvokeResult {
    bool handled = false;               // False: no such handler; nothing ran.
    CoroutineState state = CoroutineState::Finished; // Finished, Failed or Cancelled when handled.
    std::optional<ScriptError> error;   // Failed: why.
};

enum class BudgetPolicy : std::uint8_t {
    Fail,    // Default: the coroutine fails with an ExecutionLimit error (script, function, line).
    Preempt, // The coroutine is paused and continues at the next update (a warning is reported once).
};

struct SchedulerSettings {
    std::uint64_t instructionBudget = 100'000; // Per coroutine per update.
    BudgetPolicy budgetPolicy = BudgetPolicy::Fail;
    // Scheduler time advances by deltaSeconds * timeScale per update. With the engine's frame
    // delta this is scaled game time; pass unscaled deltas (or a second scheduler) for UI scripts.
    double timeScale = 1.0;
    CoroutineLimits limits;
};

// Reported once per coroutine when it ends (and once when a Preempt budget warning occurs).
struct CoroutineEvent {
    enum class Kind : std::uint8_t { Finished, Failed, Cancelled, BudgetWarning };
    Kind kind = Kind::Finished;
    CoroutineHandle handle;
    std::string_view program;
    std::string_view function;
    const ScriptError* error = nullptr; // Failed and BudgetWarning.
};

// Result of ScriptScheduler::dispatch.
struct DispatchResult {
    // False: the script declares no handler for this object and event. That is a normal
    // condition (the event simply has no script behaviour), not an error.
    bool handled = false;
    // handled: the coroutine running the handler. It is Ready and runs at the next update (like
    // start()); its outcome is observed as for any coroutine: state(), result(), error() and
    // the event callback (a runtime error in the handler is a Failed coroutine).
    CoroutineHandle handle;
};

// Cooperative scheduler for script coroutines, driven by the game loop (no threads).
//
//   * update(dt) runs, in start order, every coroutine that is Ready or whose wait deadline has
//     been reached, each until it waits, yields, finishes, fails or exhausts its budget. A
//     coroutine runs at most once per update; one started during an update first runs in the
//     next one. update() never blocks.
//   * Time is an int64 nanosecond counter advanced by llround(dt * timeScale * 1e9) per update.
//     A wait keeps its remaining logical duration, llround(seconds * 1e9), which each later
//     update in which the coroutine is not frozen reduces by that update's delta. Integer time
//     does not accumulate floating-point error. Negative or non-finite deltas count as 0.
//   * A coroutine that waits resumes in the first update in which its remaining duration has
//     reached 0, never in the update in which it started waiting. wait(0) behaves like yield().
//   * Pausing: with a PauseResolver set, a coroutine whose pause context is pauseable is frozen
//     while the resolver reports the game as paused. A frozen coroutine runs no instructions and
//     its wait does not count down; it keeps its frames, registers, owner, awaited token and
//     place in the start order. A token resolved meanwhile makes it Ready, and its result waits
//     in the slot until it runs. Cancellation and owner cancellation ignore pausing.
//   * Exceptions: natives that throw fail their coroutine (see runCoroutine). An exception from
//     the event or trace callback propagates out of update(), but the scheduler stays usable:
//     the coroutine that was running is marked Failed and update() may be called again.
//   * Finished, failed and cancelled coroutines release their frames immediately but keep a small
//     record (state, error, result) until release()/releaseFinished(), so callers can inspect the
//     outcome. Reclamation policy: whoever owns a scheduler calls releaseFinished() regularly.
//     ScriptHost does so after every update, which also reclaims spawned coroutines whose
//     handles were discarded; freed slots are reused, so storage stays bounded by the number of
//     coroutines alive at once.
//   * spawn (the Spawn instruction) adds a Ready coroutine that inherits the spawning
//     coroutine's execution owner. It first runs in the next update, like start(). Spawned
//     coroutines are independent: they outlive the coroutine that spawned them and are not
//     cancelled with it.
//   * Awaiting a completion token (NativeResult::await) puts the coroutine in Waiting until the
//     token is resolved: completed makes it Ready, cancelled cancels it. Nothing polls.
//   * Cancellation never destroys a running coroutine's stack: cancelling the running coroutine
//     (from a native, e.g. the script's cancel()) is a request that takes effect when the
//     current native call returns. No further script code of it runs.
class ScriptScheduler {
public:
    using EventCallback = std::function<void(const CoroutineEvent&)>;

    explicit ScriptScheduler(SchedulerSettings settings = {});
    ~ScriptScheduler();

    ScriptScheduler(const ScriptScheduler&) = delete;
    ScriptScheduler& operator=(const ScriptScheduler&) = delete;

    // Creates a Ready coroutine running `function(arguments...)` of `program`, owned by `owner`.
    // A run of its own: the coroutine (and what it spawns) gets a fresh GlobalState.
    [[nodiscard]] Result<CoroutineHandle> start(std::shared_ptr<const Program> program, std::string_view function,
                                                std::vector<Value> arguments = {},
                                                ExecutionOwner owner = noExecutionOwner);
    // The same, for a game session: the coroutine reads and writes the global variables of
    // `globals` (and runs its program).
    // `completion`, when given, is resolved with the coroutine's outcome (as for dispatch): it
    // outlives the coroutine's record, which releaseFinished() reclaims after each update.
    [[nodiscard]] Result<CoroutineHandle> start(std::shared_ptr<GlobalState> globals, std::string_view function,
                                                std::vector<Value> arguments = {},
                                                ExecutionOwner owner = noExecutionOwner,
                                                Suspension suspension = Suspension::Allowed,
                                                CompletionRef completion = {}, PauseContext pause = {});

    // Invokes the handler `event` of the object declaration `object` ("object blender:" ...
    // "func look_at():") as a new coroutine, with `self` as the handler's object context and
    // `arguments` for its declared parameters. Event names are arbitrary; nothing is hardcoded.
    //   * a null `self` (id 0): InvalidArgument, checked first (a host error, never a no-op);
    //   * no such object or handler: {handled = false}, no coroutine, no error;
    //   * arguments that do not match the handler's parameters: InvalidArgument;
    //   * otherwise {handled = true, handle}.
    //
    // This form finds the object behaviour by name and gives the call a fresh GlobalState and
    // BehaviourInstance of its own: for scripts without variables and for tools. A game keeps one
    // instance per entity and dispatches through it (below), so the variables persist.
    [[nodiscard]] Result<DispatchResult> dispatch(std::shared_ptr<const Program> program, std::string_view object,
                                                  std::string_view event, ObjectRef self,
                                                  std::vector<Value> arguments = {},
                                                  ExecutionOwner owner = noExecutionOwner, PauseContext pause = {});
    // Invokes the handler `event` of the behaviour `instance` is an instance of, running for that
    // instance: its self, its instance variables and its session's globals. As above, except: a
    // null instance is InvalidArgument and an expired one InvalidState.
    // If supplied, completion belongs to this invocation. It resolves once when the handler
    // ends. Abandoning a pending completion cancels this handler only.
    [[nodiscard]] Result<DispatchResult> dispatch(std::shared_ptr<BehaviourInstance> instance, std::string_view event,
                                                  std::vector<Value> arguments = {},
                                                  ExecutionOwner owner = noExecutionOwner, CompletionRef completion = {},
                                                  PauseContext pause = {});

    // Runs the handler `event` of `instance` to completion now, inside the caller, as its own
    // coroutine with `owner`: a synchronous invocation for handlers that must have run before
    // the caller goes on (a room's init, an interface's init and exit). It never suspends: a
    // suspending native is rejected before its implementation runs, and wait, yield and
    // awaiting fail, also in functions the handler calls. It may spawn: spawned coroutines run
    // in the normal updates. It never runs update() or any other coroutine.
    //   * Nested invocations (a handler that invokes another) are limited to maxInvokeDepth and
    //     share one instruction budget (settings().instructionBudget); running out is an error.
    //   * A failure is reported like any coroutine's (the event callback) and returned.
    //   * Cancelling the invoked coroutine (its owner, during the run) ends it as Cancelled.
    //   * It runs whether or not the game is paused; `pause` is the context its spawns inherit.
    // InvalidState when the depth limit is reached; InvalidArgument/InvalidState as dispatch().
    static constexpr int maxInvokeDepth = 8;
    [[nodiscard]] Result<InvokeResult> invokeNow(std::shared_ptr<BehaviourInstance> instance, std::string_view event,
                                                 ExecutionOwner owner = noExecutionOwner, PauseContext pause = {});
    // The depth of synchronous invocations running now (0: none).
    [[nodiscard]] int invokeDepth() const noexcept { return invokeDepth_; }

    // The Spawn instruction: a Ready coroutine running function `index` of `program`, owned by
    // the owner of `parent` (the spawning coroutine), with its global state and, for a function
    // of the same behaviour, its behaviour instance.
    [[nodiscard]] Result<CoroutineHandle> spawn(CoroutineHandle parent, std::shared_ptr<const Program> program,
                                                std::uint32_t index, std::vector<Value> arguments);

    // Stops a coroutine that has not ended and releases its frames; a waiting coroutine gives up
    // its operation (see NativeResult::await). On the running coroutine it is a request that
    // takes effect when the current native call returns. Returns false if the handle is unknown
    // or stale or the coroutine has already ended (cancelling it again is harmless).
    bool cancel(CoroutineHandle handle);
    // Cancels every coroutine of `owner` that has not ended; returns how many.
    std::size_t cancelOwner(ExecutionOwner owner);
    // A new owner id, never returned before by this scheduler.
    [[nodiscard]] ExecutionOwner createOwner() noexcept { return ++lastOwner_; }
    [[nodiscard]] std::optional<ExecutionOwner> owner(CoroutineHandle handle) const;
    // Whether cancel() was called for the running coroutine (checked by the VM after natives).
    [[nodiscard]] bool isCancelRequested(CoroutineHandle handle) const;

    // Pausing (see the class comment). The resolver must outlive the scheduler or be reset.
    void setPauseResolver(const PauseResolver* resolver) noexcept { pauseResolver_ = resolver; }
    [[nodiscard]] const PauseResolver* pauseResolver() const noexcept { return pauseResolver_; }
    [[nodiscard]] bool isGamePaused() const noexcept { return pauseResolver_ != nullptr && pauseResolver_->isGamePaused(); }
    // Whether `context` is pauseable: its override, else its key (reserved keys, then the resolver).
    [[nodiscard]] bool isPauseable(const PauseContext& context) const;
    // The coroutine's pause context, effective pauseability and whether it is frozen now;
    // nullopt/false for an unknown, stale or ended coroutine.
    [[nodiscard]] std::optional<PauseContext> pauseContext(CoroutineHandle handle) const;
    [[nodiscard]] std::optional<bool> isPauseable(CoroutineHandle handle) const;
    [[nodiscard]] bool isFrozen(CoroutineHandle handle) const;
    // Sets the coroutine's explicit override (inherited by what it spawns from now on). False
    // if the coroutine is unknown, stale or ended.
    bool setPauseOverride(CoroutineHandle handle, bool pauseable);
    // The remaining duration of a timed wait in nanoseconds (nullopt: not in a timed wait).
    [[nodiscard]] std::optional<std::int64_t> remainingWait(CoroutineHandle handle) const;

    void update(double deltaSeconds);
    // Runs once after the runnable coroutines of the next (or current) update have had their
    // turns. A callback may queue work for a later update. It does not enter the interpreter.
    void afterUpdate(std::function<void()> callback);

    [[nodiscard]] std::optional<CoroutineState> state(CoroutineHandle handle) const;
    [[nodiscard]] const ScriptError* error(CoroutineHandle handle) const;      // Failed only.
    [[nodiscard]] const Value* result(CoroutineHandle handle) const;           // Finished only.

    // Forgets an ended coroutine (its handle becomes invalid). False if it is still running.
    bool release(CoroutineHandle handle);
    void releaseFinished();
    // Cancels and forgets every coroutine.
    void clear();

    [[nodiscard]] std::size_t activeCount() const noexcept; // Not yet ended.
    [[nodiscard]] std::size_t activeCount(ExecutionOwner owner) const noexcept; // Of one owner.
    [[nodiscard]] std::size_t size() const noexcept;        // Including ended, unreleased ones.
    // Slots allocated (in use or free for reuse): the scheduler's storage (diagnostics).
    [[nodiscard]] std::size_t slotCapacity() const noexcept { return slots_.size(); }
    // True while update() runs (i.e. inside a native or a callback called from it).
    [[nodiscard]] bool isUpdating() const noexcept { return updating_; }
    [[nodiscard]] std::int64_t timeNanoseconds() const noexcept { return now_; }
    [[nodiscard]] std::uint64_t updateCount() const noexcept { return updates_; }
    [[nodiscard]] const SchedulerSettings& settings() const noexcept { return settings_; }

    void setEventCallback(EventCallback callback) { callback_ = std::move(callback); }

    // Snapshots (ScriptSnapshot.h). Why the scheduler is not at a boundary where its coroutines
    // can be captured (an update or synchronous invocation runs, after-update callbacks or
    // cancellations are queued); nullopt when it is.
    [[nodiscard]] std::optional<std::string> snapshotIneligibility() const;
    // A coroutine rebuilt from a snapshot, with its scheduling state (ScriptRestore::commit).
    struct RestoredCoroutine {
        std::unique_ptr<Coroutine> coroutine;
        CoroutineState state = CoroutineState::Ready; // Ready or Waiting.
        bool timedWait = false;
        std::int64_t waitRemaining = 0;
        PauseContext pause;
        ExecutionOwner owner = noExecutionOwner;
        CompletionRef awaiting;
        std::uint32_t awaitResultRegister = noReturnRegister;
        std::uint32_t awaitImport = 0;
        bool abandonCancels = false;
        CompletionRef completion;
        bool budgetWarned = false;
    };
    // The handles restoreCoroutines will give `count` coroutines; nullopt unless the scheduler
    // has no coroutines and is not updating.
    [[nodiscard]] std::optional<std::vector<CoroutineHandle>> plannedRestoreHandles(std::size_t count) const;
    // Inserts the coroutines, in order, into a scheduler without coroutines (their handles are
    // plannedRestoreHandles(n)) and sets the clock. A Waiting coroutine whose token has not been
    // delivered subscribes to it; an invocation completion cancels its coroutine when abandoned.
    // Nothing runs. InvalidState if the scheduler has coroutines or is updating.
    [[nodiscard]] Result<std::vector<CoroutineHandle>> restoreCoroutines(std::vector<RestoredCoroutine> coroutines,
                                                                         std::int64_t timeNanoseconds);

    // Debug: called before every instruction of every coroutine (expensive; off by default).
    void setTraceCallback(TraceCallback callback) { trace_ = std::move(callback); }

private:
    friend class CompletionToken;
    friend class snapshot::ScriptCapture;

    struct Slot {
        std::uint32_t generation = 1;
        bool used = false;
        CoroutineState state = CoroutineState::Ready;
        std::unique_ptr<Coroutine> coroutine;
        bool timedWait = false;         // Waiting for waitRemaining nanoseconds of unfrozen time.
        std::int64_t waitRemaining = 0;
        PauseContext pause;
        std::uint64_t startedInUpdate = 0;
        std::uint64_t sequence = 0; // Start order.
        bool budgetWarned = false;
        std::optional<ScriptError> error;
        std::string program;
        std::string function;
        ExecutionOwner owner = noExecutionOwner;
        bool cancelRequested = false;
        CompletionRef completion;    // Optional token resolved when a linked invocation ends.
        std::uint32_t awaitResultRegister = noReturnRegister; // Where an awaited result goes.
        std::uint32_t awaitImport = 0;                        // The native awaiting it (its type).
        CompletionRef awaiting;      // The token a Waiting coroutine waits for.
        bool abandonCancels = false; // Give up `awaiting` when cancelled (abandon handler).
    };

    // Restores updating_/running_ when update() exits, also by an exception from a callback.
    class UpdateGuard;
    friend class UpdateGuard;

    CoroutineHandle add(std::unique_ptr<Coroutine> coroutine, ExecutionOwner owner, PauseContext pause);
    [[nodiscard]] bool frozen(const Slot& slot, bool gamePaused) const;
    // From CompletionToken::resolve: the token `handle` waits for has been resolved.
    void onTokenResolved(CoroutineHandle handle, const CompletionToken& token);
    // Cancels a coroutine that is not running; abandons its operation if requested.
    void cancelSlot(Slot& slot, CoroutineHandle handle);
    Slot* find(CoroutineHandle handle);
    const Slot* find(CoroutineHandle handle) const;
    void finish(Slot& slot, CoroutineHandle handle, CoroutineState state);
    void emit(CoroutineEvent::Kind kind, const Slot& slot, CoroutineHandle handle);

    SchedulerSettings settings_;
    std::deque<Slot> slots_; // Stable element addresses: natives and callbacks may start coroutines.
    std::vector<std::uint32_t> order_; // Slot indices in start order.
    std::int64_t now_ = 0;
    std::int64_t lastDelta_ = 0; // Nanoseconds added by the current (last) update.
    const PauseResolver* pauseResolver_ = nullptr;
    std::uint64_t updates_ = 0;
    std::uint64_t nextSequence_ = 0;
    ExecutionOwner lastOwner_ = noExecutionOwner;
    bool updating_ = false;
    std::uint32_t running_ = 0xFFFFFFFFu;
    int invokeDepth_ = 0;
    InstructionBudget* invokeBudget_ = nullptr; // The outermost synchronous invocation's, shared by nested ones.
    std::deque<CoroutineHandle> pendingCancellations_;
    bool cancelling_ = false;
    std::vector<std::function<void()>> afterUpdate_;
    EventCallback callback_;
    TraceCallback trace_;
};

// Converts seconds to scheduler nanoseconds: nullopt for negative, non-finite or absurdly
// large (> 1e9 s) durations.
[[nodiscard]] std::optional<std::int64_t> secondsToNanoseconds(double seconds) noexcept;

} // namespace schuimm::script

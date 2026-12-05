#include "Script/Runtime/ScriptScheduler.h"

#include "Core/Common/Assert.h"
#include "Core/Common/StringBuilder.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>

namespace schuimm::script {

std::optional<std::int64_t> secondsToNanoseconds(double seconds) noexcept
{
    if (!std::isfinite(seconds) || seconds < 0.0 || seconds > 1e9) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(std::llround(seconds * 1e9));
}

class ScriptScheduler::UpdateGuard {
public:
    explicit UpdateGuard(ScriptScheduler& scheduler) noexcept
        : scheduler_(scheduler)
        , exceptions_(std::uncaught_exceptions())
    {
        scheduler_.updating_ = true;
    }

    UpdateGuard(const UpdateGuard&) = delete;
    UpdateGuard& operator=(const UpdateGuard&) = delete;

    ~UpdateGuard()
    {
        const std::uint32_t running = scheduler_.running_;
        if (std::uncaught_exceptions() > exceptions_ && running < scheduler_.slots_.size()) {
            Slot& slot = scheduler_.slots_[running];
            if (slot.used && slot.state == CoroutineState::Running) {
                // Unwinding from a callback in the middle of this coroutine's run: its state is
                // unknown, so it fails. No event is emitted (a throwing callback must not run
                // again while unwinding).
                ScriptError error;
                error.kind = ScriptErrorKind::Runtime;
                error.message = "Aborted by an exception thrown from a scheduler callback";
                error.script = slot.program;
                error.function = slot.function;
                slot.error = std::move(error);
                slot.state = CoroutineState::Failed;
                slot.coroutine->releaseFrames();
                if (auto completion = std::move(slot.completion)) completion->fail(*slot.error);
            }
        }
        scheduler_.running_ = 0xFFFFFFFFu;
        scheduler_.updating_ = false;
    }

private:
    ScriptScheduler& scheduler_;
    int exceptions_;
};

ScriptScheduler::ScriptScheduler(SchedulerSettings settings)
    : settings_(settings)
{
}

ScriptScheduler::~ScriptScheduler()
{
    // Tokens may outlive the scheduler: unsubscribe (without abandoning: the engine objects an
    // abandon handler refers to may already be gone).
    for (std::uint32_t index = 0; index < slots_.size(); ++index) {
        Slot& slot = slots_[index];
        if (slot.awaiting) {
            slot.awaiting->removeWaiter(*this, {index, slot.generation});
        }
        if (slot.completion) slot.completion->recordCancelled("scheduler destroyed");
    }
}

ScriptScheduler::Slot* ScriptScheduler::find(CoroutineHandle handle)
{
    if (handle.index >= slots_.size()) return nullptr;
    Slot& slot = slots_[handle.index];
    return (slot.used && slot.generation == handle.generation) ? &slot : nullptr;
}

const ScriptScheduler::Slot* ScriptScheduler::find(CoroutineHandle handle) const
{
    return const_cast<ScriptScheduler*>(this)->find(handle);
}

Result<CoroutineHandle> ScriptScheduler::start(std::shared_ptr<const Program> program, std::string_view function,
                                               std::vector<Value> arguments, ExecutionOwner owner)
{
    auto coroutine = Coroutine::create(std::move(program), function, std::move(arguments), settings_.limits);
    if (!coroutine) {
        return std::unexpected(coroutine.error());
    }
    return add(std::move(*coroutine), owner, {});
}

Result<CoroutineHandle> ScriptScheduler::start(std::shared_ptr<GlobalState> globals, std::string_view function,
                                               std::vector<Value> arguments, ExecutionOwner owner, Suspension suspension,
                                               CompletionRef completion, PauseContext pause)
{
    if (!globals || !globals->program()) {
        return makeError(ErrorCode::InvalidArgument, "No global state");
    }
    if (completion && !completion->isPending()) {
        return makeError(ErrorCode::InvalidArgument, "The start completion token is already resolved");
    }
    auto coroutine = Coroutine::create(globals->program(), function, std::move(arguments), settings_.limits);
    if (!coroutine) {
        return std::unexpected(coroutine.error());
    }
    (*coroutine)->suspension_ = suspension;
    (*coroutine)->bindState(std::move(globals));
    const CoroutineHandle handle = add(std::move(*coroutine), owner, pause);
    if (completion) {
        completion->setAbandonHandler([this, handle] { cancel(handle); });
        slots_[handle.index].completion = std::move(completion);
    }
    return handle;
}

Result<CoroutineHandle> ScriptScheduler::spawn(CoroutineHandle parent, std::shared_ptr<const Program> program,
                                               std::uint32_t index, std::vector<Value> arguments)
{
    const Slot* spawner = find(parent);
    const ExecutionOwner owner = spawner != nullptr ? spawner->owner : noExecutionOwner;
    const PauseContext pause = spawner != nullptr ? spawner->pause : PauseContext{};
    auto coroutine = Coroutine::createCall(std::move(program), index, std::move(arguments), settings_.limits);
    if (!coroutine) {
        return std::unexpected(coroutine.error());
    }
    // The spawned call shares the spawner's state: the session's globals and, for a function of
    // the spawner's behaviour, its instance (the function runs for the same entity).
    const Coroutine* parentCoroutine = spawner != nullptr ? spawner->coroutine.get() : nullptr;
    const auto behaviour = (*coroutine)->program().behaviourOf(index);
    std::shared_ptr<BehaviourInstance> instance;
    if (behaviour) {
        if (parentCoroutine == nullptr || !parentCoroutine->instance() ||
            parentCoroutine->instance()->behaviour() != *behaviour) {
            return makeError(ErrorCode::InvalidArgument, "A behaviour's function can only be spawned by its own behaviour");
        }
        instance = parentCoroutine->instance();
    }
    if (parentCoroutine != nullptr && parentCoroutine->globals()) {
        (*coroutine)->bindState(parentCoroutine->globals(), std::move(instance));
    }
    return add(std::move(*coroutine), owner, pause);
}

Result<DispatchResult> ScriptScheduler::dispatch(std::shared_ptr<const Program> program, std::string_view object,
                                                 std::string_view event, ObjectRef self, std::vector<Value> arguments,
                                                 ExecutionOwner owner, PauseContext pause)
{
    if (!program) {
        return makeError(ErrorCode::InvalidArgument, "No program");
    }
    if (self.isNull()) {
        return makeError(ErrorCode::InvalidArgument, "Dispatch requires a non-null object handle");
    }
    const auto behaviour = program->findBehaviour(BehaviourKind::Object, {}, object);
    if (!behaviour || !program->findHandler(*behaviour, event)) {
        return DispatchResult{};
    }
    // A fresh state for this call only (see the declaration).
    auto instance = BehaviourInstance::create(GlobalState::create(std::move(program)), *behaviour, Value::fromObject(self));
    if (!instance) {
        return std::unexpected(instance.error());
    }
    return dispatch(std::move(*instance), event, std::move(arguments), owner, {}, pause);
}

Result<DispatchResult> ScriptScheduler::dispatch(std::shared_ptr<BehaviourInstance> instance, std::string_view event,
                                                 std::vector<Value> arguments, ExecutionOwner owner, CompletionRef completion,
                                                 PauseContext pause)
{
    if (!instance) {
        return makeError(ErrorCode::InvalidArgument, "No behaviour instance");
    }
    if (instance->isExpired()) {
        return makeError(ErrorCode::InvalidState, concat("Cannot dispatch '", event, "': the behaviour instance has expired"));
    }
    const std::shared_ptr<const Program>& program = instance->globals()->program();
    const auto function = program->findHandler(instance->behaviour(), event);
    if (!function) {
        return DispatchResult{};
    }
    auto coroutine = Coroutine::createHandler(std::move(instance), *function, std::move(arguments), settings_.limits);
    if (!coroutine) {
        return std::unexpected(coroutine.error());
    }
    if (completion && !completion->isPending()) {
        return makeError(ErrorCode::InvalidArgument, "The invocation completion token is already resolved");
    }
    const auto handle = add(std::move(*coroutine), owner, pause);
    if (completion) {
        completion->setAbandonHandler([this, handle] { cancel(handle); });
        slots_[handle.index].completion = std::move(completion);
    }
    return DispatchResult{true, handle};
}

Result<InvokeResult> ScriptScheduler::invokeNow(std::shared_ptr<BehaviourInstance> instance, std::string_view event,
                                                ExecutionOwner owner, PauseContext pause)
{
    if (!instance) {
        return makeError(ErrorCode::InvalidArgument, "No behaviour instance");
    }
    if (instance->isExpired()) {
        return makeError(ErrorCode::InvalidState, concat("Cannot invoke '", event, "': the behaviour instance has expired"));
    }
    const auto function = instance->globals()->program()->findHandler(instance->behaviour(), event);
    if (!function) {
        return InvokeResult{};
    }
    if (invokeDepth_ >= maxInvokeDepth) {
        return makeError(ErrorCode::InvalidState,
                         concat("Cannot invoke '", event, "': synchronous invocations are nested more than ", maxInvokeDepth, " deep"));
    }
    auto coroutine = Coroutine::createHandler(std::move(instance), *function, {}, settings_.limits);
    if (!coroutine) {
        return std::unexpected(coroutine.error());
    }
    (*coroutine)->suspension_ = Suspension::Forbidden;
    const CoroutineHandle handle = add(std::move(*coroutine), owner, pause);
    Slot& slot = slots_[handle.index]; // A deque: stable while nested invocations add slots.
    slot.startedInUpdate = updates_;   // Never picked up by an update loop that is running now.
    // The outermost invocation brings the budget; nested ones consume the same one as they run,
    // after what the invocations around them have already executed.
    InstructionBudget own{settings_.instructionBudget, 0};
    InstructionBudget* const enclosing = invokeBudget_;
    if (invokeBudget_ == nullptr) invokeBudget_ = &own;

    const std::uint32_t outer = running_;
    ++invokeDepth_;
    slot.state = CoroutineState::Running;
    running_ = handle.index;
    NativeContext context{handle, slot.program, now_, nullptr, this};
    RunResult run;
    try {
        run = runCoroutine(*slot.coroutine, *invokeBudget_, context, trace_ ? &trace_ : nullptr);
    } catch (...) {
        running_ = outer;
        --invokeDepth_;
        invokeBudget_ = enclosing;
        throw;
    }
    running_ = outer;
    --invokeDepth_;
    invokeBudget_ = enclosing;

    switch (run.outcome) {
    case RunOutcome::Finished: finish(slot, handle, CoroutineState::Finished); break;
    case RunOutcome::Cancelled: finish(slot, handle, CoroutineState::Cancelled); break;
    case RunOutcome::Failed:
    case RunOutcome::BudgetExhausted:
        slot.error = std::move(run.error);
        finish(slot, handle, CoroutineState::Failed);
        break;
    default:
        // The interpreter refuses every suspension of a Forbidden coroutine; be defensive.
        ScriptError error;
        error.kind = ScriptErrorKind::Native;
        error.message = "a synchronous handler cannot suspend";
        error.script = slot.program;
        error.function = slot.function;
        slot.error = std::move(error);
        finish(slot, handle, CoroutineState::Failed);
        break;
    }
    InvokeResult result;
    result.handled = true;
    result.state = slot.state;
    if (slot.error) result.error = *slot.error;
    return result;
}

CoroutineHandle ScriptScheduler::add(std::unique_ptr<Coroutine> coroutine, ExecutionOwner owner, PauseContext pause)
{
    std::uint32_t index = 0;
    while (index < slots_.size() && slots_[index].used) {
        ++index;
    }
    if (index == slots_.size()) {
        slots_.emplace_back();
    }
    Slot& slot = slots_[index];
    slot.used = true;
    slot.state = CoroutineState::Ready;
    slot.program = coroutine->program().name();
    slot.function = coroutine->entryFunction();
    slot.coroutine = std::move(coroutine);
    slot.timedWait = false;
    slot.waitRemaining = 0;
    slot.pause = pause;
    slot.startedInUpdate = updating_ ? updates_ : 0;
    slot.sequence = nextSequence_++;
    slot.budgetWarned = false;
    slot.error.reset();
    slot.owner = owner;
    slot.cancelRequested = false;
    slot.completion = {};
    slot.awaiting = {};
    slot.awaitResultRegister = noReturnRegister;
    slot.abandonCancels = false;
    order_.push_back(index);
    return CoroutineHandle{index, slot.generation};
}

void ScriptScheduler::emit(CoroutineEvent::Kind kind, const Slot& slot, CoroutineHandle handle)
{
    if (callback_) {
        CoroutineEvent event;
        event.kind = kind;
        event.handle = handle;
        event.program = slot.program;
        event.function = slot.function;
        event.error = slot.error ? &*slot.error : nullptr;
        callback_(event);
    }
}

void ScriptScheduler::finish(Slot& slot, CoroutineHandle handle, CoroutineState state)
{
    if (slot.awaiting) {
        slot.awaiting->removeWaiter(*this, handle);
        slot.awaiting = {};
    }
    slot.cancelRequested = false;
    slot.state = state;
    if (state != CoroutineState::Finished) {
        slot.coroutine->releaseFrames(); // Finished keeps its (frame-less) result value.
    }
    const auto kind = state == CoroutineState::Finished
                          ? CoroutineEvent::Kind::Finished
                          : (state == CoroutineState::Failed ? CoroutineEvent::Kind::Failed : CoroutineEvent::Kind::Cancelled);
    auto completion = std::move(slot.completion);
    if (completion) {
        switch (state) {
        case CoroutineState::Finished: completion->recordCompleted(); break;
        case CoroutineState::Failed: completion->recordFailed(*slot.error); break;
        default: completion->recordCancelled("handler cancelled"); break;
        }
    }
    try {
        emit(kind, slot, handle);
    } catch (...) {
        if (completion) completion->deliver();
        throw;
    }
    if (completion) completion->deliver();
}

void ScriptScheduler::cancelSlot(Slot& slot, CoroutineHandle handle)
{
    // Keep the token for the abandon handler: finish() drops the subscription.
    const CompletionRef abandoned = slot.abandonCancels ? slot.awaiting : CompletionRef{};
    try {
        finish(slot, handle, CoroutineState::Cancelled);
    } catch (...) {
        if (abandoned) abandoned->abandon();
        throw;
    }
    if (abandoned) {
        abandoned->abandon(); // After the coroutine has ended: the handler may resolve the token.
    }
}

bool ScriptScheduler::cancel(CoroutineHandle handle)
{
    Slot* slot = find(handle);
    if (slot == nullptr || isTerminal(slot->state)) {
        return false;
    }
    if (handle.index == running_) {
        slot->cancelRequested = true; // Applied by the VM when the current native call returns.
        return true;
    }
    // Linked invocation chains can cross many scheduler updates. Drain cancellations without
    // recursing through each caller or target's completion callback.
    pendingCancellations_.push_back(handle);
    if (cancelling_) return true;
    cancelling_ = true;
    std::exception_ptr callbackError;
    while (!pendingCancellations_.empty()) {
        const auto next = pendingCancellations_.front();
        pendingCancellations_.pop_front();
        Slot* pending = find(next);
        if (pending == nullptr || isTerminal(pending->state)) continue;
        try {
            cancelSlot(*pending, next);
        } catch (...) {
            if (!callbackError) callbackError = std::current_exception();
        }
    }
    cancelling_ = false;
    if (callbackError) std::rethrow_exception(callbackError);
    return true;
}

std::size_t ScriptScheduler::cancelOwner(ExecutionOwner owner)
{
    if (owner == noExecutionOwner) {
        return 0;
    }
    std::size_t count = 0;
    for (std::uint32_t index = 0; index < slots_.size(); ++index) {
        Slot& slot = slots_[index];
        if (slot.used && slot.owner == owner && !isTerminal(slot.state) && cancel({index, slot.generation})) {
            ++count;
        }
    }
    return count;
}

std::optional<ExecutionOwner> ScriptScheduler::owner(CoroutineHandle handle) const
{
    const Slot* slot = find(handle);
    if (slot == nullptr) return std::nullopt;
    return slot->owner;
}

bool ScriptScheduler::isCancelRequested(CoroutineHandle handle) const
{
    const Slot* slot = find(handle);
    return slot != nullptr && slot->cancelRequested;
}

bool ScriptScheduler::isPauseable(const PauseContext& context) const
{
    if (context.override) return *context.override;
    if (context.key == pauseKeyGlobal) return true;
    if (context.key == pauseKeyGlobalUnpauseable) return false;
    return pauseResolver_ == nullptr || pauseResolver_->isPauseable(context.key);
}

bool ScriptScheduler::frozen(const Slot& slot, bool gamePaused) const
{
    return gamePaused && isPauseable(slot.pause);
}

std::optional<PauseContext> ScriptScheduler::pauseContext(CoroutineHandle handle) const
{
    const Slot* slot = find(handle);
    if (slot == nullptr || isTerminal(slot->state)) return std::nullopt;
    return slot->pause;
}

std::optional<bool> ScriptScheduler::isPauseable(CoroutineHandle handle) const
{
    const auto context = pauseContext(handle);
    if (!context) return std::nullopt;
    return isPauseable(*context);
}

bool ScriptScheduler::isFrozen(CoroutineHandle handle) const
{
    const Slot* slot = find(handle);
    return slot != nullptr && !isTerminal(slot->state) && frozen(*slot, isGamePaused());
}

bool ScriptScheduler::setPauseOverride(CoroutineHandle handle, bool pauseable)
{
    Slot* slot = find(handle);
    if (slot == nullptr || isTerminal(slot->state)) return false;
    slot->pause.override = pauseable;
    return true;
}

std::optional<std::int64_t> ScriptScheduler::remainingWait(CoroutineHandle handle) const
{
    const Slot* slot = find(handle);
    if (slot == nullptr || slot->state != CoroutineState::Waiting || !slot->timedWait) return std::nullopt;
    return slot->waitRemaining;
}

void ScriptScheduler::onTokenResolved(CoroutineHandle handle, const CompletionToken& token)
{
    Slot* slot = find(handle);
    if (slot == nullptr || slot->awaiting.get() != &token || slot->state != CoroutineState::Waiting) {
        return;
    }
    if (token.state() == CompletionToken::State::Completed || token.state() == CompletionToken::State::Failed) {
        if (token.state() == CompletionToken::State::Completed && slot->awaitResultRegister == noReturnRegister) {
            slot->awaiting = {};
        }
        slot->state = CoroutineState::Ready;
        slot->timedWait = false;
        return;
    }
    slot->abandonCancels = false; // The operation ended by itself: nothing to abandon.
    cancel(handle);
}

std::optional<std::string> ScriptScheduler::snapshotIneligibility() const
{
    if (updating_) return std::string("the scheduler is updating");
    if (invokeDepth_ > 0) return std::string("a synchronous invocation is running");
    if (!afterUpdate_.empty()) return std::string("after-update callbacks are queued");
    if (cancelling_ || !pendingCancellations_.empty()) return std::string("cancellations are in progress");
    return std::nullopt;
}

std::optional<std::vector<CoroutineHandle>> ScriptScheduler::plannedRestoreHandles(std::size_t count) const
{
    if (updating_ || invokeDepth_ > 0 || !order_.empty() ||
        std::any_of(slots_.begin(), slots_.end(), [](const Slot& slot) { return slot.used; })) {
        return std::nullopt;
    }
    std::vector<CoroutineHandle> handles;
    handles.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto index = static_cast<std::uint32_t>(i);
        handles.push_back({index, i < slots_.size() ? slots_[i].generation : 1u});
    }
    return handles;
}

Result<std::vector<CoroutineHandle>> ScriptScheduler::restoreCoroutines(std::vector<RestoredCoroutine> coroutines,
                                                                        std::int64_t timeNanoseconds)
{
    auto planned = plannedRestoreHandles(coroutines.size());
    if (!planned) {
        return makeError(ErrorCode::InvalidState, "Coroutines can only be restored into an idle scheduler without coroutines");
    }
    for (std::size_t i = 0; i < coroutines.size(); ++i) {
        RestoredCoroutine& restored = coroutines[i];
        if (i == slots_.size()) slots_.emplace_back();
        Slot& slot = slots_[i];
        slot.used = true;
        slot.state = restored.state;
        slot.program = restored.coroutine->program().name();
        slot.function = restored.coroutine->entryFunction();
        slot.coroutine = std::move(restored.coroutine);
        slot.timedWait = restored.timedWait;
        slot.waitRemaining = restored.waitRemaining;
        slot.pause = restored.pause;
        slot.startedInUpdate = 0; // Runs in the next update.
        slot.sequence = nextSequence_++;
        slot.budgetWarned = restored.budgetWarned;
        slot.error.reset();
        slot.owner = restored.owner;
        slot.cancelRequested = false;
        slot.completion = std::move(restored.completion);
        slot.awaiting = std::move(restored.awaiting);
        slot.awaitResultRegister = restored.awaitResultRegister;
        slot.awaitImport = restored.awaitImport;
        slot.abandonCancels = restored.abandonCancels;
        order_.push_back(static_cast<std::uint32_t>(i));
    }
    for (const CoroutineHandle handle : *planned) {
        Slot& slot = slots_[handle.index];
        if (slot.completion) {
            slot.completion->setAbandonHandler([this, handle] { cancel(handle); });
        }
        if (slot.state == CoroutineState::Waiting && slot.awaiting && !slot.awaiting->isDelivered()) {
            slot.awaiting->addWaiter(*this, handle);
        }
    }
    now_ = timeNanoseconds;
    lastDelta_ = 0;
    return std::move(*planned);
}

void ScriptScheduler::afterUpdate(std::function<void()> callback)
{
    afterUpdate_.push_back(std::move(callback));
}

void ScriptScheduler::update(double deltaSeconds)
{
    SCHUIMM_VERIFY(!updating_, "ScriptScheduler::update called re-entrantly");
    ++updates_;
    const double scaled = deltaSeconds * settings_.timeScale;
    lastDelta_ = 0;
    if (std::isfinite(scaled) && scaled > 0.0) {
        const double nanoseconds = std::min(scaled * 1e9, 1e15); // At most ~11.6 days per update.
        lastDelta_ = static_cast<std::int64_t>(std::llround(nanoseconds));
        now_ += lastDelta_;
    }
    const UpdateGuard guard(*this);
    // Coroutines started during this update are appended to order_ but skipped below.
    const std::size_t count = order_.size();
    // Time first, at the boundary: the delta elapsed before this update, so it counts for the
    // timed waits that were not frozen then, before any coroutine can pause or resume the game
    // or change a pauseability. Never below zero (the remaining wait is inspectable state).
    if (lastDelta_ > 0) {
        const bool paused = isGamePaused();
        for (std::size_t i = 0; i < count; ++i) {
            Slot& slot = slots_[order_[i]];
            if (!slot.used || slot.state != CoroutineState::Waiting || !slot.timedWait || frozen(slot, paused)) continue;
            slot.waitRemaining = std::max<std::int64_t>(0, slot.waitRemaining - lastDelta_);
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t index = order_[i];
        Slot& slot = slots_[index];
        if (!slot.used || isTerminal(slot.state) || slot.startedInUpdate == updates_) {
            continue;
        }
        // Who runs is asked per coroutine, now: one earlier in this update may have paused or
        // resumed the game. A frozen one runs no instructions; a wait that ran out meanwhile
        // continues in the first update it is not frozen.
        if (frozen(slot, isGamePaused())) continue;
        if (slot.state == CoroutineState::Waiting) {
            if (!slot.timedWait) continue; // Awaiting a token: woken by its resolution.
            if (slot.waitRemaining > 0) continue;
            slot.timedWait = false;
        }
        const CoroutineHandle handle{index, slot.generation};
        if (slot.state == CoroutineState::Ready && slot.awaiting) {
            auto completion = std::move(slot.awaiting);
            slot.abandonCancels = false;
            if (const auto* failure = completion->failure()) {
                slot.error = slot.coroutine->awaitError(*failure);
                finish(slot, handle, CoroutineState::Failed);
                continue;
            }
            if (slot.awaitResultRegister != noReturnRegister) {
                // The payload is checked against the awaiting native's result type now, when the
                // waiter continues (it may have been recorded long before, e.g. while frozen).
                auto value = awaitedResult(slot.coroutine->program(), slot.awaitImport, completion->result());
                if (!value) {
                    slot.awaitResultRegister = noReturnRegister;
                    ScriptError cause;
                    cause.kind = ScriptErrorKind::Native;
                    cause.message = std::move(value.error());
                    slot.error = slot.coroutine->awaitError(cause);
                    finish(slot, handle, CoroutineState::Failed);
                    continue;
                }
                slot.coroutine->registers_[slot.awaitResultRegister] = std::move(*value);
            }
            slot.awaitResultRegister = noReturnRegister;
        }
        slot.state = CoroutineState::Running;
        running_ = index;
        NativeContext context{handle, slot.program, now_, nullptr, this};
        RunResult run = runCoroutine(*slot.coroutine, settings_.instructionBudget, context, trace_ ? &trace_ : nullptr);
        running_ = 0xFFFFFFFFu;
        Slot& after = slot;
        switch (run.outcome) {
        case RunOutcome::Finished: finish(after, handle, CoroutineState::Finished); break;
        case RunOutcome::Failed:
            after.error = std::move(run.error);
            finish(after, handle, CoroutineState::Failed);
            break;
        case RunOutcome::Waiting:
            if (run.waitNanoseconds == 0) {
                after.state = CoroutineState::Ready;
            } else {
                after.state = CoroutineState::Waiting;
                after.timedWait = true;
                after.waitRemaining = run.waitNanoseconds;
            }
            break;
        case RunOutcome::Yielded: after.state = CoroutineState::Ready; break;
        case RunOutcome::Cancelled: finish(after, handle, CoroutineState::Cancelled); break;
        case RunOutcome::Awaiting:
            after.state = CoroutineState::Waiting;
            after.timedWait = false;
            after.awaiting = std::move(run.token);
            after.abandonCancels = run.abandonCancels;
            after.awaitResultRegister = run.awaitResultRegister;
            after.awaitImport = run.awaitImport;
            after.awaiting->addWaiter(*this, handle);
            break;
        case RunOutcome::BudgetExhausted:
            if (settings_.budgetPolicy == BudgetPolicy::Fail) {
                after.error = std::move(run.error);
                finish(after, handle, CoroutineState::Failed);
            } else {
                after.state = CoroutineState::Ready;
                if (!after.budgetWarned) {
                    after.budgetWarned = true;
                    after.error = std::move(run.error);
                    emit(CoroutineEvent::Kind::BudgetWarning, after, handle);
                    slots_[index].error.reset();
                }
            }
            break;
        }
    }
    auto callbacks = std::exchange(afterUpdate_, {});
    std::exception_ptr callbackError;
    for (auto& callback : callbacks) {
        try {
            callback();
        } catch (...) {
            if (!callbackError) callbackError = std::current_exception();
        }
    }
    if (callbackError) std::rethrow_exception(callbackError);
}

std::optional<CoroutineState> ScriptScheduler::state(CoroutineHandle handle) const
{
    const Slot* slot = find(handle);
    if (slot == nullptr) return std::nullopt;
    return slot->state;
}

const ScriptError* ScriptScheduler::error(CoroutineHandle handle) const
{
    const Slot* slot = find(handle);
    return (slot != nullptr && slot->state == CoroutineState::Failed && slot->error) ? &*slot->error : nullptr;
}

const Value* ScriptScheduler::result(CoroutineHandle handle) const
{
    const Slot* slot = find(handle);
    return (slot != nullptr && slot->state == CoroutineState::Finished) ? &slot->coroutine->result() : nullptr;
}

bool ScriptScheduler::release(CoroutineHandle handle)
{
    Slot* slot = find(handle);
    if (slot == nullptr || !isTerminal(slot->state) || updating_) {
        return false;
    }
    slot->coroutine.reset();
    slot->error.reset();
    slot->awaiting = {};
    slot->used = false;
    ++slot->generation;
    order_.erase(std::remove(order_.begin(), order_.end(), handle.index), order_.end());
    return true;
}

void ScriptScheduler::releaseFinished()
{
    SCHUIMM_VERIFY(!updating_, "releaseFinished during update");
    for (std::uint32_t index = 0; index < slots_.size(); ++index) {
        if (slots_[index].used && isTerminal(slots_[index].state)) {
            release({index, slots_[index].generation});
        }
    }
}

void ScriptScheduler::clear()
{
    SCHUIMM_VERIFY(!updating_, "clear during update");
    for (std::uint32_t index = 0; index < slots_.size(); ++index) {
        Slot& slot = slots_[index];
        if (slot.used && !isTerminal(slot.state)) {
            cancel({index, slot.generation});
        }
    }
    afterUpdate_.clear();
    releaseFinished();
}

std::size_t ScriptScheduler::activeCount() const noexcept
{
    return static_cast<std::size_t>(std::count_if(slots_.begin(), slots_.end(), [](const Slot& slot) {
        return slot.used && !isTerminal(slot.state);
    }));
}

std::size_t ScriptScheduler::activeCount(ExecutionOwner owner) const noexcept
{
    return static_cast<std::size_t>(std::count_if(slots_.begin(), slots_.end(), [owner](const Slot& slot) {
        return slot.used && slot.owner == owner && !isTerminal(slot.state);
    }));
}

std::size_t ScriptScheduler::size() const noexcept
{
    return static_cast<std::size_t>(std::count_if(slots_.begin(), slots_.end(), [](const Slot& slot) { return slot.used; }));
}

} // namespace schuimm::script

#include "Script/Runtime/Completion.h"

#include "Script/Runtime/ScriptScheduler.h"

#include <algorithm>
#include <utility>

namespace schuimm::script {

namespace {
std::int64_t liveTokens = 0;
} // namespace

const char* toString(CompletionToken::State state) noexcept
{
    switch (state) {
    case CompletionToken::State::Pending: return "pending";
    case CompletionToken::State::Completed: return "completed";
    case CompletionToken::State::Failed: return "failed";
    case CompletionToken::State::Cancelled: return "cancelled";
    }
    return "?";
}

CompletionToken::CompletionToken() { ++liveTokens; }

CompletionToken::~CompletionToken() { --liveTokens; }

std::int64_t CompletionToken::liveCount() noexcept { return liveTokens; }

CompletionRef CompletionToken::create() { return CompletionRef::adopt(new CompletionToken()); }

void CompletionToken::release() noexcept
{
    if (--references_ == 0) {
        delete this;
    }
}

void CompletionToken::recordCompleted(Value result)
{
    if (!isPending()) return;
    result_ = std::move(result);
    record(State::Completed, {});
}

void CompletionToken::recordFailed(ScriptError error)
{
    if (!isPending()) return;
    error_ = std::make_unique<ScriptError>(std::move(error));
    record(State::Failed, {});
}

void CompletionToken::recordCancelled(std::string reason) { record(State::Cancelled, std::move(reason)); }

void CompletionToken::complete(Value result)
{
    recordCompleted(std::move(result));
    deliver();
}

void CompletionToken::fail(ScriptError error)
{
    recordFailed(std::move(error));
    deliver();
}

void CompletionToken::cancel(std::string reason)
{
    recordCancelled(std::move(reason));
    deliver();
}

void CompletionToken::setNotAwaitable(std::string message)
{
    awaitable_ = false;
    notAwaitable_ = std::move(message);
}

void CompletionToken::record(State state, std::string reason)
{
    if (state_ != State::Pending) {
        return;
    }
    state_ = state;
    reason_ = std::move(reason);
    abandon_ = nullptr; // Ended: nothing left to abandon (and no captured state to keep).
}

void CompletionToken::deliver()
{
    if (state_ == State::Pending || delivered_) {
        return;
    }
    delivered_ = true;
    // Notifying may drop the last other references (a cancelled waiter releases its frames).
    const CompletionRef keepAlive = CompletionRef::share(this);
    std::vector<Waiter> waiters = std::move(waiters_);
    waiters_.clear();
    for (const Waiter& waiter : waiters) {
        waiter.scheduler->onTokenResolved(waiter.coroutine, *this);
    }
}

void CompletionToken::addWaiter(ScriptScheduler& scheduler, CoroutineHandle coroutine)
{
    waiters_.push_back({&scheduler, coroutine});
}

void CompletionToken::removeWaiter(const ScriptScheduler& scheduler, CoroutineHandle coroutine)
{
    std::erase_if(waiters_, [&](const Waiter& waiter) { return waiter.scheduler == &scheduler && waiter.coroutine == coroutine; });
}

void CompletionToken::abandon()
{
    if (state_ != State::Pending || !abandon_) {
        return;
    }
    std::function<void()> handler = std::move(abandon_);
    abandon_ = nullptr;
    handler();
}

} // namespace schuimm::script

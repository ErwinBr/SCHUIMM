#pragma once

#include "Core/Common/Error.h"
#include "Script/Runtime/Program.h"
#include "Script/Runtime/RuntimeTypes.h"
#include "Script/Runtime/ScriptState.h"
#include "Script/Runtime/Value.h"

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace schuimm::script {

namespace snapshot {
class ScriptCapture;
class ScriptRestore;
} // namespace snapshot

inline constexpr std::uint32_t noReturnRegister = 0xFFFFFFFFu;

// One activation of a script function. Registers of all frames live in one stack owned by the
// coroutine; a frame addresses its registers by base index (never by pointer, because the
// stack grows), so a suspended coroutine holds everything it needs to resume.
struct CallFrame {
    std::uint32_t function = 0;
    std::uint32_t ip = 0;   // Next instruction.
    std::uint32_t base = 0; // First register of this frame in the register stack.
    std::uint32_t returnRegister = noReturnRegister; // Absolute index in the caller's frame.
};

struct CoroutineLimits {
    std::uint32_t maxCallDepth = 200;          // Nested script calls (recursion depth).
    std::uint32_t maxRegisters = 1u << 20;     // Total register stack (16 MiB of values).
    std::uint32_t maxStringLength = 16u << 20; // Bytes per string created at run time.
};

// Execution state of one script coroutine: the program it runs (shared ownership keeps the
// bytecode, constants and natives alive), its register stack and call frames, and the state its
// code reads and writes besides its registers: the global variables (GlobalState) and, for a
// coroutine running a behaviour's code, that behaviour instance. Both are shared (other
// coroutines of the session or the instance see the same variables) and kept alive by the
// coroutine. Executed by runCoroutine(); scheduled by ScriptScheduler. Destroying it releases all
// values.
class Coroutine {
public:
    // Prepares a call of `function` with `arguments` (checked against its parameter types).
    // Errors: NotFound (no such function), InvalidArgument (argument count or types).
    [[nodiscard]] static Result<std::unique_ptr<Coroutine>> create(std::shared_ptr<const Program> program,
                                                                   std::string_view function, std::vector<Value> arguments,
                                                                   CoroutineLimits limits = {});

    // Prepares a call of object handler `object.event` for the object `self`, with a fresh
    // GlobalState and BehaviourInstance of its own (tests and tools; a game dispatches through
    // its instances). Errors: NotFound (no such handler), InvalidArgument (argument count or
    // types).
    [[nodiscard]] static Result<std::unique_ptr<Coroutine>> createHandler(std::shared_ptr<const Program> program,
                                                                          std::string_view object, std::string_view event,
                                                                          ObjectRef self, std::vector<Value> arguments,
                                                                          CoroutineLimits limits = {});

    // Prepares a call of handler function `function` (an index) of `instance`'s behaviour,
    // running for that instance: self (LoadSelf), its instance variables and its session's
    // globals. The handler's self is part of this context, not a parameter: it lives exactly as
    // long as the coroutine, also while it is suspended, and the handler's own calls of its
    // behaviour's functions run for the same instance.
    [[nodiscard]] static Result<std::unique_ptr<Coroutine>> createHandler(std::shared_ptr<BehaviourInstance> instance,
                                                                          std::uint32_t function,
                                                                          std::vector<Value> arguments,
                                                                          CoroutineLimits limits = {});

    // Prepares a call of function `index` of the program: the target of the Spawn instruction.
    // A behaviour's function needs its instance bound afterwards (bindState), as spawn does.
    [[nodiscard]] static Result<std::unique_ptr<Coroutine>> createCall(std::shared_ptr<const Program> program,
                                                                       std::uint32_t index, std::vector<Value> arguments,
                                                                       CoroutineLimits limits = {});

    [[nodiscard]] const Program& program() const noexcept { return *program_; }
    [[nodiscard]] const std::shared_ptr<const Program>& sharedProgram() const noexcept { return program_; }
    // The entry function's name; "object.event" for handlers.
    [[nodiscard]] const std::string& entryFunction() const noexcept { return entry_; }
    [[nodiscard]] const CoroutineLimits& limits() const noexcept { return limits_; }

    // A new coroutine has its own, fresh GlobalState (one program run); a game session binds its
    // shared state instead (ScriptScheduler::start, dispatch, spawn). `globals` must belong to the
    // same program; `instance` is the behaviour instance a handler runs for (null for a global
    // function), with the same globals.
    void bindState(std::shared_ptr<GlobalState> globals, std::shared_ptr<BehaviourInstance> instance = {});
    [[nodiscard]] const std::shared_ptr<GlobalState>& globals() const noexcept { return globals_; }
    [[nodiscard]] const std::shared_ptr<BehaviourInstance>& instance() const noexcept { return instance_; }

    [[nodiscard]] bool hasFrames() const noexcept { return !frames_.empty(); }
    [[nodiscard]] std::size_t callDepth() const noexcept { return frames_.size(); }
    // The return value of the entry function once it has finished.
    [[nodiscard]] const Value& result() const noexcept { return result_; }

    // Releases frames and registers (after completion, failure or cancellation).
    void releaseFrames() noexcept;

    // Builds an error located at the innermost frame's instruction `ip` (callers at their call).
    [[nodiscard]] ScriptError makeError(ScriptErrorKind kind, std::string message, std::uint32_t innermostIp) const;
    [[nodiscard]] ScriptError awaitError(const ScriptError& cause) const;

private:
    friend struct Interpreter;
    friend class ScriptScheduler;
    friend class snapshot::ScriptCapture;
    friend class snapshot::ScriptRestore;

    Suspension suspension_ = Suspension::Allowed;
    Coroutine() = default;

    [[nodiscard]] static Result<std::unique_ptr<Coroutine>> createAt(std::shared_ptr<const Program> program,
                                                                     std::uint32_t index, std::vector<Value> arguments,
                                                                     CoroutineLimits limits);

    std::shared_ptr<const Program> program_;
    std::shared_ptr<GlobalState> globals_;
    std::shared_ptr<BehaviourInstance> instance_;
    std::string entry_;
    CoroutineLimits limits_;
    std::vector<Value> registers_;
    std::vector<CallFrame> frames_;
    Value result_;
};

} // namespace schuimm::script

#pragma once

// Snapshots of the script runtime (Snapshots.md, "Script state"): the values, arrays, images,
// completion tokens, global variables, behaviour instances and suspended coroutines of one game
// session, as plain records without pointers or runtime handles.
//
//   * ScriptCapture records them at a boundary between updates. The host (the adventure layer)
//     captures its own references to script objects through the same context (an operation a
//     walk resolves, an image an object shows, the behaviour instance of an actor), so shared
//     objects stay one record: two values of one array, one image shown twice, one token held by
//     a coroutine and by the walk it waits for.
//   * validateScriptSnapshot checks a snapshot against the program without touching anything.
//   * ScriptRestore rebuilds the objects (prepare) and then inserts the coroutines into an empty
//     scheduler (commit), without running script code: suspended calls continue where they were,
//     they do not start again.
//
// Engine references (actors, objects, items, interfaces, sounds, rooms), pause keys and
// execution owners belong to the host: it maps them through CaptureMapper and RestoreMapper.
// Generic: nothing here knows rooms or actors.

#include "Core/Common/Error.h"
#include "Script/Bytecode/ScriptType.h"
#include "Script/Runtime/Completion.h"
#include "Script/Runtime/RuntimeTypes.h"
#include "Script/Runtime/ScriptScheduler.h"
#include "Script/Runtime/ScriptState.h"
#include "Script/Runtime/Snapshot.h"
#include "Script/Runtime/Value.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace schuimm {
class Image;
}

namespace schuimm::script::snapshot {

// --- records -------------------------------------------------------------------------------------

// One script value. `type` is the value's own type (never Any or Entity); the payload field
// that type uses is set, the others keep their defaults:
//   bool, int, float: boolValue, intValue, x;   vec2: x, y;   string: text;
//   enum: enumIndex (in the program's enum table) and ordinal;
//   actor, object, item, interface, sound, room: a reference of that domain (host-mapped);
//   coroutine, operation (token), array, image: a reference of that domain (null where the type
//   has a null value; arrays are never null).
struct ValueRecord {
    ScriptType type = ScriptType::None;
    bool boolValue = false;
    std::int64_t intValue = 0;
    double x = 0.0;
    double y = 0.0;
    std::string text;
    std::uint16_t enumIndex = 0;
    std::uint32_t ordinal = 0;
    Reference reference;
};

[[nodiscard]] inline ValueRecord boolRecord(bool value)
{
    ValueRecord record;
    record.type = ScriptType::Bool;
    record.boolValue = value;
    return record;
}

// Mutable array storage, shared by every value that refers to it.
struct ArrayRecord {
    TypeRef element;
    std::vector<ValueRecord> values;
};

// Immutable pixels: RGBA8, straight alpha, rows top to bottom, tightly packed. Each distinct
// image is one record, however many values and objects show it; equal pixels in two images are
// two records (identity is what script equality compares).
struct ImageRecord {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels;
};

// A completion token: its outcome and whether that was delivered to the waiters yet. A token
// recorded but not delivered at the boundary is delivered once after restoration, by whoever
// would have delivered it. Abandon handlers are not recorded: the producer of the operation
// attaches its own again when it restores the operation.
struct TokenRecord {
    CompletionToken::State state = CompletionToken::State::Pending;
    bool delivered = false;
    bool awaitable = true;
    std::string notAwaitableMessage;
    ValueRecord result = boolRecord(true);
    std::optional<ScriptError> error; // Failed only.
    std::string cancelReason;         // Cancelled only.
};

// A behaviour instance: the behaviour (index into the program's behaviours), the entity it runs
// for and its instance variables.
struct BehaviourRecord {
    std::uint32_t behaviour = 0;
    ValueRecord self;
    std::vector<ValueRecord> variables;
    bool expired = false;
};

// Where a coroutine resumes: its first instruction (it has not run yet), after the native call
// it suspended in (wait, yield, an awaited operation), or wherever the instruction budget
// preempted it (BudgetPolicy::Preempt only).
enum class ResumeKind : std::uint8_t { NotStarted, AfterNative, Preempted };
[[nodiscard]] const char* toString(ResumeKind kind) noexcept;

// A coroutine's pause context: a reserved global key or a host key, and the explicit override.
struct PauseRecord {
    enum class Key : std::uint8_t { Global, GlobalUnpauseable, Host };
    Key key = Key::Global;
    Reference hostKey = Reference::null(Domain::PauseKey); // Key::Host only.
    std::optional<bool> override;
};

struct FrameRecord {
    std::uint32_t function = 0;
    std::uint32_t ip = 0; // Next instruction.
    std::uint32_t base = 0;
    std::uint32_t returnRegister = 0xFFFFFFFFu;
};

// A coroutine that has not ended. Coroutines are recorded in scheduler order (their start
// order), which is the order they run in.
struct CoroutineRecord {
    bool suspendable = true;  // Suspension::Allowed.
    Reference behaviour = Reference::null(Domain::Behaviour); // The instance it runs for.
    std::vector<FrameRecord> frames;     // Outermost first.
    std::vector<ValueRecord> registers;  // The register stack of all frames.
    ResumeKind resume = ResumeKind::NotStarted;
    CoroutineState state = CoroutineState::Ready; // Ready or Waiting.
    bool timedWait = false;
    std::int64_t waitRemaining = 0; // Nanoseconds of unfrozen time (timedWait).
    PauseRecord pause;
    Reference owner = Reference::null(Domain::Owner);
    Reference awaiting = Reference::null(Domain::Token);   // The operation it waits for.
    std::uint32_t awaitResultRegister = 0xFFFFFFFFu;       // Where the awaited result goes.
    std::uint32_t awaitImport = 0;                          // The native awaiting it.
    bool abandonCancels = false;
    Reference completion = Reference::null(Domain::Token); // Resolved when it ends (invocations).
    bool budgetWarned = false;
};

struct ScriptSnapshot {
    std::vector<ValueRecord> globals;
    std::vector<ArrayRecord> arrays;
    std::vector<ImageRecord> images;
    std::vector<TokenRecord> tokens;
    std::vector<BehaviourRecord> behaviours;
    std::vector<CoroutineRecord> coroutines;
    std::uint32_t staleCoroutines = 0; // Distinct handles of coroutines that had ended.
    std::int64_t timeNanoseconds = 0;  // The scheduler's clock.
};

// --- host mapping ----------------------------------------------------------------------------------

// The host's side of capture: a snapshot reference for a non-null engine reference of `kind`
// (Actor, Object, Item, Interface, Sound or Room), for a host pause key (not a reserved one)
// and for an execution owner (never noExecutionOwner).
class CaptureMapper {
public:
    virtual ~CaptureMapper() = default;
    [[nodiscard]] virtual Result<Reference> captureReference(ScriptType kind, ObjectRef reference) = 0;
    [[nodiscard]] virtual Result<Reference> capturePauseKey(PauseKey key) = 0;
    [[nodiscard]] virtual Result<Reference> captureOwner(ExecutionOwner owner) = 0;
};

// The host's side of restoration: the restored handle of a non-null reference.
class RestoreMapper {
public:
    virtual ~RestoreMapper() = default;
    [[nodiscard]] virtual Result<ObjectRef> restoreReference(ScriptType kind, const Reference& reference) = 0;
    [[nodiscard]] virtual Result<PauseKey> restorePauseKey(const Reference& reference) = 0;
    [[nodiscard]] virtual Result<ExecutionOwner> restoreOwner(const Reference& reference) = 0;
};

// The snapshot domain of an engine reference type (Actor, Object, Item, Interface, Sound, Room).
[[nodiscard]] std::optional<Domain> referenceDomain(ScriptType type) noexcept;

// --- capture ---------------------------------------------------------------------------------------

// Captures the script state of one session: `globals` and the coroutines of `scheduler`, which
// must all run with those globals. Construct it at a boundary (not during an update or a
// synchronous invocation, with no after-update callbacks queued); it fails then with an
// Ineligible diagnostic from status(). The host adds its own references, then finish() returns
// the snapshot. One-shot.
class ScriptCapture {
public:
    ScriptCapture(const ScriptScheduler& scheduler, std::shared_ptr<const GlobalState> globals, CaptureMapper& mapper);

    // Ineligible when the scheduler is not at a boundary.
    [[nodiscard]] const Status& status() const noexcept { return status_; }

    [[nodiscard]] Result<ValueRecord> value(const Value& value);
    [[nodiscard]] Result<Reference> token(const CompletionToken* token);          // Null: a null reference.
    [[nodiscard]] Result<Reference> image(const std::shared_ptr<const Image>& image); // Null: a null reference.
    [[nodiscard]] Result<Reference> behaviour(const std::shared_ptr<BehaviourInstance>& instance);
    [[nodiscard]] Reference coroutine(CoroutineHandle handle);
    // The id `token` was given by this capture, if anything reached it (it does not add it).
    [[nodiscard]] std::optional<SnapshotId> capturedToken(const CompletionToken* token) const;

    // Records the coroutines, the globals and every object reached from them.
    [[nodiscard]] Result<ScriptSnapshot> finish();

private:
    Status drain();
    Result<CoroutineRecord> captureCoroutine(std::size_t slot);

    const ScriptScheduler& scheduler_;
    std::shared_ptr<const GlobalState> globals_;
    CaptureMapper& mapper_;
    Status status_;
    ScriptSnapshot snapshot_;
    std::unordered_map<const void*, SnapshotId> arrays_, images_, tokens_, behaviours_;
    std::unordered_map<std::uint64_t, SnapshotId> liveCoroutines_, staleCoroutines_;
    std::vector<const ArrayObject*> pendingArrays_;
    std::vector<std::shared_ptr<const Image>> pendingImages_;
    std::vector<const CompletionToken*> pendingTokens_;
    std::vector<std::shared_ptr<BehaviourInstance>> pendingBehaviours_;
    std::vector<std::size_t> liveSlots_; // Scheduler slots of the live coroutines, in order.
    bool finished_ = false;
};

// --- validation ------------------------------------------------------------------------------------

// Checks `snapshot` against `program` and `settings` without changing anything: record counts
// and limits, every value against its declared type, references (script domains against the
// snapshot's own records, host domains against `hostShape`), global and instance variable
// layouts, behaviour self types, token outcomes, and every coroutine's frames, registers,
// continuation and wait state (Snapshots.md, "Validation").
[[nodiscard]] Status validateScriptSnapshot(const ScriptSnapshot& snapshot, const Program& program,
                                            const ReferenceShape& hostShape, const SchedulerSettings& settings);
// A value the host keeps outside the script state (an operation's target or arguments), checked
// like the snapshot's own values: its references against the snapshot and `hostShape`, and its
// type when `declared` is given. Changes nothing.
[[nodiscard]] Status validateHostValue(const ScriptSnapshot& snapshot, const Program& program, const ReferenceShape& hostShape,
                                       const SchedulerSettings& settings, const ValueRecord& value,
                                       std::optional<TypeRef> declared, const std::string& record, const std::string& field);

// --- restoration -----------------------------------------------------------------------------------

// Rebuilds a validated snapshot for `globals` (a fresh GlobalState of the same program):
//   1. bindBehaviour: the host binds the instances it created for its entities;
//   2. prepare(scheduler): creates arrays, images, tokens and unbound behaviour instances (kept
//      alive for the coroutines that run for them), sets globals and instance variables and
//      builds the coroutines. `scheduler` must have no coroutines; it is not changed yet, but
//      the handles the coroutines will get are fixed now, so values referring to them resolve;
//   3. the host restores its own state through value(), token(), image(), behaviour() and
//      coroutine();
//   4. commit(scheduler): inserts the coroutines in snapshot order, subscribes the waiting ones
//      to their tokens and links invocation completions. Nothing runs.
class ScriptRestore {
public:
    ScriptRestore(const ScriptSnapshot& snapshot, std::shared_ptr<GlobalState> globals, RestoreMapper& mapper);

    [[nodiscard]] Status bindBehaviour(SnapshotId id, std::shared_ptr<BehaviourInstance> instance);
    [[nodiscard]] Status prepare(const ScriptScheduler& scheduler);

    [[nodiscard]] Result<Value> value(const ValueRecord& record);
    [[nodiscard]] Result<CompletionRef> token(const Reference& reference);
    [[nodiscard]] Result<std::shared_ptr<const Image>> image(const Reference& reference);
    [[nodiscard]] Result<std::shared_ptr<BehaviourInstance>> behaviour(const Reference& reference);
    [[nodiscard]] Result<CoroutineHandle> coroutine(const Reference& reference);

    [[nodiscard]] Status commit(ScriptScheduler& scheduler);

private:
    Status fillToken(std::size_t index);

    const ScriptSnapshot& snapshot_;
    std::shared_ptr<GlobalState> globals_;
    RestoreMapper& mapper_;
    std::vector<std::shared_ptr<const Image>> images_;
    std::vector<CompletionRef> tokens_;
    std::vector<Value> arrays_;
    std::vector<std::shared_ptr<BehaviourInstance>> behaviours_;
    std::vector<CoroutineHandle> handles_;
    std::vector<ScriptScheduler::RestoredCoroutine> coroutines_;
    bool prepared_ = false;
    bool committed_ = false;
};

// The handle of the k-th stale coroutine: outside every slot index, so it never resolves.
[[nodiscard]] constexpr CoroutineHandle staleCoroutineHandle(std::uint32_t staleId) noexcept
{
    return CoroutineHandle{0x8000'0000u + staleId, 1};
}

} // namespace schuimm::script::snapshot

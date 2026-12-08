# Script runtime: VM, natives, coroutines

`schuimm_script_runtime` (`Source/Script/Runtime`) executes validated bytecode. It depends on
`schuimm_core` and `schuimm_script_bytecode` only — not on the compiler, and on no platform,
graphics or audio API.

```text
bytes ──Program::load──► Program (validated, linked, immutable, shared)
                            │
ScriptScheduler::start ─► Coroutine (registers + call frames) ──runCoroutine──► VM loop
         ▲                                                          │
         └──────── update(dt) once per frame ◄── Application ◄──────┘ natives (print, wait, ...)
```

## Programs

`Program::load(bytes, natives, name)` reads and validates the file ([Bytecode.md](Bytecode.md))
and links it: every native the script calls is looked up in the `NativeRegistry` by name, and its
signature must match the script's `extern func` declaration exactly. Errors:

```text
NotFound: Script 'Scripts/demo.sch' calls native function play_chime() -> None, which the engine does not provide
InvalidData: Script 'x.sch' declares native function say(string) -> int, but the engine provides say(string) -> None
```

A `Program` holds the module, its constants as runtime values and the resolved natives. It is
immutable and shared (`std::shared_ptr<const Program>`) by every coroutine running it, so the
bytecode lives exactly as long as it is needed.

## Script state: global and instance variables

A `Program` is immutable; the variables its code writes live outside it, in two objects
(`Runtime/ScriptState.h`):

* `GlobalState::create(program)`: the global variables of one **game session**, at their
  initial values. Every coroutine of the session reads and writes the same ones.
* `BehaviourInstance::create(globals, behaviour, self)`: the instance variables of one entity's
  behaviour (an object of a room instance), at their initial values, and its `self`. The engine
  creates one per entity and dispatches its events through it, so the variables persist between
  events and two entities never share them. `expire()` marks an instance whose entity is gone:
  dispatching to it fails with `InvalidState`.

A coroutine holds its session's `GlobalState` and, when it runs a handler, the
`BehaviourInstance` (shared ownership): `LoadGlobal`/`StoreGlobal` and
`LoadInstance`/`StoreInstance` reach them by index, without names, and the storage can never be
freed while a frame uses it. This keeps *script storage* alive, never the engine's entity. The
state is set when a coroutine is created:

| Created by | Globals | Instance |
|---|---|---|
| `start(globals, function)` | the session's | none |
| `start(program, function)` | a fresh `GlobalState` (a run of its own, e.g. `schuimm-run`) | none |
| `dispatch(instance, event)` | the instance's session | the instance |
| `dispatch(program, object, event, self)` | fresh ones for this call | a fresh one |
| `Spawn` | the spawner's | the spawner's, for a function of the same behaviour |

`start(globals, …)` and `dispatch(instance, …)` take an optional completion token that records
how the coroutine ended. Use it to learn the outcome later: `ScriptHost::update` releases ended
coroutines' records (`releaseFinished()`) right after the scheduler update, so `state(handle)`
may already be gone. The adventure runtime watches `start_game()` this way.

An ended coroutine releases both with its frames. Reading a variable without the matching state
(only possible with hand-made coroutines) is an `InvalidBytecode` runtime error.

## Values, strings and arrays

`Value` is a 24-byte tagged union:
- None, bool, int (`int64_t`), float (`double`), string, array;
- `vec2`: two doubles (`Value::fromVec2`, `vec2X()`, `vec2Y()`), a plain value;
- enum: the enum's index in the module's enum table and the member ordinal
  (`Value::fromEnum`, `enumIndex()`, `enumOrdinal()`);
- references: `actor`, `object`, `item` and `layer` (`Value::fromActor`, `Value::fromObject`,
  `Value::fromItem` and `Value::fromLayer`; displayed `layer#N`), each holding an
  `ObjectRef { std::uint64_t id; }`. That is an opaque handle chosen by the engine (see
  [Object handlers](#behaviour-handlers-and-dispatch)); it owns nothing, and id 0 is the null
  reference. A register declared `entity` holds any of these kinds. An `interface` register holds a separate scene handle.
- `image`: a pointer to an `ImageObject`, or null (`Value::fromImage`, `Value::nullImage`,
  `asImage()`).

`Value::matches(TypeRef)` decides whether a value fits a declared type: `any` takes everything
but None, `entity` takes actor, object, item and layer references, and an enum value must belong to the
declared enum. An array must have the exact declared element type.

Strings are `StringObject`s: immutable, with an intrusive, **non-atomic** reference count; a
string `Value` holds one reference, so registers contain a pointer, not a `std::string`.
Ownership rules:

* the VM creates strings for concatenation and `str()`; `Program` owns its constant strings;
* copying a `Value` adds a reference, destroying it releases one; the last release frees it;
* strings reference nothing, so there are no cycles and no garbage collector is needed;
* all script execution is on the game thread; string values must not cross threads.

Arrays are `ArrayObject`s with a fixed `TypeRef` for the element type and a vector of
`Value`s. They use the same game-thread ownership model as strings. Copying a `Value` shares
the array by reference, including across call frames and coroutine suspension. The script's
`copy()` operation and direct iteration create independent, shallow copies. Program
initializers likewise create fresh mutable storage for each global state or behaviour instance.
Arrays hold scalar values and cannot form ownership cycles.

Images are `ImageObject`s: an intrusive, non-atomic reference count around a
`std::shared_ptr<const Image>` (Core's straight-alpha RGBA8, rows top to bottom). The pixels never
change. Engine systems that keep showing an image hold the same `shared_ptr`, so one image is one
object wherever it is used, and image equality is the identity of that `Image`. Images
reference nothing, so they cannot form cycles; `ImageObject::liveCount()` serves leak checks.

## Virtual machine

`runCoroutine(coroutine, budget, context, trace)` (`Interpreter.h`) is a register VM with a
plain `switch` dispatch (no computed goto or platform-specific tricks).

* **Call frames** (`CallFrame`): function, instruction pointer, base index of the frame's
  registers, and the absolute register receiving the result. All frames' registers live in one
  per-coroutine `std::vector<Value>`; frames address them by index, never by pointer, because the
  vector grows on calls.
* **Calls** push a frame inside the same loop — no C++ recursion — so any script frame can
  suspend, and the instruction budget covers nested calls. Arguments are copied from the
  caller's argument window into the callee's first registers. `Return` copies the value to the
  caller and shrinks the register stack (releasing the frame's values).
* **Limits** (`CoroutineLimits`): call depth (200), register stack (2²⁰ values), string length
  (16 MiB). Exceeding one is a runtime error.
* **Safety:** the validator checks every instruction against the function's register types
  ([Bytecode.md](Bytecode.md#typed-registers)). The VM also checks the tags of the operands
  (`AddInt` needs two ints); a mismatch is an `InvalidBytecode` error. That is impossible for
  compiler output, but it catches a read of an uninitialised register, which holds None and is
  accepted by no typed instruction.
* **Vectors** follow float arithmetic per component; `DivVec2` by zero is the "Division by zero"
  error, like float division.
* **Arithmetic** uses `Script/Bytecode/Semantics.h`, shared with the optimizer:
  checked int operations, floored division/modulo, IEEE float, the conversions and the text of
  values ([Language.md §4.2, §6.3](Language.md#42-arithmetic)). Float text uses streams with the
  classic locale (no `std::to_chars`, which needs macOS 13.3).

### Runtime errors

`ScriptError` has a kind (`Runtime`, `Native`, `ExecutionLimit`, `InvalidBytecode`), the
message, the program name (the source file), function, line and column of the failing
instruction (from the bytecode's debug section), and the call stack:

```text
Scripts/demo.sch:4:8: Runtime error in 'inner': Division by zero
    called from 'outer' (line 2)
    called from 'main' (line 6)
```

The script of the error is the source file of the failing function (its entry in the program's
Sources table). A caller in another file is shown with its file:
`called from 'use' (Rooms/Kitchen.sch:12)`.

The `ScriptHost` logs it through the engine `Logger` (category `Script`, level error).

### Tracing

A `TraceCallback` passed to `runCoroutine` (or `ScriptScheduler::setTraceCallback`) is called
before each instruction; `formatTrace` renders function, instruction index, source line, the
disassembled instruction and its input registers:

```text
main:11 (line 7)  LtInt r7, r5, r6  r5=1  r6=3
```

Tracing is off unless a callback is set; `schuimm-run --trace` enables it.

## Native functions

The VM knows how to call an engine function, not what it does.

### Native interfaces

Engine APIs are declared once, as a `NativeInterface` (`Script/Bytecode/NativeInterface.h`):
- a name, which also qualifies its enums (`adventure.Direction`);
- its enums (`EnumDeclaration`: a name and members);
- its functions (`NativeDeclaration`):
  - a name;
  - typed parameters and result (`NativeType`, which names an enum of the interface for enum
    types and arrays of enums);
  - a variadic flag for functions accepting typed arguments after their declared parameters;
  - an execution category: `Immediate`, `Suspending` or `Background`;
  - whether it is pure (no side effects; the optimizer may drop unused calls);
  - documentation.

An interface holds no implementations and needs no engine subsystem. The compiler reads it to
resolve calls (`CompileOptions::interfaces`, `schuimmc --interface NAME`), and the runtime binds
implementations to it. Both work from the same declaration, so they cannot disagree:

```cpp
std::unordered_map<std::string, NativeImplementation> implementations;
implementations["describe_mood"] = [](NativeContext&, std::span<const Value> arguments) { ... };
// ... one per declared function name
REQUIRE(registry.bind(myInterface(), std::move(implementations)));
```

`NativeRegistry::bind` fails, and registers nothing, if:
- the interface is malformed (`checkInterface`);
- a declaration has no implementation, or an implementation matches no declaration;
- a function with the same name, parameter types and arity mode is already registered;
- an enum of that qualified name is registered with different members.

`bind` uses the same callback for all declarations sharing a name. The callback can
inspect the argument count and value types. `NativeRegistry::add` can register separate
callbacks by signature. A variadic callback receives its fixed and trailing arguments in one
span. The VM validates every argument against the resolved import signature.

Enum values cross the boundary as ordinals:
- an enum argument arrives as a `Value` whose `enumOrdinal()` is the member;
- a native returns `Value::fromEnum(0, ordinal)`. The VM sets the calling module's enum index and
  fails the call ("invalid enum ordinal") if the ordinal is out of range.

**The core interface** (`coreInterface()`, bound by `registerStandardNatives`) is what every
script sees: `print(any)`, `wait(float)`, `yield()`, `cancel(coroutine)`, the vector functions
`length`, `distance`, `normalize` and `lerp`, the image sizes `get_image_width`,
`get_image_height` and `get_image_size` ([Language.md §6.2](Language.md#62-built-in-functions)),
and the hidden `await_operation(operation)`. Hidden declarations cannot be called by name; the
compiler turns `wait(op)` with an `operation` argument into a call of it.

### Single natives

A native that no interface declares is registered on its own, with a name, parameter types,
return type, implementation and documentation. Scripts declare it with `extern func`:

```cpp
host.natives().add({"play_sound", {ScriptType::String, ScriptType::Float}, ScriptType::None,
    [&audio](NativeContext& context, std::span<const Value> arguments) {
        audio.play(arguments[0].asString(), arguments[1].asFloat());
        return NativeResult::returnValue();
    },
    "Plays a sound effect."});
```

```python
extern func play_sound(name: string, volume: float)   # in the script
```

* Arguments arrive already checked against the declared types; the return value is checked
  against the declared return type (a mismatch is a `Native` error).
* `ScriptType::Any` accepts every value but None (used by `print`).
* `ScriptType::Actor`, `ScriptType::Object`, `ScriptType::Item` and `ScriptType::Layer`
  parameters and results carry `ObjectRef` handles (`arguments[0].asReference()`,
  `Value::fromActor(ref)`, `Value::fromObject(ref)`, `Value::fromLayer(ref)`). An `Entity`
  parameter accepts any of them; `value.type()` tells which. This is how scripts reach entity state:
  the engine resolves the handle to its own entity. A native declared to return `entity`
  can return any of these reference types, including a null reference. `any` is valid only
  as a native parameter.
* An implementation returns `NativeResult::returnValue(v)`, `waitFor(nanoseconds)`,
  `yieldNow()`, `await(token, abandonCancels)` or `error(message)`. `waitFor`, `yieldNow` and
  `await` suspend the coroutine. This is how `wait` and `yield` are implemented, and how natives
  wait for gameplay operations ([Completion tokens](#completion-tokens)). A suspended call
  resumes at the next instruction; the native is never called again for it.
* `NativeContext::scheduler` is the scheduler running the coroutine (null when a test runs the
  VM directly). The core `cancel()` uses it.
* Every native declares an **execution category** (`NativeCategory`), part of its contract;
  scripts call all three alike:
  - `Immediate`: performs an action and returns (`set_position`);
  - `Suspending`: suspends the caller until the action it started completes (`walk_to`, `wait`);
  - `Background`: starts an operation and returns at once, possibly with an `operation`
    reference (`play_animation`).
* **Suspending native results.** `waitFor` and `yieldNow` require a None return type.
  `await` supports any return type: the result is the token's payload
  (`recordCompleted(Value)`; `true` by default), so a native can return a value that only
  exists later, such as an image. On successful completion the interpreter
  (token already completed) or the scheduler (when the waiter continues) checks the payload
  against the native's declared result type and writes it to the destination register; a
  mismatch fails the waiter with a Native error ("the operation completed with int instead of
  image"). The interpreter knows no particular type here. Natives returning None ignore the
  payload. A failed token
  propagates the original script error and appends the waiting caller's stack.
* An exception thrown by an implementation is caught at the call and fails the calling coroutine
  with a `Native` error ("threw an exception: …"); other coroutines are unaffected.
* `NativeContext` tells the implementation which coroutine and program call it and the current
  scheduler time.
* Natives must not call back into the VM. They typically capture engine objects by reference;
  those must outlive every program using the native (destroy or `stopAll()` the host first).

### Linking

`Program::link` selects a registered overload by name, arity mode, result type and declared
parameter types, comparing enum types by qualified name. For variadic imports it checks the
registered fixed prefix and uses the import's full call signature at execution. It also checks every engine enum of
the module against the registry: same qualified name, same members in the same order.
- Each external symbol (`LoadExternal`) is bound to the resolver of its type, registered with
  `NativeRegistry::bindExternals(type, resolver)`. The resolver's `slot(name)` runs once per
  symbol at link time and returns a slot of the host's choosing; `load(slot)` runs at every
  read and returns the current value. The adventure layer keeps one table per type and
  refreshes it when the active room or the persistent entities change
  (`Source/Adventure/AuthoredIdentifiers.cpp`).
- A missing function, enum or external resolver fails with `NotFound`, and so does a symbol the
  resolver does not know.
- A different signature, or an enum with other members, fails with `InvalidData` ("recompile the
  script from its source").
- `NativeRegistry::describeApi()` gives a canonical text of the registered API: one sorted line
  per function signature and category, per enum with its members and per external resolver
  type. Session snapshots hash it, so a snapshot only restores into an engine with the same
  native API ([Snapshots.md](../Architecture/Snapshots.md)). `Script/Runtime/Snapshot.h` holds
  the generic snapshot identities (null, live and stale references per domain) the script
  runtime and the adventure layer share.
- `Script/Runtime/ScriptSnapshot.h` captures the script state of a session (globals, behaviour
  instances, arrays, images, completion tokens and suspended coroutines with their frames and
  registers), validates it against the program and restores it into an empty scheduler
  without running script code (`ScriptScheduler::restoreCoroutines`). See "Script state" in
  [Snapshots.md](../Architecture/Snapshots.md).
- `Script/Runtime/ScriptSnapshotCodec.h` encodes that script state to bytes and back, for save
  files. The save natives (`save_game()`, `load_game()`, `get_saves()` and the rest: signatures,
  overloads, suspension, results, errors and examples) are adventure natives, documented in
  [SaveFiles.md](../Architecture/SaveFiles.md), "Saving and loading during play". The runtime
  itself knows nothing of saves: a save's continuation is an ordinary completed, undelivered
  completion token, and save errors are kept per coroutine by the adventure layer.

## Behaviour handlers and dispatch

A behaviour declaration compiles to ordinary functions and an entry in the bytecode's
Behaviours table. The engine creates a `BehaviourInstance` for each room, actor, object, item or interface
that has a behaviour and dispatches its handlers by event name. [Behaviour declarations](Language.md#8-behaviours)

```cpp
// The instance's self is the engine's handle of the object.
auto result = host.dispatch(blenderInstance, "use_with", {Value::fromObject(ObjectRef{bananaId})}, roomOwner);
if (!result) {
    // InvalidArgument: no instance, or the arguments do not match the handler (logged);
    // InvalidState: the instance has expired (its entity is gone).
} else if (!result->handled) {
    // The behaviour has no such handler: a normal no-op (default behaviour is the caller's
    // business).
} else {
    // result->handle: a Ready coroutine; it runs in the next update like any other.
}
```

* `Program::findBehaviour(kind, source, name)` finds a behaviour of a program that holds several
  scripts: the object `door` of `Rooms/Kitchen.sch` is not the `door` of `Rooms/Garden.sch`; the
  `room:` of a room script and the `actor:` of an actor script are found by source alone.
  `findHandler(behaviour, event)` finds a handler of it. `findHandler(object, event)`,
  `hasHandler` and `hasObject` look an object's handler up by object name alone (in the first
  room script declaring that object). None of them runs anything. Event names are arbitrary
  strings; nothing in the compiler or VM knows `look_at` or `use`.
* `ScriptScheduler::dispatch` (and `ScriptHost::dispatch`, which adds logging) returns
  `Result<DispatchResult>`; `handled == false` for a missing handler, without creating a
  coroutine; otherwise the coroutine's handle. Its outcome is observed as for every coroutine:
  `state()`, `result()`, `error()` and the event callback. A runtime error inside the handler is
  a `Failed` coroutine with a normal `ScriptError`; handlers appear as `blender.use`,
  `room.ready` or `actor.talk_to` in errors, stacks and traces.
* `dispatch(program, object, event, self)` finds the object behaviour by name and runs the
  handler with fresh state of its own (tools, tests, scripts without variables).
* `Program::findFunction` (and so `start()`) only finds global functions: a handler cannot be
  started without its instance. Global functions stay startable by name (`start(globals,
  "enter")`), whichever file declares them.

**Context: the behaviour instance.** A handler runs *for* an instance: the coroutine holds the
`BehaviourInstance`, and `LoadSelf`, `LoadInstance` and `StoreInstance` read it. `self` is not a
parameter. This matters because handlers call each other: a call or spawn of a function of the
same behaviour runs for the same instance, through any depth of calls and across `wait()`, with
no propagation through call frames. The validator guarantees what makes one context per
coroutine enough: a behaviour's functions are only called or spawned by functions of the same
behaviour (and started by dispatch, which sets the instance), and global functions use neither
`self` nor instance variables. So every frame running a behaviour's code is in a coroutine
running for an instance of that behaviour, and a global function called from a handler cannot
reach the caller's private state. The VM checks the instance again at each access
(`InvalidBytecode` for a hand-made coroutine without one).

**Integration boundary.** The script side ends at the `ObjectRef`. The engine:

* owns the room objects and their state, and assigns the ids. **An id is never reused during the
  process lifetime**, so two instances of the same room script never share an id (or state), and
  a handle stays bound to the object it was issued for. Id 0 is the null handle and never refers
  to an object (dispatch rejects it). A monotonic 64-bit counter satisfies this, and so does
  `{index:32, generation:32}` packed into the id, if the engine wants to reuse slots;
* fails natives given a stale or unknown handle with an error (`NativeResult::error`), which is a
  runtime error of the calling coroutine — never acts on whatever object holds that slot now;
* provides natives taking `object` for whatever state scripts may read or change (for now
  `get_flag(o: object, name: string) -> bool` and similar, as in
  [Examples/kitchen.sch](Examples/kitchen.sch); the tests implement them with a map);
* decides which handler to dispatch for an interaction (no fallback or reverse dispatch here).

**Stale handles.** A handler can keep a handle while it is suspended — `self`, or an `object`
it got from a native. If the engine destroys that object meanwhile (the room is left, the item
is consumed) and later creates another one, the new object gets a new id, so the resumed handler
cannot reach it through the old handle: its next native call with the old handle fails with a
runtime error naming the handler and line. Equality of handles is equality of ids, which under
this contract is exactly object identity. Bytecode has no `object` constants, so scripts can only
hold handles the engine issued.

With variables in scripts, a game dispatches through a `BehaviourInstance` per object
(`ScriptHost::dispatch(instance, event, arguments, owner)`), so the object's instance
variables persist between its events. The by-name `dispatch(program, object, ...)` gives each
call fresh state and suits scripts without variables and tools.

Room resources and room instances, which own the objects and allocate their handles as this
contract requires, are described in [Rooms.md](../Architecture/Rooms.md): `RoomInstance::dispatch`
calls `ScriptHost::dispatch` with the object's handle. The adventure runtime (interaction,
natives over object state) and `self.property` syntax are later milestones.

Interface scenes and their objects own persistent behaviour state through the game session.
Their coroutines use the same session execution owner as items. Linked calls into room-owned
handlers keep the target's room ownership. [Coroutine ownership](../Architecture/Adventure.md#coroutine-ownership)

## Scheduler

`ScriptScheduler` runs coroutines cooperatively on the calling (game) thread. No OS threads.

### States

```text
            start()
               │
               ▼        update(): run until...
           ┌─Ready ──────────────► Running ──► finished ───► Finished
           │   ▲                    │    │
  yield()  │   │ wait elapsed       │    ├──► error / budget ─► Failed
  wait(0)  └───┤                    │    │
               └──── Waiting ◄──────┘    └──► (cancel) ─────► Cancelled
                 wait(d), await(token)
```

A coroutine waiting for a completion token stays Waiting until the token is resolved: completed
makes it Ready, cancelled makes it Cancelled.

`Running` is only observable from inside natives. `Finished`, `Failed` and `Cancelled` are
terminal; the coroutine's frames and values are released at once, but its state, error and
result stay queryable until `release()` / `releaseFinished()`. Handles are generation-checked,
so a stale handle never refers to a new coroutine.

**Reclamation policy.** An ended coroutine keeps a small record (state, error, result) until it is
released, and freed slots are reused.
- `ScriptHost::update` calls `releaseFinished()` after every scheduler update. That includes
  spawned coroutines whose handles a script discarded (`spawn blink()` in a loop). A host's
  storage is therefore bounded by the number of coroutines alive at once.
  `scheduler().slotCapacity()` reports it.
- A bare `ScriptScheduler` reclaims only what its owner releases, so its owner calls
  `releaseFinished()` regularly.

Scripts cannot inspect an ended coroutine (there is no joining), so nothing is lost.

### Update

`update(deltaSeconds)`:

1. Advances scheduler time: `time += delta`, with `delta = llround(deltaSeconds × timeScale × 10⁹)`
   nanoseconds. Time is an `int64_t` count of nanoseconds, so it does not drift through repeated
   floating-point additions. Negative or non-finite deltas count as 0.
2. Visits, in start order, every coroutine that has not ended:
   - a **frozen** coroutine (see [Pausing](#pausing)) is skipped: it runs nothing and its wait
     does not count down;
   - a timed wait keeps its **remaining** duration, `llround(seconds × 10⁹)` when it starts; each
     later update in which the coroutine is not frozen subtracts `delta`, and it runs once the
     remainder is ≤ 0. Without pausing this is the same as a deadline of `time + duration`;
   - a Ready coroutine runs until it waits, yields, finishes, fails or exhausts its instruction
     budget.

   Each coroutine runs at most once per update. A coroutine started during an update (e.g. from a
   callback) first runs in the next update. A coroutine never resumes in the update in which it
   suspended.
3. Never blocks: a coroutine awaiting a token is woken by its resolution, not polled.

Completion, failure, cancellation and budget warnings are reported to an event callback.

### Spawn

The `Spawn` instruction calls `ScriptScheduler::spawn(parent, program, function, arguments)`:
- it adds a Ready coroutine for the function with the arguments the caller evaluated;
- the new coroutine inherits the parent's execution owner;
- like every coroutine added during an update, it first runs in the next update, after the
  existing coroutines, in spawn order;
- the caller continues immediately, with the new handle in its destination register.

There is one VM path: spawning an engine function runs a compiler-generated wrapper,
`spawn:walk_to`, which calls the native ([Compiler.md](Compiler.md#semantic-analysis)).
`Program::findFunction` does not find these wrappers by name.

### Cancellation

`cancel(handle)` (and `cancelOwner`, `clear`, and the script's `cancel()`):
- A coroutine that is not running ends as Cancelled at once. Its frames and values are released,
  and its subscription to a completion token is removed. If it waited with
  `abandonCancels`, the token's abandon handler runs afterwards.
- The **running** coroutine is never torn down under the VM. Cancelling it sets a request,
  which the VM checks after every native call. The coroutine then ends as Cancelled at that call
  boundary, and none of its later instructions run. This is how a coroutine is stopped by a
  native it called itself.
- A stale or ended handle is ignored (`false`); handles are generation-checked.
- Cancelling a coroutine does not cancel the coroutines it spawned.

### Execution owners

An `ExecutionOwner` is an opaque id (`ScriptScheduler::createOwner`):
- `start` and `dispatch` take an owner, and spawned coroutines inherit it;
- `cancelOwner(owner)` cancels every coroutine of the owner that has not ended, including the
  running one, as a request;
- `activeCount(owner)` counts them.

A `RoomInstance` owns the coroutines it starts and cancels its owner when it is destroyed
([Rooms.md](../Architecture/Rooms.md)).

### Completion tokens

A `CompletionToken` (`Runtime/Completion.h`) represents **one** accepted engine operation, such
as a walk request or an animation playback. It is never "whatever the actor is doing now".
- **Resolution, in two steps** that an engine system may separate:
  - `recordCompleted(result)`, `recordFailed(error)` or `recordCancelled(reason)` fix the
    outcome the moment the operation ends. The first record wins. A completion's result is a
    `Value` (the awaiting native's result) and defaults to `true`; the token keeps it, and
    frees it with itself, whether or not a waiter ever receives it. Cancellation reasons include "stopped", "replaced" or "destroyed".
    `state()` reports the outcome at once, and a new wait sees it, but nobody is notified.
  - `deliver()` notifies the waiters, once, at a safe point; the adventure layer does it in
    `publish()`.

  `complete(result)`, `fail(error)` and `cancel(reason)` record and deliver the outcome.
- **Lifetime.** It is reference-counted (non-atomic; game thread only). It is held by the engine,
  by `operation` values in scripts and by waiting coroutines, and freed with its last reference.
  There is no history and no registry.
- **Retained outcome.** A waiter whose operation completed sees that completion even if the
  entity started another operation before the waiter resumed.
- **Waiting.** A native suspends its caller with `NativeResult::await(token, abandonCancels)`
  ([Native functions](#native-functions)). The scheduler subscribes the coroutine to the token.
  Delivering notifies each subscribed coroutine exactly once:
  - completed makes it Ready, and it runs from the scheduler loop. Delivering never runs script
    code, so a native or engine system may deliver at any time without recursion;
  - failed makes the coroutine eligible to report the propagated error on its scheduler turn;
  - cancelled cancels it.
- **Before the wait.** A new waiter sees the recorded outcome immediately, even if delivery
  to earlier waiters is pending.
- **Not awaitable.** `setNotAwaitable(message)` marks an operation that never ends by itself;
  waiting for it is a Native error with that message.
- **Abandoning.** `setAbandonHandler` lets the engine stop an operation whose waiter gave up
  (`walk_to` stops the walk when its coroutine is cancelled).
- **Outliving the scheduler.** A token may outlive the scheduler; the scheduler unsubscribes its
  waiters when it is destroyed.

The VM knows nothing about what a token stands for: movement and animation reach scripts only
through natives that create and resolve tokens.

**Exceptions.** Native exceptions never leave the VM (see above). The event and trace callbacks
are host code: an exception from them propagates out of `update()`, but a guard restores the
scheduler's internal state on the way out, and a coroutine interrupted in the middle of its run
is marked `Failed` ("Aborted by an exception thrown from a scheduler callback"), so the scheduler
stays usable.

### Pausing

A coroutine's **pause context** decides whether it may advance while the game is paused. It is
independent of its execution owner, which decides when it is destroyed.
- `PauseContext{key, override}` (`RuntimeTypes.h`). The key names what the host resolves
  pauseability through; the adventure layer uses entity handles
  ([Adventure.md](../Architecture/Adventure.md#game-pausing)). `pauseKeyGlobal` (0) is pauseable
  global execution and `pauseKeyGlobalUnpauseable` non-pauseable global execution. The optional
  override, set with `setPauseOverride(handle, pauseable)` (the script's
  `set_pauseable(coroutine, ...)`), takes precedence over the key.
- `start(globals, …)`, both `dispatch` overloads and `invokeNow` take a `PauseContext`
  (default: `pauseKeyGlobal`). An ordinary call keeps the caller's context; `spawn` copies the
  parent's whole context, override included. Changing the parent's override later does not
  change its children.
- `setPauseResolver(resolver)` connects the host: `isGamePaused()` and `isPauseable(key)` for
  non-reserved keys. Without a resolver nothing is ever frozen. An unknown key (a destroyed
  entity's) should resolve as pauseable.
- A coroutine is **frozen** while the game is paused and its context is pauseable. It keeps its
  frames, registers, owner, awaited token and place in the start order; no catch-up runs after
  the resume, and its remaining wait is what it was. A token resolved while it is frozen makes
  it Ready and the result waits in its record until it runs, even after the engine has dropped
  the token.
- **Time is accounted at the update boundary.** `update(dt)` first charges `dt` to every timed
  wait that is not frozen at its start, before any coroutine runs; a remaining wait never goes
  below zero. Then it runs the coroutines in start order, asking each, when its turn comes,
  whether it is frozen now. So a coroutine that pauses or resumes the game, or changes a
  pauseability, during an update decides who runs after it, but not how much time the others
  were charged: a resume charges nobody for the paused interval, and a pause keeps the
  unpaused time already counted. A wait that ran out while frozen continues in the first
  update in which it is not frozen.
- Cancellation, `cancelOwner` and `clear` work on frozen coroutines as on any other.
- `invokeNow` runs to completion whether or not the game is paused (a lifecycle handler is never
  left half done); its context is what its spawns inherit.
- Inspection: `pauseContext`, `isPauseable(handle)`, `isFrozen(handle)` and
  `remainingWait(handle)` (nanoseconds of a timed wait) report the state session snapshots
  capture ([Snapshots.md](../Architecture/Snapshots.md)).

### Time

Waits use **scaled game time**: the `Application` passes the same frame delta it gives
`ApplicationListener::onUpdate` — clamped to 0.25 s, and 0 for the first frame after a resume —
and nothing is updated while the application is suspended. `SchedulerSettings::timeScale`
scales it (slow motion). Game pausing is selective instead (see [Pausing](#pausing)): it freezes
pauseable coroutines without stopping the clock.

### Instruction budget

Each coroutine may execute `SchedulerSettings::instructionBudget` instructions (default 100 000)
per update. Every instruction counts, including calls and returns in nested script functions,
and natives cannot re-enter the VM, so no script can run longer. When a coroutine exceeds it:

* `BudgetPolicy::Fail` (**default**): the coroutine fails with an `ExecutionLimit` error naming
  the script, function and line it was executing (an endless loop shows up immediately, with its
  location);
* `BudgetPolicy::Preempt`: the coroutine is paused and continues next update; one warning is
  logged. Use it for long computations that are meant to span frames.

Either way the game loop continues.

## ScriptHost and the game loop

`ScriptHost` bundles the registry (with the core interface), program loading and the scheduler and
reports through the engine `Logger`:

* `natives()` — register game natives before loading programs that use them;
* `load(bytes, name)` — read, validate and link; logs success or the reason for failure;
* `start(program, "main")` — start a coroutine;
* `dispatch(program, object, event, self, arguments)` — invoke an object handler (see above);
* `update(dt)` — one scheduler step, then logs and releases ended coroutines;
* `setOutputCallback` — receives `print()` output (also logged at Info, category `Script`);
* `setEventCallback`, `statistics()`, `stopAll()`.

The `Application` takes it as an optional service and updates it once per frame:

```cpp
script::ScriptHost scripts(logger);
Application application({logger, platform, window, graphics, audio, &scripts}, listener);
```

```text
listener.onUpdate(dt)  →  scripts.update(dt)  →  render
```

The order means a listener can start coroutines in `onUpdate` and they run in the same frame;
scripts see the world state after the game update and before rendering. The engine loads only
precompiled bytecode; the compiler is not linked into the game.

Lifetime: the `ScriptHost` must outlive the `Application`; game code whose objects natives
capture calls `stopAll()` in `onShutdown()` (as the demo does). Destroying the host cancels all
coroutines and releases everything.

## Moving-target approaches

`walk_to_entity` starts a nearest-reachable walk when the target has a current position.
An in-progress route can be replanned under the same movement request. A route that already
arrived has published its physical outcome, so a necessary follow-up route receives a new
movement request ID. The caller keeps the same completion token through both paths, and
cancelling it stops only the current route of that approach. The adventure context confirms
arrival after all actors move and applies the optional final facing before recording success.

## Linked entity event invocations

The native context exposes the concrete types in its resolved import alongside the argument
values. Dynamic events validate and capture the variadic tail against the selected handler.
This preserves the distinction between a statically typed `entity` and its concrete handle
kind, while allowing the same conversions as other calls. Captured arrays retain their storage.

A dynamic entity event starts a behaviour coroutine with the target's owner and attaches one
completion token to that invocation. The token's abandon callback cancels the invocation by
its generation-checked handle. The scheduler resolves the token when the invocation ends.
Cancellation walks linked chains without recursively running the VM. Finishing or cancelling
a link releases its subscriptions and the scheduler reclaims terminal coroutine slots in
its normal update. Ordinary spawned work follows the existing execution owner rules.

## Interaction handoff

The adventure context keeps one result token for each combined interaction. Pending
movement uses the approach operation's token. When that movement finishes, an end-of-update
scheduler callback checks that the interaction is still current and that its pose still
applies. Input for that update can replace the pending interaction before the callback.
Dispatch associates the result token with the target-owned handler. Until the handler
terminates, subsequent interactions leave its record active. Completion and cancellation
are tracked per invocation, so an older result cannot retire a newer interaction.

The scheduler runs its queued callbacks after the current runnable coroutines have had
their turns. Dispatch from a callback schedules the handler for the next update within
the same scheduler. A room that is destroyed before a pending callback resolves its
token, which prevents the callback from accessing its room state.

## Non-suspending handler invocations

The scheduler can start a game-session global in non-suspending mode. The VM rejects
suspending natives before calling them. It also rejects a custom native that returns a
wait, yield or pending await. If the wait owns its operation, the VM invokes the token's
abandon callback before reporting the error. Instruction-budget exhaustion fails this
invocation. This is an invocation rule, so the same function called from another
context can use that context's suspension rules. Spawned work uses the ordinary
scheduler rules.

The adventure runtime applies this mode to `mouse_moved`, `mouse_over_changed` and `inventory_changed`.
Hover notifications use unified picking and are queued only when the effective entity changes.
Mouse button handlers may suspend and keep their captured room position and target in their
coroutine arguments, even if the original entity expires. [Global input handlers](../Architecture/Adventure.md#global-input-handlers)
Either handler can select or show a software cursor through immediate natives. The draw
step after the scheduler reads the final cursor selection and the current virtual-screen
pointer from the game session.

## Synchronous invocations

`ScriptScheduler::invokeNow(instance, event, owner)` (and `ScriptHost::invokeNow`) runs a
behaviour handler **to completion now**, inside the caller, for handlers that must have run
before the caller goes on: the adventure runtime uses it for a room's `init()` and an
interface's `init()` and `exit()` (Milestone 4.7).

* The handler runs as a coroutine of its own, with the given execution owner, the instance's
  globals and behaviour instance, in non-suspending mode (above): a suspending native is refused
  before it runs, also in functions the handler calls, and `wait`, `yield` and awaiting fail.
* It may `spawn`: the spawned coroutines get the invocation's owner and run in the normal
  scheduler updates.
* It never runs `update()` or any other coroutine, so there is no recursive scheduling. It may be
  called from inside a native of a running coroutine (the scheduler restores its running
  coroutine afterwards) or between updates.
* Invocations may nest (a handler whose native invokes another handler), at most
  `maxInvokeDepth` (8) deep. The outermost invocation brings one instruction budget
  (`settings().instructionBudget`), and nested invocations consume it as they run: a nested
  handler gets only what the invocations around it have not used yet (`InstructionBudget` in
  `Interpreter.h`). Running out is an `ExecutionLimit` error, never a pause, and fails the outer
  invocations as well. An outermost invocation made from a running coroutine's native has a
  budget of its own, apart from that coroutine's per-update budget.
* The result says whether a handler ran and how it ended (Finished, Failed with its error, or
  Cancelled when its owner was cancelled meanwhile). A failure is also reported through the
  event callback, like any coroutine's.

## Running scripts headlessly: `schuimm-run`

```bash
schuimm-run [--entry NAME]... [--dispatch OBJECT.EVENT[=ID]]... [--dt SECONDS] [--frames N] [--budget N] [--preempt] [--trace] [--disasm] [--frame-log] script.schb
```

Loads a `.schb` with the runtime only (no compiler), starts the entry functions (default
`main`; repeat `--entry` for concurrent coroutines), dispatches the given handlers without
arguments with `self` = `object#ID` (default 1; `main` then only runs if named with `--entry`;
a missing handler is reported and skipped) and simulates frames of `--dt` seconds
(default 0.016) until all coroutines end. `print` goes to stdout, errors to stderr. Exit code
0: all finished; 1: load/start failure or a coroutine failed; 3: frame limit reached.

```bash
schuimmc Documentation/Scripting/Examples/coroutines.sch -o coroutines.schb
schuimm-run coroutines.schb --entry narrator --entry clock --dt 0.25 --frame-log
schuimmc Tests/Script/Data/objects.sch -o objects.schb
schuimm-run objects.schb --dispatch lamp.look_at=7 --dispatch lamp.use --dt 0.25
```

`schuimm-run` registers only the core interface, so scripts using game natives (like
`kitchen.sch`) cannot be run with it.

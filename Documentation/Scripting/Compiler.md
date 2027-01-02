# Script compiler

`schuimm_script_compiler` (`Source/Script/Compiler`) turns source text into a bytecode
[module](Bytecode.md): one file on its own, or the scripts of a whole game into one program
([Project compilation](#project-compilation)). It depends on `schuimm_core`, `schuimm_script_bytecode` and the shared `schuimm_script_lexer`. It includes no
platform, graphics or audio code, no file I/O, and nothing of the game runtime. The game does not
link it; scripts are compiled ahead of time with `schuimmc`.

The [DevKit](../DevKit/Scripts.md) shares source locations, tokens, diagnostics, the keyword table and tokenisation through `Schuimm::ScriptLexer`. Parsing, type checking and code generation stay in the compiler.

For full game builds, `--events` selects the [versioned build event protocol](BuildProtocol.md).
It keeps default human-readable output available to ordinary CLI callers.

## Pipeline

```text
SourceFile ──tokenize──► tokens ──parse──► AST ──checkTypes──► SemanticModel
                                                              │
        Module ◄──generateBytecode── IR ◄──[optimize]── IR ◄──buildIr
          │
          └──validateModule (the runtime's own validator, as a self-check)
```

`compileProject()` (`Compiler.h`) runs all stages over a set of sources and returns a
`CompileResult` with every intermediate product (per source its tokens and AST, then the
semantic model, IR before and after optimisation and the module) for dumps and tests.
`compile()` is the same for one file, as a room script. Each stage is also a separate function
with its own header and tests.

## Project compilation

A game's scripts form **one program**: every top-level declaration of every participating file
(functions, `extern func`, enums) is visible in every other file, without imports, exports or a
file that lists them. The design choice (*Strategy A*): all sources compile into **one linked
module**. That module has one function table and one enum table, so a call into another file is
an ordinary `Call`, an enum has one identity everywhere, and the runtime needs no linker between
scripts. Compiled code stays immutable; the mutable state of a game
lives outside the program.

`compileProject(sources, options)` takes `ProjectSource`s: a `SourceFile` (its name is the
source's path, e.g. `Rooms/Kitchen/Kitchen.sch`, and its id identifies it in source ranges) and
a role ([Language.md §1](Language.md#1-source-files)):

1. **Order.** The sources are sorted by name. Everything after this works in that order, so the
   output is byte-identical whatever order the sources were given in. Two sources with the same
   name or id are an error.
2. **Front end, per source:** tokenize and parse. Syntax errors of all files are reported; type
   checking runs only if there are none.
3. **Declarations, all sources:** the interfaces, then the enums of every source, then every
   function signature (so a call or a type may refer to a declaration in any file, before or after
   it), then the global variables, then the behaviours (object declarations and their instance
   variables) of every source.
4. **Bodies:** every function is checked against that one environment.
5. **IR, optimisation, code generation and validation** as for one file. The module records the
   sources (path and role) and the source of every function.

Duplicates are never resolved by file order: a second declaration of a game-wide name is an
error at that declaration, and the note names the first one with its file:

```text
Scripts/Global.sch:1:6: error: Duplicate declaration of function 'award'.
    func award(points: int):
         ^^^^^
    note: 'award' was first declared in 'Rooms/Kitchen.sch' on line 3.
```

Identical `extern func` declarations in several files declare one native; differing ones are an
error. Object declarations belong to their room script. In a game, every object id is also an
authored identifier and unique in the game, so two rooms have `kitchen_door` and `hall_door`;
two rooms sharing one room script may both declare its objects only if they declare none.

**Future incremental builds.** Declaration collection (step 3) only needs signatures. A later
build cache could therefore keep the compiled body of a source as long as its text and the
signatures it uses are unchanged, without recompiling it because another function's body
changed. There is no such cache yet: a game is compiled in one run.

| Stage | Files | Output |
|---|---|---|
| Lexer | `Lexer.h`, `Token.h` | `std::vector<Token>` with `INDENT`/`DEDENT`/`NEWLINE`, decoded literals and a `SourceRange` (file id, offset, line, column, end) per token |
| Parser | `Parser.h`, `Ast.h` | `SourceUnit`: functions, object and enum declarations, statements and expressions with source ranges. Purely syntactic: a type written as a name that is not built in stays a name |
| Semantic analysis | `TypeChecker.h`, `Types.h` | `SemanticModel`: per expression its type, implicit widening, resolved variable, call target, enum member or vector component; per function its resolved signature, variables and owning object; the objects and their handlers; the enums; the native signatures |
| IR builder | `IrBuilder.h`, `Ir.h` | `IrModule` |
| Optimizer | `Optimizer.h` | `IrModule` (optional) |
| Code generator | `CodeGen.h` | `Module` |

### Lexer

Hand-written, single pass. Indentation is measured in tabs at the start of each logical line
and compared with the current level, producing `INDENT`/`DEDENT`. Blank and comment lines are
skipped; inside parentheses and square brackets line breaks and indentation are ignored. Every lexical error is
reported, the offending character is skipped, and lexing continues (an `Invalid` token stands in,
so the parser does not report it again).

### Parser

Recursive descent for declarations and statements; expressions use precedence climbing (a Pratt
parser) with the binding powers of [Language.md §4.1](Language.md#41-precedence-and-associativity).
Comparisons and membership are parsed non-associatively. Array indexing is a postfix expression.

**Error recovery:** a failed statement reports one error (further errors in the same statement
are suppressed as likely consequences), then the parser skips to the end of the logical line,
including an indented block that belongs to it, and continues with the next statement. At the
top level it resynchronises at the next `func`/`extern`/`object`/`enum`; inside an object body,
at the next `func`. One run therefore reports independent
syntax errors throughout the file. Semantic analysis runs only on syntactically correct files
(on a recovered tree it would report confusing follow-up errors).

### Semantic analysis

A separate pass over the AST, never mixed into parsing:

Across all sources of the program (see [Project compilation](#project-compilation)):

1. Declare the native interfaces: the core interface and those in `CompileOptions::interfaces`
   (each at most once). Their functions become natives and their enums become engine enums,
   qualified by the interface name. Functions with the same name form an overload set.
   Duplicate parameter signatures with the same arity mode and duplicate enum names are errors.
   Then declare the external symbols in `CompileOptions::externals` (the authored identifiers
   of a game, [Language.md §3.8](Language.md#38-authored-identifiers)): a name, a reference type
   and an origin for messages. A symbol that is not a valid identifier, reuses a keyword,
   built-in name, native or engine enum, repeats another symbol or has no reference type is an
   error without a source position. `checkExternalName()` applies the rules for the name alone,
   for tools that choose or accept identifiers (the DevKit). The compiler knows no adventure names: the game build
   supplies the symbols, and a script compiled on its own has none.
2. Declare the script's enums. A name already used by an interface, function, other enum or
   external symbol is an error, as are duplicate members and empty enums.
3. Collect all function and `extern` signatures (functions may be called before their
   declaration), resolving type names to enums. Duplicate and reserved names, and names an
   interface declares, are reported here.
4. Collect the global variables ([Language.md §7](Language.md#7-variables-and-scope)): names
   unique among globals, functions, natives, enums and external symbols of all sources; the type from the
   annotation or the initial value; the initial value a constant expression (checked
   syntactically first, then typed and evaluated into a `ConstantValue`) or the type's default.
5. Collect the behaviours ([Language.md §8](Language.md#8-behaviours)):
   `room:` (room scripts, at most one), `actor:` (actor scripts, at most one) and object
   declarations, only in room scripts, and `item:` in item scripts. Interface scripts accept an `interface:` declaration and named object declarations. Named object declarations
   have names unique per source (they are not game-wide
   names) and per object its handlers (unique within the object). Handlers are appended to the
   function list after the global functions of all sources, each with the index of its
   behaviour; handler names are kept in the behaviour's scope only, never in the game-wide scope
   used to resolve calls.
6. Check every function body with a stack of block scopes:
   - names resolve to a local, then an instance variable of the function's behaviour, then a
     global (`ExprInfo::storage`, `StatementInfo::storage`); declarations that hide an instance or
     global variable are warnings;
   - `None` has type Null, assignable to the handle types; where it meets one (an assignment, an
     argument, a comparison with a reference) its expression takes that type;
   - `var` declarations and assignments, and whether values are assignable;
   - lookups; operator typing, including vectors, enums and references;
   - `Enum.MEMBER` and `vector.x`;
   - `spawn f(args)`: the call is checked as usual and the expression has type `coroutine`. A
     spawned native gets a compiler-generated wrapper function, `spawn:<name>:<index>`, which calls it
     and returns its result (`SemanticModel::spawnWrappers`). The wrappers come after all other
     functions; `:` keeps their names apart from every identifier;
   - `wait(x)` with an `operation` argument resolves to the hidden core native
     `await_operation`;
   - array literal typing from the surrounding context or a common element type, then
     index, membership and mutation operands; a direct array loop introduces a local of the
     element type;
   - call arity and argument types; `bool` conditions;
   - return types, and "every path returns" (a function with a result whose body can fall off
     the end).

In actor, object, item and interface handlers the `self` expression has the concrete type of its
entity and compiles to
`LoadSelf` (the entity of the instance the handler runs for; it is not a parameter); it is an
error in room handlers and global functions. A call inside a behaviour resolves to a handler of
the same behaviour first, then to the game-wide functions and natives; such calls and spawns are
ordinary `Call`/`Spawn` instructions.

Compiler types (`Types.h`) are a `Type` enumeration with one value per built-in type. Enum types
are `Type::EnumBase + i`, where `i` indexes `SemanticModel::enums()`: engine enums first, then the
script's own. Array types encode the scalar element type.

Native overload resolution compares argument conversions across the candidates and rejects
ambiguous calls. Variadic calls record the concrete types of their additional arguments.
Code generation interns each resolved call signature as a native import. Spawn wrappers use
the same import signature and pass arguments through typed registers.

The type checker depends only on interface *declarations* (`NativeInterface`, in the bytecode
library). The compiler is independent of the adventure layer: the adventure API reaches it as an
interface in the options.

Types of the form *Error* mark expressions whose type is unknown after an error; they are
compatible with everything, so one mistake produces one diagnostic, not a cascade.

### Diagnostics

Stages never format strings ad hoc: they report a structured `Diagnostic` (severity, phase,
source range, message, notes) to a `Diagnostics` collector. `formatDiagnostic` renders it once:

```text
scripts/main.sch:8:10: error: Undefined variable 'player_speed'.
    	print(player_speed)
    	      ^^^^^^^^^^^^
```

The location is `file:line:column`. Notes add hints where the compiler knows a likely fix, e.g.
`note: Did you mean 'True'?` for `true`, or `note: Convert the other operand with str(...)` for
`"Score: " + 5`.

## Intermediate representation

`Ir.h`. A simple, register-oriented three-address code, independent of the bytecode encoding:

* **Functions** with typed parameters (virtual registers `r0…rn−1`) and a return type.
* **Virtual registers**: one per variable (reassigned; the IR is not SSA) plus a fresh one per
  temporary. Each register has a static type.
* **Variables of the program**: `LoadGlobal`/`StoreGlobal` and `LoadInstance`/`StoreInstance`
  read and write a global or instance variable by index (`callee`); `LoadNull` loads the null
  value of its destination's type. Unlike a local (a virtual register), a global or instance
  variable is read with a fresh `Load` at every use: a call, a native or another coroutine may
  change it between two uses, so a read is never reused. `IrModule::globals` and
  `IrBehaviour::variables` list the variables with their initial values.
* **Instructions**: `dest = op operands` with explicit, typed operations (`AddInt`,
  `AddFloat`, `Concat`, `LtString`, `IntToFloat`, `AddVec2`, `EqEnum`, `EqRef`, …), `Load*`
  immediates (`LoadEnum` carries the enum and ordinal), `Call` (script function), `CallNative`
  (engine function) and `CheckRangeStep`. `SetVec2X dest, v, x` produces `v` with a new x; when
  `dest` is `v` (the usual case) it becomes one in-place bytecode instruction. Each instruction
  records its source line and column.
* **Basic blocks** end in exactly one terminator: `Jump`, `Branch cond, then, else`,
  `Return [value]` or `Unreachable` (end of a function with a result that the type checker
  proved cannot be reached). Block 0 is the entry.
* Control flow is explicit: `if`/`elif`/`else`, `while`, `for` and the short-circuit operators
  all become blocks and branches.
* A table of IR operation properties says which operations may *trap* (raise a runtime error)
  and which are *removable* (no side effect, cannot fail) — the optimizer relies on it.

`dumpIr()` prints it (also `schuimmc --ir` / `--ir-opt`):

```text
func main() -> None
bb0:
  r1 = LoadInt 0
  r0 = Move r1
  Jump bb1
bb1:
  r2 = LoadInt 3
  r3 = LtInt r0, r2
  Branch r3, bb2, bb3
...
```

`verifyIr()` checks the structural rules (used after building and in tests).

Object declarations are an `IrModule::objects` table (object name, handler name → function
index). A handler is an ordinary `IrFunction` whose `object` field names its owner and whose
`r0` is `self`; `dumpIr` prints it as `func blender.use(r0: object) -> None`. The relationship is
data, not a concatenated name: `object.handler` is only produced when formatting.

## Optimizer

`Optimizer.h`. Optional (`CompileOptions::optimize`, `schuimmc -O0`), run per function until
nothing changes (at most 8 rounds). Each pass is a separate function with its own tests:

| Pass | What it does |
|---|---|
| `propagateConstants` | Sparse conditional constant propagation over the CFG (a forward data-flow analysis that ignores edges of branches on known constants). Registers known to hold one constant on every path become `Load`s of it (*propagation*); operations on constants are evaluated at compile time (*folding*); branches on constants become jumps; `range()` step checks on known non-zero steps are dropped. |
| `removeUnreachableBlocks` | Deletes blocks not reachable from the entry. |
| `simplifyControlFlow` | Jump threading through empty blocks, branches whose two targets coincide become jumps, and a block is merged into its only predecessor when that predecessor jumps to it (*removal of unnecessary jumps*). |
| `eliminateDeadCode` | Liveness analysis; removes *removable* instructions whose result is never used. |

**Behaviour is preserved:**

* Folding uses the VM's own arithmetic, conversion and formatting functions
  (`Script/Bytecode/Semantics.h`), so a folded value is bit-identical to the runtime result.
* An operation that may trap is never removed, and is folded only when its operands are known not
  to trap. `9223372036854775807 + 1`, `1 // 0` or `int(1e300)` stay in the code and fail at run
  time with the right message and line.
* Calls are never folded. Calls of script functions are never removed.
* Reads of global and instance variables are never constant: `propagateConstants` treats their
  results as varying, so `while not completed: wait(0.1)` reads `completed` in every iteration.
  An unused read may be removed; a store never is. Calls of natives are
  removed only when their result is unused and the native is declared pure (the core vector
  functions are).
* Array reads are varying because another alias or a call may mutate the array. Mutations
  are retained as side effects, and an unused indexed read is retained for its bounds check.
  Direct array loops lower to a shallow copy and a counted traversal.
* Enum, vector and reference operations are not folded; the pure ones may be removed when unused.
* Code generation also omits jumps to the immediately following block, with or without the
  optimizer.

Tests compare optimized and unoptimized execution of every example, the demo script and a set of
programs, including the text and location of runtime errors.

Out of scope for this milestone: inlining, register allocation beyond dense renumbering, loop
transformations, common subexpression elimination.

## Code generation

`CodeGen.h`. IR → `Module`:

* Blocks are laid out in order; branch targets are patched to instruction indices.
* Virtual registers are renumbered densely in order of first use; parameters stay in `r0…`.
  Every register keeps the static type of its virtual register, which becomes the function's
  register type table ([Bytecode.md](Bytecode.md#typed-registers)).
* Call arguments must be consecutive registers (the bytecode's argument window). If they are not,
  they are copied into a scratch window above the locals. Calls with the same argument types
  share a window, so each window register has one type.
* Only the enums the module uses are written to the Enums section, in order of first use.
* Constants and strings are deduplicated. Only natives that are actually called become imports.
* Every instruction gets its source line and column as debug information.
* Format limits (65 535 registers per function, 65 536 constants) are reported as diagnostics.
* The behaviours table becomes the bytecode's Behaviours section; handler functions keep their plain
  names in the function table.

## Command-line compiler: `schuimmc`

```bash
schuimmc [options] input.sch...
schuimmc [options] --global a.sch --room b.sch --actor c.sch --item d.sch --interface-script e.sch ...
```

All inputs are compiled into one program ([Project compilation](#project-compilation)). An
input without a role option is a room script.

```bash
schuimmc --game ActorDemo.game.json --assets "$PWD/Applications/ActorDemo/Assets" -o ActorDemo.schb
```

`--game` reads the game resource below `--assets` and compiles the sources with the adventure
native interface. It discovers global, room, actor, item and interface scripts from the resource
graph, compiling each source once by asset path. It also validates resource-to-script
relationships, including the authored objects referenced by room and interface scripts.
Every actor, room object, interface, interface object and item id becomes an external symbol, so
scripts name those entities directly; two entities with one id (other than a recurring actor)
fail the build.
Conventional global mouse button handlers take `MouseButton`, `vec2` and `entity` parameters
in that order. The game build and adventure runtime both validate these signatures.
The `adventure::compileGame(locator, game)` entry point returns the program and file-specific
diagnostics. [The game build](../Architecture/Adventure.md#the-game-build)

| Option | |
|---|---|
| `-o FILE` | write the bytecode (without `-o` the file is only checked) |
| `-O0` / `-O1` | disable / enable (default) the optimizer |
| `--global FILE`, `--room FILE`, `--actor FILE`, `--item FILE`, `--interface-script FILE` | an input with that role (repeatable) |
| `--source-root DIR` | name each input by its path relative to `DIR` (`Rooms/Kitchen.sch`), the name resources use |
| `--game ASSET`, `--assets DIR` | compile the game of game resource `ASSET`, an asset path below the absolute asset root `DIR` |
| `--name NAME` | the source name of the only input, stored in diagnostics and debug information |
| `--interface NAME` | let the script use the native interface `NAME` besides the core interface (repeatable) |
| `--list-interfaces` | print the interfaces the compiler knows, with their enums and signatures |
| `--tokens` | dump the token stream |
| `--ast` | dump the syntax tree |
| `--types` | dump the syntax tree with types and implicit conversions |
| `--ir`, `--ir-opt` | dump the IR before / after optimization |
| `--disasm` | dump the bytecode disassembly |
| `--verify` | re-read the written file and validate it |

Exit code 0 on success, 1 on compile errors (all diagnostics go to stderr), 2 for invalid
arguments. Example:

```bash
Build/macos-clang/bin/Debug/schuimmc Documentation/Scripting/Examples/counter.sch -o counter.schb --ir-opt --disasm
```

Game builds validate conventional global adventure handlers when they are defined,
including the zero-argument `inventory_changed()` handler. Input engine enums use the
linked signatures from the shared adventure interface.

The compiler records concrete trailing types for each resolved variadic `trigger_event`
and `interact` call. The runtime resolves the event name against the target's behaviour
and validates those arguments against the selected handler. Spawned native calls use the
same signature and wrapper generation as ordinary calls.

`set_cursor` overloads accept either a string or an item. The game build checks literals
passed to the string overload against the game resource's cursor IDs. The check also sees calls
that the optimizer removes.

The shared native interface can declare an `entity` result. A caller can store it in
an `entity` variable or pass it to a function that accepts actor, object or item references.

The runner `schuimm-run` executes bytecode headlessly; see
[Runtime.md](Runtime.md#running-scripts-headlessly-schuimm-run).

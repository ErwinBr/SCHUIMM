#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace schuimm::script {

// How an instruction uses each of its three 16-bit operand fields (see Bytecode.md).
enum class OperandKind : std::uint8_t {
    Unused,      // Must be 0.
    Register,    // Register index < the function's register count.
    OptRegister, // A register, or noRegister ("no destination" / "no value").
    Constant,    // Index into the constant pool.
    Function,    // Index into the function table.
    Native,      // Index into the native import table.
    ArgWindow,   // First of N consecutive argument registers; N comes from the callee signature.
    Target,      // Field b and c together: absolute instruction index (b | c << 16) in the function.
    Enum,        // Index into the enum table.
    Immediate,   // A literal value (e.g. an enum ordinal), checked by the instruction's rules.
    Global,      // Index into the global variables.
    Instance,    // Index into the instance variables of the function's behaviour.
    External,    // Index into the external symbols.
};

inline constexpr std::uint16_t noRegister = 0xFFFF;

// X(name, a, b, c, terminator). The numeric opcode is the position in this list. Appending is
// backwards compatible within a format major version; reordering or removing is not.
//
// Register types: every instruction requires particular register types (Bytecode.md lists them);
// the validator checks them against Function::registerTypes. Vec2 ops: MulVec2/DivVec2 take a
// vector (b) and a float (c); SetVec2X/Y overwrite one component of the vector in register a
// with the float in b. EqRef/NeRef compare two entity references (actor, object or entity).
// Spawn starts function b with the arguments in the window at c as a new coroutine and stores
// its coroutine handle in a (optional, a coroutine register); the caller continues at once.
// LoadNull sets register a to the null value of its type (actor, object, entity, coroutine or
// operation). LoadGlobal/LoadInstance read a variable into register a; StoreGlobal/StoreInstance
// write register b into variable a. LoadSelf sets register a to the entity of the behaviour
// instance the coroutine runs for (the "self" of actor and object handlers). LoadExternal (format
// 4.3) sets register a to the current value of external symbol b, which the host resolves.
#define SCHUIMM_SCRIPT_OPCODES(X)                                                                   \
    X(Nop, Unused, Unused, Unused, false)                                                           \
    X(LoadConst, Register, Constant, Unused, false)                                                 \
    X(LoadTrue, Register, Unused, Unused, false)                                                    \
    X(LoadFalse, Register, Unused, Unused, false)                                                   \
    X(LoadNone, Register, Unused, Unused, false)                                                    \
    X(Move, Register, Register, Unused, false)                                                      \
    X(NegInt, Register, Register, Unused, false)                                                    \
    X(NegFloat, Register, Register, Unused, false)                                                  \
    X(Not, Register, Register, Unused, false)                                                       \
    X(AddInt, Register, Register, Register, false)                                                  \
    X(SubInt, Register, Register, Register, false)                                                  \
    X(MulInt, Register, Register, Register, false)                                                  \
    X(DivInt, Register, Register, Register, false)                                                  \
    X(ModInt, Register, Register, Register, false)                                                  \
    X(AddIntSat, Register, Register, Register, false)                                               \
    X(AddFloat, Register, Register, Register, false)                                                \
    X(SubFloat, Register, Register, Register, false)                                                \
    X(MulFloat, Register, Register, Register, false)                                                \
    X(DivFloat, Register, Register, Register, false)                                                \
    X(FloorDivFloat, Register, Register, Register, false)                                           \
    X(ModFloat, Register, Register, Register, false)                                                \
    X(Concat, Register, Register, Register, false)                                                  \
    X(EqInt, Register, Register, Register, false)                                                   \
    X(NeInt, Register, Register, Register, false)                                                   \
    X(LtInt, Register, Register, Register, false)                                                   \
    X(LeInt, Register, Register, Register, false)                                                   \
    X(GtInt, Register, Register, Register, false)                                                   \
    X(GeInt, Register, Register, Register, false)                                                   \
    X(EqFloat, Register, Register, Register, false)                                                 \
    X(NeFloat, Register, Register, Register, false)                                                 \
    X(LtFloat, Register, Register, Register, false)                                                 \
    X(LeFloat, Register, Register, Register, false)                                                 \
    X(GtFloat, Register, Register, Register, false)                                                 \
    X(GeFloat, Register, Register, Register, false)                                                 \
    X(EqBool, Register, Register, Register, false)                                                  \
    X(NeBool, Register, Register, Register, false)                                                  \
    X(EqString, Register, Register, Register, false)                                                \
    X(NeString, Register, Register, Register, false)                                                \
    X(LtString, Register, Register, Register, false)                                                \
    X(LeString, Register, Register, Register, false)                                                \
    X(GtString, Register, Register, Register, false)                                                \
    X(GeString, Register, Register, Register, false)                                                \
    X(IntToFloat, Register, Register, Unused, false)                                                \
    X(FloatToInt, Register, Register, Unused, false)                                                \
    X(BoolToInt, Register, Register, Unused, false)                                                 \
    X(IntToString, Register, Register, Unused, false)                                               \
    X(FloatToString, Register, Register, Unused, false)                                             \
    X(BoolToString, Register, Register, Unused, false)                                              \
    X(CheckRangeStep, Register, Unused, Unused, false)                                              \
    X(Jump, Unused, Target, Unused, true)                                                           \
    X(JumpIfTrue, Register, Target, Unused, false)                                                  \
    X(JumpIfFalse, Register, Target, Unused, false)                                                 \
    X(Call, OptRegister, Function, ArgWindow, false)                                                \
    X(CallNative, OptRegister, Native, ArgWindow, false)                                            \
    X(Return, OptRegister, Unused, Unused, true)                                                    \
    X(Unreachable, Unused, Unused, Unused, true)                                                    \
    X(EqRef, Register, Register, Register, false)                                                   \
    X(NeRef, Register, Register, Register, false)                                                   \
    X(LoadEnum, Register, Enum, Immediate, false)                                                   \
    X(EqEnum, Register, Register, Register, false)                                                  \
    X(NeEnum, Register, Register, Register, false)                                                  \
    X(MakeVec2, Register, Register, Register, false)                                                \
    X(Vec2X, Register, Register, Unused, false)                                                     \
    X(Vec2Y, Register, Register, Unused, false)                                                     \
    X(SetVec2X, Register, Register, Unused, false)                                                  \
    X(SetVec2Y, Register, Register, Unused, false)                                                  \
    X(AddVec2, Register, Register, Register, false)                                                 \
    X(SubVec2, Register, Register, Register, false)                                                 \
    X(MulVec2, Register, Register, Register, false)                                                 \
    X(DivVec2, Register, Register, Register, false)                                                 \
    X(NegVec2, Register, Register, Unused, false)                                                   \
    X(EqVec2, Register, Register, Register, false)                                                  \
    X(NeVec2, Register, Register, Register, false)                                                  \
    X(Spawn, OptRegister, Function, ArgWindow, false)                                               \
    X(LoadNull, Register, Unused, Unused, false)                                                    \
    X(LoadGlobal, Register, Global, Unused, false)                                                  \
    X(StoreGlobal, Global, Register, Unused, false)                                                 \
    X(LoadInstance, Register, Instance, Unused, false)                                              \
    X(StoreInstance, Instance, Register, Unused, false)                                             \
    X(LoadSelf, Register, Unused, Unused, false)                                                  \
    X(ArrayNew, Register, Unused, Unused, false)                                                  \
    X(ArrayGet, Register, Register, Register, false)                                              \
    X(ArraySet, Register, Register, Register, false)                                              \
    X(ArrayLength, Register, Register, Unused, false)                                             \
    X(ArrayAppend, Register, Register, Unused, false)                                             \
    X(ArrayInsert, Register, Register, Register, false)                                           \
    X(ArrayRemove, Register, Register, Unused, false)                                             \
    X(ArrayClear, Register, Unused, Unused, false)                                                \
    X(ArrayCopy, Register, Register, Unused, false)                                               \
    X(ArrayContains, Register, Register, Register, false)                                           \
    X(LoadExternal, Register, External, Unused, false)

enum class Opcode : std::uint8_t {
#define SCHUIMM_X(name, a, b, c, terminator) name,
    SCHUIMM_SCRIPT_OPCODES(SCHUIMM_X)
#undef SCHUIMM_X
};

struct OpcodeInfo {
    const char* name;
    OperandKind a;
    OperandKind b; // Target: b and c form one 32-bit target; c is then not checked separately.
    OperandKind c;
    bool terminator; // Execution never falls through to the next instruction.
};

[[nodiscard]] std::size_t opcodeCount() noexcept;
[[nodiscard]] std::optional<Opcode> opcodeFromByte(std::uint8_t value) noexcept;
[[nodiscard]] const OpcodeInfo& opcodeInfo(Opcode opcode) noexcept;
[[nodiscard]] inline const char* toString(Opcode opcode) noexcept { return opcodeInfo(opcode).name; }

} // namespace schuimm::script

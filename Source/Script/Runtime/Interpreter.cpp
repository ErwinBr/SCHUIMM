#include "Script/Runtime/Interpreter.h"

#include "Core/Common/StringBuilder.h"
#include "Script/Bytecode/Disassembler.h"
#include "Script/Bytecode/Semantics.h"
#include "Script/Runtime/ScriptScheduler.h"

#include <exception>

namespace schuimm::script {

std::string formatTrace(const TraceEvent& event)
{
    const Module& module = event.program.module();
    const Function& function = module.functions[event.function];
    std::string text = concat(std::string(event.callDepth > 0 ? (event.callDepth - 1) * 2 : 0, ' '),
                              event.program.functionDisplayName(event.function), ":", event.ip);
    if (event.ip < function.positions.size() && function.positions[event.ip].line != 0) {
        text += concat(" (line ", function.positions[event.ip].line, ")");
    }
    text += "  " + formatInstruction(module, event.instruction);
    const OpcodeInfo& info = opcodeInfo(event.instruction.opcode);
    const auto show = [&](OperandKind kind, std::uint16_t value) {
        if ((kind == OperandKind::Register || kind == OperandKind::OptRegister) && value < event.registers.size()) {
            text += concat("  r", value, "=", toDisplayString(event.registers[value]));
        }
    };
    show(info.b, event.instruction.b);
    if (info.b != OperandKind::Target) {
        show(info.c, event.instruction.c);
    }
    if (event.instruction.opcode == Opcode::JumpIfTrue || event.instruction.opcode == Opcode::JumpIfFalse) {
        show(info.a, event.instruction.a);
    }
    return text;
}

struct Interpreter {
    static RunResult run(Coroutine& co, InstructionBudget& budget, NativeContext& context, const TraceCallback* trace)
    {
        RunResult result;
        const Program& program = co.program();
        const Module& module = program.module();
        std::uint32_t pc = 0;

        const auto fail = [&](ScriptErrorKind kind, std::string message) {
            result.outcome = RunOutcome::Failed;
            result.error = co.makeError(kind, std::move(message), pc);
            return result;
        };
        const auto typeMismatch = [&]() {
            return fail(ScriptErrorKind::InvalidBytecode,
                        concat("Register type mismatch in ", toString(module.functions[co.frames_.back().function].code[pc].opcode)));
        };
        const auto arithmetic = [&](ArithmeticError error) { return fail(ScriptErrorKind::Runtime, describe(error)); };

        while (true) {
            CallFrame& frame = co.frames_.back();
            const Function& function = module.functions[frame.function];
            if (budget.used >= budget.limit) {
                result.outcome = co.suspension_ == Suspension::Allowed ? RunOutcome::BudgetExhausted : RunOutcome::Failed;
                result.error = co.makeError(ScriptErrorKind::ExecutionLimit,
                                            concat("Instruction budget of ", budget.limit, " exceeded in one update"), frame.ip);
                return result;
            }
            pc = frame.ip;
            const Instruction& in = function.code[pc]; // pc is in range: validated targets and terminators.
            Value* r = co.registers_.data() + frame.base;
            if (trace != nullptr && *trace) {
                (*trace)(TraceEvent{program, frame.function, pc, in,
                                    std::span<const Value>(r, function.registerCount()), co.frames_.size()});
            }
            ++result.instructions;
            ++budget.used;
            frame.ip = pc + 1;

#define SCHUIMM_REQUIRE(reg, T)                                                                     \
    if (!r[reg].is(ScriptType::T)) return typeMismatch()
#define SCHUIMM_INT_OP(op, function_)                                                               \
    case Opcode::op: {                                                                              \
        SCHUIMM_REQUIRE(in.b, Int);                                                                 \
        SCHUIMM_REQUIRE(in.c, Int);                                                                 \
        const IntResult value = function_(r[in.b].asInt(), r[in.c].asInt());                        \
        if (value.error != ArithmeticError::None) return arithmetic(value.error);                   \
        r[in.a] = Value::fromInt(value.value);                                                      \
        break;                                                                                      \
    }
#define SCHUIMM_FLOAT_OP(op, expression)                                                            \
    case Opcode::op: {                                                                              \
        SCHUIMM_REQUIRE(in.b, Float);                                                               \
        SCHUIMM_REQUIRE(in.c, Float);                                                               \
        const double x = r[in.b].asFloat();                                                         \
        const double y = r[in.c].asFloat();                                                         \
        r[in.a] = Value::fromFloat(expression);                                                     \
        break;                                                                                      \
    }
#define SCHUIMM_FLOAT_CHECKED_OP(op, function_)                                                     \
    case Opcode::op: {                                                                              \
        SCHUIMM_REQUIRE(in.b, Float);                                                               \
        SCHUIMM_REQUIRE(in.c, Float);                                                               \
        const FloatResult value = function_(r[in.b].asFloat(), r[in.c].asFloat());                  \
        if (value.error != ArithmeticError::None) return arithmetic(value.error);                   \
        r[in.a] = Value::fromFloat(value.value);                                                    \
        break;                                                                                      \
    }
#define SCHUIMM_COMPARE(op, T, accessor, expression)                                                \
    case Opcode::op: {                                                                              \
        SCHUIMM_REQUIRE(in.b, T);                                                                   \
        SCHUIMM_REQUIRE(in.c, T);                                                                   \
        const auto x = r[in.b].accessor();                                                          \
        const auto y = r[in.c].accessor();                                                          \
        r[in.a] = Value::fromBool(expression);                                                      \
        break;                                                                                      \
    }

            switch (in.opcode) {
            case Opcode::Nop: break;
            case Opcode::LoadConst: r[in.a] = program.constant(in.b); break;
            case Opcode::LoadTrue: r[in.a] = Value::fromBool(true); break;
            case Opcode::LoadFalse: r[in.a] = Value::fromBool(false); break;
            case Opcode::LoadNone: r[in.a] = Value::none(); break;
            case Opcode::LoadNull: r[in.a] = Program::nullValue(function.registerTypes[in.a]); break;
            case Opcode::LoadExternal: {
                Value value = program.external(in.b);
                if (!value.matches(function.registerTypes[in.a])) {
                    return fail(ScriptErrorKind::Native, concat("The engine resolved '", program.module().string(program.module().externals[in.b].nameIndex),
                                                                "' to a value of the wrong type"));
                }
                r[in.a] = std::move(value);
                break;
            }
            case Opcode::LoadGlobal:
                if (!co.globals_ || co.globals_->program().get() != &program || in.b >= co.globals_->size()) {
                    return fail(ScriptErrorKind::InvalidBytecode, "The coroutine has no global variables of its program");
                }
                r[in.a] = co.globals_->value(in.b);
                break;
            case Opcode::StoreGlobal:
                if (!co.globals_ || co.globals_->program().get() != &program || in.a >= co.globals_->size()) {
                    return fail(ScriptErrorKind::InvalidBytecode, "The coroutine has no global variables of its program");
                }
                if (!r[in.b].matches(module.globals[in.a].type)) return typeMismatch();
                co.globals_->value(in.a) = r[in.b];
                break;
            case Opcode::LoadSelf: {
                const auto behaviour = program.behaviourOf(frame.function);
                const BehaviourInstance* instance = co.instance_.get();
                if (!behaviour || instance == nullptr || instance->behaviour() != *behaviour ||
                    &instance->program() != &program || !instance->self().matches(function.registerTypes[in.a])) {
                    return fail(ScriptErrorKind::InvalidBytecode, "The coroutine runs for no instance of this behaviour");
                }
                r[in.a] = instance->self();
                break;
            }
            case Opcode::LoadInstance:
            case Opcode::StoreInstance: {
                // The validator only lets a behaviour's own functions use its variables, and only
                // they run for an instance of it; checked again so that hand-made coroutines fail
                // cleanly.
                const auto behaviour = program.behaviourOf(frame.function);
                BehaviourInstance* instance = co.instance_.get();
                if (!behaviour || instance == nullptr || instance->behaviour() != *behaviour ||
                    &instance->program() != &program) {
                    return fail(ScriptErrorKind::InvalidBytecode, "The coroutine runs for no instance of this behaviour");
                }
                if (in.opcode == Opcode::LoadInstance) {
                    if (in.b >= instance->size()) return typeMismatch();
                    r[in.a] = instance->value(in.b);
                } else {
                    if (in.a >= instance->size()) return typeMismatch();
                    if (!r[in.b].matches(module.behaviours[*behaviour].variables[in.a].type)) return typeMismatch();
                    instance->value(in.a) = r[in.b];
                }
                break;
            }
            case Opcode::Move: r[in.a] = r[in.b]; break;
            case Opcode::ArrayNew:
                r[in.a] = Value::fromArray(function.registerTypes[in.a].elementType());
                break;
            case Opcode::ArrayCopy:
            case Opcode::ArrayLength:
            case Opcode::ArrayContains:
            case Opcode::ArrayGet: {
                SCHUIMM_REQUIRE(in.b, Array);
                const ArrayObject& array = r[in.b].asArray();
                if (in.opcode == Opcode::ArrayCopy) {
                    r[in.a] = array.copy();
                } else if (in.opcode == Opcode::ArrayLength) {
                    r[in.a] = Value::fromInt(static_cast<std::int64_t>(array.values().size()));
                } else if (in.opcode == Opcode::ArrayContains) {
                    if (!r[in.c].matches(array.elementType())) return typeMismatch();
                    r[in.a] = Value::fromBool(array.contains(r[in.c]));
                } else {
                    SCHUIMM_REQUIRE(in.c, Int);
                    const auto index = static_cast<std::uint64_t>(r[in.c].asInt());
                    if (index >= array.values().size()) {
                        return fail(ScriptErrorKind::Runtime,
                                    concat("Array index ", r[in.c].asInt(), " out of bounds for length ", array.values().size()));
                    }
                    r[in.a] = array.values()[static_cast<std::size_t>(index)];
                }
                break;
            }
            case Opcode::ArrayClear:
                SCHUIMM_REQUIRE(in.a, Array);
                r[in.a].asArray().clear();
                break;
            case Opcode::ArrayAppend:
                SCHUIMM_REQUIRE(in.a, Array);
                if (!r[in.a].asArray().append(r[in.b])) return typeMismatch();
                break;
            case Opcode::ArraySet:
            case Opcode::ArrayInsert:
            case Opcode::ArrayRemove: {
                SCHUIMM_REQUIRE(in.a, Array);
                SCHUIMM_REQUIRE(in.b, Int);
                ArrayObject& array = r[in.a].asArray();
                const auto index = static_cast<std::uint64_t>(r[in.b].asInt());
                const auto length = array.values().size();
                if (index > length || (index == length && in.opcode != Opcode::ArrayInsert)) {
                    return fail(ScriptErrorKind::Runtime, concat("Array index ", r[in.b].asInt(), " out of bounds for length ", length));
                }
                const auto at = static_cast<std::size_t>(index);
                if (in.opcode == Opcode::ArrayRemove) {
                    if (!array.remove(at)) return typeMismatch();
                } else if (in.opcode == Opcode::ArrayInsert) {
                    if (!array.insert(at, r[in.c])) return typeMismatch();
                } else if (!array.set(at, r[in.c])) {
                    return typeMismatch();
                }
                break;
            }
            case Opcode::NegInt: {
                SCHUIMM_REQUIRE(in.b, Int);
                const IntResult value = negInt(r[in.b].asInt());
                if (value.error != ArithmeticError::None) return arithmetic(value.error);
                r[in.a] = Value::fromInt(value.value);
                break;
            }
            case Opcode::NegFloat:
                SCHUIMM_REQUIRE(in.b, Float);
                r[in.a] = Value::fromFloat(-r[in.b].asFloat());
                break;
            case Opcode::Not:
                SCHUIMM_REQUIRE(in.b, Bool);
                r[in.a] = Value::fromBool(!r[in.b].asBool());
                break;
            SCHUIMM_INT_OP(AddInt, addInt)
            SCHUIMM_INT_OP(SubInt, subInt)
            SCHUIMM_INT_OP(MulInt, mulInt)
            SCHUIMM_INT_OP(DivInt, floorDivInt)
            SCHUIMM_INT_OP(ModInt, floorModInt)
            case Opcode::AddIntSat:
                SCHUIMM_REQUIRE(in.b, Int);
                SCHUIMM_REQUIRE(in.c, Int);
                r[in.a] = Value::fromInt(addIntSaturating(r[in.b].asInt(), r[in.c].asInt()));
                break;
            SCHUIMM_FLOAT_OP(AddFloat, x + y)
            SCHUIMM_FLOAT_OP(SubFloat, x - y)
            SCHUIMM_FLOAT_OP(MulFloat, x * y)
            SCHUIMM_FLOAT_CHECKED_OP(DivFloat, divFloat)
            SCHUIMM_FLOAT_CHECKED_OP(FloorDivFloat, floorDivFloat)
            SCHUIMM_FLOAT_CHECKED_OP(ModFloat, floorModFloat)
            case Opcode::Concat: {
                SCHUIMM_REQUIRE(in.b, String);
                SCHUIMM_REQUIRE(in.c, String);
                const std::string_view x = r[in.b].asString();
                const std::string_view y = r[in.c].asString();
                if (x.size() + y.size() > co.limits_.maxStringLength) {
                    return fail(ScriptErrorKind::Runtime,
                                concat("String too long (limit ", co.limits_.maxStringLength, " bytes)"));
                }
                std::string text;
                text.reserve(x.size() + y.size());
                text.append(x).append(y);
                r[in.a] = Value::fromString(std::move(text));
                break;
            }
            SCHUIMM_COMPARE(EqInt, Int, asInt, x == y)
            SCHUIMM_COMPARE(NeInt, Int, asInt, x != y)
            SCHUIMM_COMPARE(LtInt, Int, asInt, x < y)
            SCHUIMM_COMPARE(LeInt, Int, asInt, x <= y)
            SCHUIMM_COMPARE(GtInt, Int, asInt, x > y)
            SCHUIMM_COMPARE(GeInt, Int, asInt, x >= y)
            SCHUIMM_COMPARE(EqFloat, Float, asFloat, x == y)
            SCHUIMM_COMPARE(NeFloat, Float, asFloat, x != y)
            SCHUIMM_COMPARE(LtFloat, Float, asFloat, x < y)
            SCHUIMM_COMPARE(LeFloat, Float, asFloat, x <= y)
            SCHUIMM_COMPARE(GtFloat, Float, asFloat, x > y)
            SCHUIMM_COMPARE(GeFloat, Float, asFloat, x >= y)
            SCHUIMM_COMPARE(EqBool, Bool, asBool, x == y)
            SCHUIMM_COMPARE(NeBool, Bool, asBool, x != y)
            SCHUIMM_COMPARE(EqString, String, asString, x == y)
            SCHUIMM_COMPARE(NeString, String, asString, x != y)
            SCHUIMM_COMPARE(LtString, String, asString, compareStrings(x, y) < 0)
            SCHUIMM_COMPARE(LeString, String, asString, compareStrings(x, y) <= 0)
            SCHUIMM_COMPARE(GtString, String, asString, compareStrings(x, y) > 0)
            SCHUIMM_COMPARE(GeString, String, asString, compareStrings(x, y) >= 0)
            case Opcode::EqRef:
            case Opcode::NeRef: {
                const bool interfaces = (r[in.b].is(ScriptType::Interface) && r[in.c].is(ScriptType::Interface)) ||
                                        (r[in.b].is(ScriptType::Sound) && r[in.c].is(ScriptType::Sound)) ||
                                        (r[in.b].is(ScriptType::Room) && r[in.c].is(ScriptType::Room)) ||
                                        (r[in.b].is(ScriptType::Image) && r[in.c].is(ScriptType::Image));
                if (!interfaces && (!r[in.b].matches(ScriptType::Entity) || !r[in.c].matches(ScriptType::Entity))) return typeMismatch();
                const bool same = equalReferences(r[in.b], r[in.c]);
                r[in.a] = Value::fromBool(in.opcode == Opcode::EqRef ? same : !same);
                break;
            }
            case Opcode::LoadEnum: r[in.a] = Value::fromEnum(in.b, in.c); break;
            case Opcode::EqEnum:
            case Opcode::NeEnum: {
                SCHUIMM_REQUIRE(in.b, Enum);
                SCHUIMM_REQUIRE(in.c, Enum);
                const bool same = r[in.b].enumIndex() == r[in.c].enumIndex() && r[in.b].enumOrdinal() == r[in.c].enumOrdinal();
                r[in.a] = Value::fromBool(in.opcode == Opcode::EqEnum ? same : !same);
                break;
            }
            case Opcode::MakeVec2:
                SCHUIMM_REQUIRE(in.b, Float);
                SCHUIMM_REQUIRE(in.c, Float);
                r[in.a] = Value::fromVec2(r[in.b].asFloat(), r[in.c].asFloat());
                break;
            case Opcode::Vec2X:
                SCHUIMM_REQUIRE(in.b, Vec2);
                r[in.a] = Value::fromFloat(r[in.b].vec2X());
                break;
            case Opcode::Vec2Y:
                SCHUIMM_REQUIRE(in.b, Vec2);
                r[in.a] = Value::fromFloat(r[in.b].vec2Y());
                break;
            case Opcode::SetVec2X:
                SCHUIMM_REQUIRE(in.a, Vec2);
                SCHUIMM_REQUIRE(in.b, Float);
                r[in.a].setVec2X(r[in.b].asFloat());
                break;
            case Opcode::SetVec2Y:
                SCHUIMM_REQUIRE(in.a, Vec2);
                SCHUIMM_REQUIRE(in.b, Float);
                r[in.a].setVec2Y(r[in.b].asFloat());
                break;
            case Opcode::AddVec2:
            case Opcode::SubVec2: {
                SCHUIMM_REQUIRE(in.b, Vec2);
                SCHUIMM_REQUIRE(in.c, Vec2);
                const double sign = in.opcode == Opcode::AddVec2 ? 1.0 : -1.0;
                r[in.a] = Value::fromVec2(r[in.b].vec2X() + sign * r[in.c].vec2X(), r[in.b].vec2Y() + sign * r[in.c].vec2Y());
                break;
            }
            case Opcode::MulVec2:
                SCHUIMM_REQUIRE(in.b, Vec2);
                SCHUIMM_REQUIRE(in.c, Float);
                r[in.a] = Value::fromVec2(r[in.b].vec2X() * r[in.c].asFloat(), r[in.b].vec2Y() * r[in.c].asFloat());
                break;
            case Opcode::DivVec2: {
                SCHUIMM_REQUIRE(in.b, Vec2);
                SCHUIMM_REQUIRE(in.c, Float);
                // Component-wise float division: dividing by zero is the same error as for floats.
                const FloatResult x = divFloat(r[in.b].vec2X(), r[in.c].asFloat());
                if (x.error != ArithmeticError::None) return arithmetic(x.error);
                const FloatResult y = divFloat(r[in.b].vec2Y(), r[in.c].asFloat());
                if (y.error != ArithmeticError::None) return arithmetic(y.error);
                r[in.a] = Value::fromVec2(x.value, y.value);
                break;
            }
            case Opcode::NegVec2:
                SCHUIMM_REQUIRE(in.b, Vec2);
                r[in.a] = Value::fromVec2(-r[in.b].vec2X(), -r[in.b].vec2Y());
                break;
            case Opcode::EqVec2:
            case Opcode::NeVec2: {
                SCHUIMM_REQUIRE(in.b, Vec2);
                SCHUIMM_REQUIRE(in.c, Vec2);
                const bool same = r[in.b].vec2X() == r[in.c].vec2X() && r[in.b].vec2Y() == r[in.c].vec2Y();
                r[in.a] = Value::fromBool(in.opcode == Opcode::EqVec2 ? same : !same);
                break;
            }
            case Opcode::IntToFloat:
                SCHUIMM_REQUIRE(in.b, Int);
                r[in.a] = Value::fromFloat(static_cast<double>(r[in.b].asInt()));
                break;
            case Opcode::FloatToInt: {
                SCHUIMM_REQUIRE(in.b, Float);
                const IntResult value = floatToInt(r[in.b].asFloat());
                if (value.error != ArithmeticError::None) {
                    return fail(ScriptErrorKind::Runtime,
                                concat("Cannot convert float ", formatFloat(r[in.b].asFloat()), " to int"));
                }
                r[in.a] = Value::fromInt(value.value);
                break;
            }
            case Opcode::BoolToInt:
                SCHUIMM_REQUIRE(in.b, Bool);
                r[in.a] = Value::fromInt(r[in.b].asBool() ? 1 : 0);
                break;
            case Opcode::IntToString:
                SCHUIMM_REQUIRE(in.b, Int);
                r[in.a] = Value::fromString(formatInt(r[in.b].asInt()));
                break;
            case Opcode::FloatToString:
                SCHUIMM_REQUIRE(in.b, Float);
                r[in.a] = Value::fromString(formatFloat(r[in.b].asFloat()));
                break;
            case Opcode::BoolToString:
                SCHUIMM_REQUIRE(in.b, Bool);
                r[in.a] = Value::fromString(formatBool(r[in.b].asBool()));
                break;
            case Opcode::CheckRangeStep:
                SCHUIMM_REQUIRE(in.a, Int);
                if (r[in.a].asInt() == 0) {
                    return fail(ScriptErrorKind::Runtime, "range() step must not be zero");
                }
                break;
            case Opcode::Jump: frame.ip = in.target(); break;
            case Opcode::JumpIfTrue:
                SCHUIMM_REQUIRE(in.a, Bool);
                if (r[in.a].asBool()) frame.ip = in.target();
                break;
            case Opcode::JumpIfFalse:
                SCHUIMM_REQUIRE(in.a, Bool);
                if (!r[in.a].asBool()) frame.ip = in.target();
                break;
            case Opcode::Call: {
                const Function& callee = module.functions[in.b];
                if (co.frames_.size() >= co.limits_.maxCallDepth) {
                    return fail(ScriptErrorKind::Runtime,
                                concat("Call depth limit of ", co.limits_.maxCallDepth, " exceeded (unbounded recursion?)"));
                }
                for (std::size_t i = 0; i < callee.parameters.size(); ++i) {
                    if (!r[in.c + i].matches(callee.parameters[i])) return typeMismatch();
                }
                const std::size_t newBase = static_cast<std::size_t>(frame.base) + function.registerCount();
                const std::size_t top = newBase + callee.registerCount();
                if (top > co.limits_.maxRegisters) {
                    return fail(ScriptErrorKind::Runtime, "Script stack overflow (register limit exceeded)");
                }
                const std::uint32_t returnRegister = in.a == noRegister ? noReturnRegister : frame.base + in.a;
                const std::size_t argumentBase = static_cast<std::size_t>(frame.base) + in.c;
                const auto calleeIndex = static_cast<std::uint32_t>(in.b);
                co.registers_.resize(top); // Invalidates `r` and may move values; indices stay valid.
                for (std::size_t i = 0; i < callee.parameters.size(); ++i) {
                    co.registers_[newBase + i] = co.registers_[argumentBase + i];
                }
                co.frames_.push_back({calleeIndex, 0, static_cast<std::uint32_t>(newBase), returnRegister}); // Invalidates `frame`.
                break;
            }
            case Opcode::CallNative: {
                const NativeImport& import = module.imports[in.b];
                const NativeFunction& native = program.native(in.b);
                const std::span<const Value> arguments(r + in.c, import.parameters.size());
                for (std::size_t i = 0; i < arguments.size(); ++i) {
                    if (!arguments[i].matches(import.parameters[i])) return typeMismatch();
                }
                // Natives are host code: an exception becomes a controlled error of this
                // coroutine instead of unwinding through the VM and the scheduler.
                const bool maySuspend = co.suspension_ == Suspension::Allowed;
                const auto suspensionError = [&] {
                    return fail(ScriptErrorKind::Native, concat(native.name, "(): this handler cannot suspend"));
                };
                if (!maySuspend && native.category == NativeCategory::Suspending) return suspensionError();
                NativeResult outcome;
                NativeContext callContext = context;
                callContext.module = &module;
                callContext.argumentTypes = import.parameters;
                try {
                    outcome = native.implementation(callContext, arguments);
                    if (!maySuspend && outcome.kind == NativeResult::Kind::Await && outcome.token &&
                        outcome.token->isPending()) {
                        if (outcome.abandonCancels) outcome.token->abandon();
                        return suspensionError();
                    }
                } catch (const std::exception& exception) {
                    return fail(ScriptErrorKind::Native, concat(native.name, "(): threw an exception: ", exception.what()));
                } catch (...) {
                    return fail(ScriptErrorKind::Native, concat(native.name, "(): threw an unknown exception"));
                }
                // A cancellation requested during the call (cancel() of the running coroutine)
                // takes effect here, at the call boundary: nothing after the call runs.
                if (context.scheduler != nullptr && context.scheduler->isCancelRequested(context.coroutine)) {
                    if (outcome.token && outcome.abandonCancels) outcome.token->abandon();
                    result.outcome = RunOutcome::Cancelled;
                    return result;
                }
                if (!maySuspend && (outcome.kind == NativeResult::Kind::Wait || outcome.kind == NativeResult::Kind::Yield)) {
                    return suspensionError();
                }
                // A native with a result may await an operation (the result is the operation's
                // payload), but not wait or yield.
                const bool awaitsResult = outcome.kind == NativeResult::Kind::Await && import.returnType.kind != ScriptType::None;
                if ((outcome.kind == NativeResult::Kind::Wait || outcome.kind == NativeResult::Kind::Yield) &&
                    import.returnType.kind != ScriptType::None) {
                    if (outcome.token && outcome.abandonCancels) outcome.token->abandon();
                    return fail(ScriptErrorKind::Native,
                                concat(native.name, "(): a native function with a result cannot suspend (wait/yield)"));
                }
                switch (outcome.kind) {
                case NativeResult::Kind::Return:
                    if (import.returnType.kind != ScriptType::None) {
                        // Enum results carry only the ordinal: give them this module's enum index.
                        if (import.returnType.kind == ScriptType::Enum && outcome.value.is(ScriptType::Enum)) {
                            const std::uint32_t ordinal = outcome.value.enumOrdinal();
                            if (ordinal >= module.enums[import.returnType.enumIndex].members.size()) {
                                return fail(ScriptErrorKind::Native, concat("Native function '", native.name,
                                                                            "' returned an invalid enum ordinal ", ordinal));
                            }
                            outcome.value = Value::fromEnum(import.returnType.enumIndex, ordinal);
                        }
                        if (!outcome.value.matches(import.returnType)) {
                            return fail(ScriptErrorKind::Native,
                                        concat("Native function '", native.name, "' returned ", toString(outcome.value.type()),
                                               " instead of ", formatType(module, import.returnType)));
                        }
                        r[in.a] = std::move(outcome.value);
                    }
                    break;
                case NativeResult::Kind::Wait:
                    if (outcome.waitNanoseconds < 0) {
                        return fail(ScriptErrorKind::Native, concat("Native function '", native.name, "' requested a negative wait"));
                    }
                    result.outcome = RunOutcome::Waiting;
                    result.waitNanoseconds = outcome.waitNanoseconds;
                    return result;
                case NativeResult::Kind::Yield: result.outcome = RunOutcome::Yielded; return result;
                case NativeResult::Kind::Await: {
                    CompletionToken* token = outcome.token.get();
                    if (token == nullptr) {
                        return fail(ScriptErrorKind::Native, concat(native.name, "(): the operation is null"));
                    }
                    if (!token->isAwaitable()) {
                        return fail(ScriptErrorKind::Native, concat(native.name, "(): ", token->notAwaitableMessage()));
                    }
                    if (token->state() == CompletionToken::State::Completed) {
                        if (awaitsResult) {
                            auto value = awaitedResult(program, in.b, token->result());
                            if (!value) return fail(ScriptErrorKind::Native, std::move(value.error()));
                            r[in.a] = std::move(*value);
                        }
                        break;
                    }
                    if (const ScriptError* error = token->failure()) {
                        result.outcome = RunOutcome::Failed;
                        result.error = co.awaitError(*error);
                        return result;
                    }
                    if (token->state() == CompletionToken::State::Cancelled) {
                        result.outcome = RunOutcome::Cancelled;
                        return result;
                    }
                    if (context.scheduler == nullptr) {
                        return fail(ScriptErrorKind::Native, concat(native.name, "(): waiting for an operation needs a scheduler"));
                    }
                    result.outcome = RunOutcome::Awaiting;
                    result.token = std::move(outcome.token);
                    result.abandonCancels = outcome.abandonCancels;
                    if (awaitsResult) {
                        result.awaitResultRegister = frame.base + in.a;
                        result.awaitImport = in.b;
                    }
                    return result;
                }
                case NativeResult::Kind::Error:
                    return fail(ScriptErrorKind::Native, concat(native.name, "(): ", outcome.message));
                }
                break;
            }
            case Opcode::Spawn: {
                // A new, independent coroutine; it first runs at a later point of the scheduler's
                // order (never inside this one). Arguments were evaluated by the caller.
                const Function& callee = module.functions[in.b];
                std::vector<Value> arguments;
                arguments.reserve(callee.parameters.size());
                for (std::size_t i = 0; i < callee.parameters.size(); ++i) {
                    if (!r[in.c + i].matches(callee.parameters[i])) return typeMismatch();
                    arguments.push_back(r[in.c + i]);
                }
                if (context.scheduler == nullptr) {
                    return fail(ScriptErrorKind::Runtime, "spawn needs a scheduler");
                }
                auto spawned = context.scheduler->spawn(context.coroutine, co.program_, in.b, std::move(arguments));
                if (!spawned) {
                    return fail(ScriptErrorKind::Runtime, concat("Cannot spawn '", program.functionDisplayName(in.b), "': ",
                                                                spawned.error().message));
                }
                if (in.a != noRegister) {
                    r[in.a] = Value::fromCoroutine(*spawned);
                }
                break;
            }
            case Opcode::Return: {
                Value value;
                if (in.a != noRegister) {
                    value = std::move(r[in.a]);
                    if (!value.matches(function.returnType)) return typeMismatch();
                }
                const std::uint32_t returnRegister = frame.returnRegister;
                const std::uint32_t base = frame.base;
                co.frames_.pop_back(); // Invalidates `frame`.
                co.registers_.resize(base);
                if (co.frames_.empty()) {
                    co.result_ = std::move(value);
                    result.outcome = RunOutcome::Finished;
                    return result;
                }
                if (returnRegister != noReturnRegister) {
                    co.registers_[returnRegister] = std::move(value);
                }
                break;
            }
            case Opcode::Unreachable:
                return fail(ScriptErrorKind::Runtime, "Reached the end of a function that must return a value");
            }
#undef SCHUIMM_REQUIRE
#undef SCHUIMM_INT_OP
#undef SCHUIMM_FLOAT_OP
#undef SCHUIMM_FLOAT_CHECKED_OP
#undef SCHUIMM_COMPARE
        }
    }
};

RunResult runCoroutine(Coroutine& coroutine, InstructionBudget& budget, NativeContext& context, const TraceCallback* trace)
{
    if (!coroutine.hasFrames()) {
        RunResult result;
        result.outcome = RunOutcome::Finished;
        return result;
    }
    return Interpreter::run(coroutine, budget, context, trace);
}

RunResult runCoroutine(Coroutine& coroutine, std::uint64_t budget, NativeContext& context, const TraceCallback* trace)
{
    InstructionBudget own{budget, 0};
    return runCoroutine(coroutine, own, context, trace);
}

std::expected<Value, std::string> awaitedResult(const Program& program, std::uint32_t import, const Value& payload)
{
    const Module& module = program.module();
    const NativeImport& declaration = module.imports[import];
    const std::string& name = program.native(import).name;
    Value value = payload;
    if (declaration.returnType.kind == ScriptType::Enum && value.is(ScriptType::Enum)) {
        const std::uint32_t ordinal = value.enumOrdinal();
        if (ordinal >= module.enums[declaration.returnType.enumIndex].members.size()) {
            return std::unexpected(concat(name, "(): the operation completed with an invalid enum ordinal ", ordinal));
        }
        value = Value::fromEnum(declaration.returnType.enumIndex, ordinal);
    }
    if (!value.matches(declaration.returnType)) {
        return std::unexpected(concat(name, "(): the operation completed with ", toString(value.type()), " instead of ",
                                      formatType(module, declaration.returnType)));
    }
    return value;
}

} // namespace schuimm::script

#include "Script/Compiler/CodeGen.h"

#include "Core/Common/StringBuilder.h"
#include "Script/Bytecode/Semantics.h"

#include <cstring>
#include <map>
#include <unordered_map>

namespace schuimm::script {

namespace {

constexpr std::uint32_t maxRegisters = 0xFFFF; // noRegister (0xFFFF) is reserved.
constexpr std::uint32_t maxConstants = 0x10000;

Opcode opcodeFor(IrOp op)
{
    switch (op) {
    case IrOp::ArrayNew: return Opcode::ArrayNew;
    case IrOp::ArrayGet: return Opcode::ArrayGet;
    case IrOp::ArraySet: return Opcode::ArraySet;
    case IrOp::ArrayLength: return Opcode::ArrayLength;
    case IrOp::ArrayAppend: return Opcode::ArrayAppend;
    case IrOp::ArrayInsert: return Opcode::ArrayInsert;
    case IrOp::ArrayRemove: return Opcode::ArrayRemove;
    case IrOp::ArrayClear: return Opcode::ArrayClear;
    case IrOp::ArrayCopy: return Opcode::ArrayCopy;
    case IrOp::ArrayContains: return Opcode::ArrayContains;
    case IrOp::Move: return Opcode::Move;
    case IrOp::NegInt: return Opcode::NegInt;
    case IrOp::NegFloat: return Opcode::NegFloat;
    case IrOp::Not: return Opcode::Not;
    case IrOp::AddInt: return Opcode::AddInt;
    case IrOp::SubInt: return Opcode::SubInt;
    case IrOp::MulInt: return Opcode::MulInt;
    case IrOp::DivInt: return Opcode::DivInt;
    case IrOp::ModInt: return Opcode::ModInt;
    case IrOp::AddIntSat: return Opcode::AddIntSat;
    case IrOp::AddFloat: return Opcode::AddFloat;
    case IrOp::SubFloat: return Opcode::SubFloat;
    case IrOp::MulFloat: return Opcode::MulFloat;
    case IrOp::DivFloat: return Opcode::DivFloat;
    case IrOp::FloorDivFloat: return Opcode::FloorDivFloat;
    case IrOp::ModFloat: return Opcode::ModFloat;
    case IrOp::Concat: return Opcode::Concat;
    case IrOp::EqInt: return Opcode::EqInt;
    case IrOp::NeInt: return Opcode::NeInt;
    case IrOp::LtInt: return Opcode::LtInt;
    case IrOp::LeInt: return Opcode::LeInt;
    case IrOp::GtInt: return Opcode::GtInt;
    case IrOp::GeInt: return Opcode::GeInt;
    case IrOp::EqFloat: return Opcode::EqFloat;
    case IrOp::NeFloat: return Opcode::NeFloat;
    case IrOp::LtFloat: return Opcode::LtFloat;
    case IrOp::LeFloat: return Opcode::LeFloat;
    case IrOp::GtFloat: return Opcode::GtFloat;
    case IrOp::GeFloat: return Opcode::GeFloat;
    case IrOp::EqBool: return Opcode::EqBool;
    case IrOp::NeBool: return Opcode::NeBool;
    case IrOp::EqString: return Opcode::EqString;
    case IrOp::NeString: return Opcode::NeString;
    case IrOp::LtString: return Opcode::LtString;
    case IrOp::LeString: return Opcode::LeString;
    case IrOp::GtString: return Opcode::GtString;
    case IrOp::GeString: return Opcode::GeString;
    case IrOp::IntToFloat: return Opcode::IntToFloat;
    case IrOp::FloatToInt: return Opcode::FloatToInt;
    case IrOp::BoolToInt: return Opcode::BoolToInt;
    case IrOp::IntToString: return Opcode::IntToString;
    case IrOp::FloatToString: return Opcode::FloatToString;
    case IrOp::BoolToString: return Opcode::BoolToString;
    case IrOp::CheckRangeStep: return Opcode::CheckRangeStep;
    case IrOp::EqRef: return Opcode::EqRef;
    case IrOp::NeRef: return Opcode::NeRef;
    case IrOp::EqEnum: return Opcode::EqEnum;
    case IrOp::NeEnum: return Opcode::NeEnum;
    case IrOp::MakeVec2: return Opcode::MakeVec2;
    case IrOp::Vec2X: return Opcode::Vec2X;
    case IrOp::Vec2Y: return Opcode::Vec2Y;
    case IrOp::AddVec2: return Opcode::AddVec2;
    case IrOp::SubVec2: return Opcode::SubVec2;
    case IrOp::MulVec2: return Opcode::MulVec2;
    case IrOp::DivVec2: return Opcode::DivVec2;
    case IrOp::NegVec2: return Opcode::NegVec2;
    case IrOp::EqVec2: return Opcode::EqVec2;
    case IrOp::NeVec2: return Opcode::NeVec2;
    default: return Opcode::Nop;
    }
}

class Generator {
public:
    Generator(const IrModule& ir, Diagnostics& diagnostics)
        : ir_(ir)
        , diagnostics_(diagnostics)
    {
    }

    Module run()
    {
        for (const IrSource& source : ir_.sources) {
            module_.sources.push_back({intern(source.name), source.role});
        }
        for (const IrFunction& function : ir_.functions) {
            Function out;
            out.nameIndex = intern(function.name);
            out.source = function.source;
            for (const Type type : function.parameters) {
                out.parameters.push_back(typeRef(type));
            }
            out.returnType = typeRef(function.returnType);
            module_.functions.push_back(std::move(out));
        }
        for (std::size_t i = 0; i < ir_.functions.size(); ++i) {
            generate(ir_.functions[i], module_.functions[i]);
        }
        for (const IrVariable& variable : ir_.globals) {
            module_.globals.push_back(variableEntry(variable));
        }
        for (const IrBehaviour& behaviour : ir_.behaviours) {
            BehaviourEntry out;
            out.kind = behaviour.kind;
            out.source = behaviour.source;
            out.nameIndex = namedBehaviour(behaviour.kind) ? intern(behaviour.name) : noString;
            for (const IrHandler& handler : behaviour.handlers) {
                out.handlers.push_back({intern(handler.name), handler.function});
            }
            for (const IrVariable& variable : behaviour.variables) {
                out.variables.push_back(variableEntry(variable));
            }
            module_.behaviours.push_back(std::move(out));
        }
        if (module_.globals.size() > 0x10000) {
            fail(concat("The game declares ", module_.globals.size(), " global variables; the limit is 65536."));
        }
        for (const BehaviourEntry& behaviour : module_.behaviours) {
            if (behaviour.variables.size() > 0x10000) fail("A behaviour declares more than 65536 instance variables.");
        }
                if (module_.constants.size() > maxConstants) {
            fail(concat("The script uses ", module_.constants.size(), " distinct constants; the limit is ", maxConstants, "."));
        }
        return std::move(module_);
    }

private:
    VariableEntry variableEntry(const IrVariable& variable)
    {
        VariableEntry entry;
        entry.nameIndex = intern(variable.name);
        entry.type = typeRef(variable.type);
        const auto scalar = [&](const ConstantValue& value) {
            InitialValue initial;
            initial.boolValue = value.boolValue;
            initial.intValue = value.intValue;
            initial.x = value.floatValue;
            initial.y = value.y;
            initial.ordinal = value.ordinal;
            if (value.type == Type::String) initial.stringIndex = intern(value.text);
            return initial;
        };
        entry.initial = scalar(variable.initial);
        for (const ConstantValue& element : variable.initial.elements) entry.arrayInitial.push_back(scalar(element));
        return entry;
    }

    void fail(std::string message)
    {
        SourceRange range;
        range.begin = {0, 1, 1};
        diagnostics_.error(DiagnosticPhase::CodeGen, range, std::move(message));
    }

    std::uint32_t intern(const std::string& text)
    {
        if (const auto found = strings_.find(text); found != strings_.end()) {
            return found->second;
        }
        const auto index = static_cast<std::uint32_t>(module_.strings.size());
        module_.strings.push_back(text);
        strings_.emplace(text, index);
        return index;
    }

    std::uint16_t constant(Constant value)
    {
        // Key: type tag plus the exact bits / string index.
        std::uint64_t bits = 0;
        if (value.type == ScriptType::Int) bits = static_cast<std::uint64_t>(value.intValue);
        if (value.type == ScriptType::Float) std::memcpy(&bits, &value.floatValue, sizeof bits);
        if (value.type == ScriptType::String) bits = value.stringIndex;
        const auto key = std::make_pair(static_cast<int>(value.type), bits);
        if (const auto found = constants_.find(key); found != constants_.end()) {
            return found->second;
        }
        const auto index = static_cast<std::uint16_t>(module_.constants.size() & 0xFFFF);
        module_.constants.push_back(value);
        constants_.emplace(key, index);
        return index;
    }

    std::uint16_t nativeImport(std::uint32_t nativeIndex, const std::vector<Type>& arguments)
    {
        const IrNative& native = ir_.natives[nativeIndex];
        std::vector<Type> suffix;
        if (native.variadic) {
            suffix.assign(arguments.begin() + static_cast<std::ptrdiff_t>(native.parameters.size()), arguments.end());
        }
        const auto key = std::pair(nativeIndex, suffix);
        if (const auto found = imports_.find(key); found != imports_.end()) return found->second;
        if (module_.imports.size() >= 0x10000) {
            fail("The script uses more than 65536 distinct native call signatures.");
            return 0;
        }
        NativeImport import;
        import.nameIndex = intern(native.name);
        for (const Type type : native.parameters) import.parameters.push_back(typeRef(type));
        for (const Type type : suffix) import.parameters.push_back(typeRef(type));
        if (native.variadic) import.variadicPrefix = static_cast<std::uint8_t>(native.parameters.size());
        import.returnType = typeRef(native.returnType);
        const auto index = static_cast<std::uint16_t>(module_.imports.size());
        module_.imports.push_back(std::move(import));
        imports_.emplace(key, index);
        return index;
    }

    // The bytecode external of IR external `index`: modules list only the externals they read,
    // in order of first use, so a module does not depend on entities it never names.
    std::uint16_t externalIndex(std::uint32_t index)
    {
        if (const auto found = externals_.find(index); found != externals_.end()) return found->second;
        if (module_.externals.size() >= 0x10000) {
            fail("The script names more than 65536 authored identifiers.");
            return 0;
        }
        const IrExternal& external = ir_.externals[index];
        const auto result = static_cast<std::uint16_t>(module_.externals.size());
        module_.externals.push_back({intern(external.name), typeRef(external.type).kind});
        externals_.emplace(index, result);
        return result;
    }

    // The bytecode enum of IR enum `index`: modules list only the enums they use, in order of
    // first use.
    std::uint16_t enumIndex(std::uint32_t index)
    {
        if (const auto found = enums_.find(index); found != enums_.end()) {
            return found->second;
        }
        const IrEnum& declaration = ir_.enums[index];
        EnumEntry entry;
        entry.nameIndex = intern(declaration.name);
        entry.qualifierIndex = declaration.qualifier.empty() ? noString : intern(declaration.qualifier);
        for (const std::string& member : declaration.members) {
            entry.members.push_back(intern(member));
        }
        const auto result = static_cast<std::uint16_t>(module_.enums.size());
        module_.enums.push_back(std::move(entry));
        enums_.emplace(index, result);
        return result;
    }

    TypeRef typeRef(Type type)
    {
        if (isArray(type)) return TypeRef::arrayOf(typeRef(arrayElement(type)));
        if (isEnum(type)) {
            return TypeRef::enumType(enumIndex(enumIndexOf(type)));
        }
        return toTypeRef(type);
    }

    void generate(const IrFunction& function, Function& out)
    {
        // Dense register numbering in order of first appearance; parameters keep their slots.
        std::vector<std::uint32_t> map(function.registerCount(), noVReg);
        std::uint32_t next = 0;
        for (std::size_t p = 0; p < function.parameters.size(); ++p) {
            map[p] = next++;
        }
        const auto use = [&](VReg value) {
            if (value != noVReg && map[value] == noVReg) map[value] = next++;
        };
        for (const IrBlock& block : function.blocks) {
            for (const IrInstruction& instruction : block.instructions) {
                for (const VReg operand : instruction.operands) use(operand);
                use(instruction.dest);
            }
            use(block.terminator.value);
        }
        // Every register has one static type: register map[v] has the type of virtual register v.
        std::vector<Type> types(next, Type::Error);
        for (std::size_t v = 0; v < map.size(); ++v) {
            if (map[v] != noVReg) types[map[v]] = function.registerTypes[v];
        }
        // Calls whose arguments are not consecutive registers copy them into a scratch window.
        // A window is shared by calls with the same argument types, so its registers keep one
        // type each.
        const auto consecutive = [&](const std::vector<VReg>& arguments) {
            for (std::size_t i = 1; i < arguments.size(); ++i) {
                if (map[arguments[i]] != map[arguments[0]] + i) return false;
            }
            return true;
        };
        std::map<std::vector<Type>, std::uint32_t> windows;
        const auto argumentTypes = [&](const std::vector<VReg>& arguments) {
            std::vector<Type> key;
            for (const VReg argument : arguments) key.push_back(function.registerTypes[argument]);
            return key;
        };
        for (const IrBlock& block : function.blocks) {
            for (const IrInstruction& instruction : block.instructions) {
                if ((instruction.op == IrOp::Call || instruction.op == IrOp::CallNative || instruction.op == IrOp::Spawn) &&
                    !consecutive(instruction.operands)) {
                    std::vector<Type> key = argumentTypes(instruction.operands);
                    if (windows.count(key) == 0) {
                        windows.emplace(key, static_cast<std::uint32_t>(types.size()));
                        types.insert(types.end(), key.begin(), key.end());
                    }
                }
            }
        }
        const std::size_t total = types.size();
        if (total > maxRegisters) {
            fail(concat("Function '", displayName(function, ir_), "' needs ", total, " registers; the limit is ", maxRegisters, "."));
            return;
        }
        out.registerTypes.clear();
        for (const Type type : types) {
            out.registerTypes.push_back(typeRef(type));
        }
        const auto r = [&](VReg value) {
            return value == noVReg ? noRegister : static_cast<std::uint16_t>(map[value]);
        };

        std::vector<std::uint32_t> blockStart(function.blocks.size(), 0);
        std::vector<std::pair<std::size_t, BlockId>> patches; // instruction index -> target block
        const auto emit = [&](Opcode opcode, std::uint16_t a, std::uint16_t b, std::uint16_t c, SourcePosition position) {
            out.code.push_back({opcode, a, b, c});
            out.positions.push_back(position);
        };
        const auto emitJump = [&](Opcode opcode, std::uint16_t a, BlockId target, SourcePosition position) {
            patches.emplace_back(out.code.size(), target);
            emit(opcode, a, 0, 0, position);
        };

        for (std::size_t b = 0; b < function.blocks.size(); ++b) {
            blockStart[b] = static_cast<std::uint32_t>(out.code.size());
            const IrBlock& block = function.blocks[b];
            for (const IrInstruction& instruction : block.instructions) {
                const SourcePosition position = instruction.position;
                switch (instruction.op) {
                case IrOp::LoadInt:
                    emit(Opcode::LoadConst, r(instruction.dest),
                         constant({ScriptType::Int, instruction.intValue, 0.0, 0}), 0, position);
                    break;
                case IrOp::LoadFloat:
                    emit(Opcode::LoadConst, r(instruction.dest),
                         constant({ScriptType::Float, 0, instruction.floatValue, 0}), 0, position);
                    break;
                case IrOp::LoadString:
                    emit(Opcode::LoadConst, r(instruction.dest),
                         constant({ScriptType::String, 0, 0.0, intern(instruction.stringValue)}), 0, position);
                    break;
                case IrOp::LoadBool:
                    emit(instruction.boolValue ? Opcode::LoadTrue : Opcode::LoadFalse, r(instruction.dest), 0, 0, position);
                    break;
                case IrOp::LoadNone: emit(Opcode::LoadNone, r(instruction.dest), 0, 0, position); break;
                case IrOp::LoadNull: emit(Opcode::LoadNull, r(instruction.dest), 0, 0, position); break;
                case IrOp::LoadSelf: emit(Opcode::LoadSelf, r(instruction.dest), 0, 0, position); break;
                case IrOp::LoadExternal:
                    emit(Opcode::LoadExternal, r(instruction.dest), externalIndex(instruction.callee), 0, position);
                    break;
                case IrOp::LoadGlobal:
                case IrOp::LoadInstance:
                    emit(instruction.op == IrOp::LoadGlobal ? Opcode::LoadGlobal : Opcode::LoadInstance, r(instruction.dest),
                         static_cast<std::uint16_t>(instruction.callee), 0, position);
                    break;
                case IrOp::StoreGlobal:
                case IrOp::StoreInstance:
                    emit(instruction.op == IrOp::StoreGlobal ? Opcode::StoreGlobal : Opcode::StoreInstance,
                         static_cast<std::uint16_t>(instruction.callee), r(instruction.operands[0]), 0, position);
                    break;
                case IrOp::Call:
                case IrOp::CallNative:
                case IrOp::Spawn: {
                    const std::vector<VReg>& arguments = instruction.operands;
                    std::uint16_t first = 0;
                    if (!arguments.empty()) {
                        if (consecutive(arguments)) {
                            first = r(arguments[0]);
                        } else {
                            const auto windowBase = static_cast<std::uint16_t>(windows.at(argumentTypes(arguments)));
                            first = windowBase;
                            for (std::size_t i = 0; i < arguments.size(); ++i) {
                                emit(Opcode::Move, static_cast<std::uint16_t>(windowBase + i), r(arguments[i]), 0, position);
                            }
                        }
                    }
                    const bool native = instruction.op == IrOp::CallNative;
                    const std::uint16_t callee =
                        native ? nativeImport(instruction.callee, argumentTypes(arguments)) : static_cast<std::uint16_t>(instruction.callee);
                    const Opcode opcode = native ? Opcode::CallNative
                                                 : (instruction.op == IrOp::Spawn ? Opcode::Spawn : Opcode::Call);
                    emit(opcode, r(instruction.dest), callee, first, position);
                    break;
                }
                case IrOp::CheckRangeStep: emit(Opcode::CheckRangeStep, r(instruction.operands[0]), 0, 0, position); break;
                case IrOp::LoadEnum:
                    emit(Opcode::LoadEnum, r(instruction.dest), enumIndex(instruction.callee),
                         static_cast<std::uint16_t>(instruction.intValue), position);
                    break;
                case IrOp::SetVec2X:
                case IrOp::SetVec2Y: {
                    // The bytecode instruction sets the component in place.
                    const std::uint16_t dest = r(instruction.dest);
                    if (dest != r(instruction.operands[0])) {
                        emit(Opcode::Move, dest, r(instruction.operands[0]), 0, position);
                    }
                    emit(instruction.op == IrOp::SetVec2X ? Opcode::SetVec2X : Opcode::SetVec2Y, dest,
                         r(instruction.operands[1]), 0, position);
                    break;
                }
                case IrOp::ArraySet:
                case IrOp::ArrayAppend:
                case IrOp::ArrayInsert:
                case IrOp::ArrayRemove:
                case IrOp::ArrayClear: {
                    const auto& args = instruction.operands;
                    emit(opcodeFor(instruction.op), r(args[0]), args.size() > 1 ? r(args[1]) : 0,
                         args.size() > 2 ? r(args[2]) : 0, position);
                    break;
                }
                default: {
                    const Opcode opcode = opcodeFor(instruction.op);
                    const std::uint16_t a = r(instruction.dest);
                    const std::uint16_t b1 = instruction.operands.size() > 0 ? r(instruction.operands[0]) : 0;
                    const std::uint16_t c1 = instruction.operands.size() > 1 ? r(instruction.operands[1]) : 0;
                    emit(opcode, a, b1, c1, position);
                    break;
                }
                }
            }
            const Terminator& t = block.terminator;
            const BlockId following = static_cast<BlockId>(b + 1);
            const bool isLast = b + 1 == function.blocks.size();
            switch (t.kind) {
            case TerminatorKind::Jump:
                if (t.target != following || isLast) emitJump(Opcode::Jump, 0, t.target, t.position);
                break;
            case TerminatorKind::Branch:
                if (t.falseTarget == following && !isLast) {
                    emitJump(Opcode::JumpIfTrue, r(t.value), t.target, t.position);
                } else if (t.target == following && !isLast) {
                    emitJump(Opcode::JumpIfFalse, r(t.value), t.falseTarget, t.position);
                } else {
                    emitJump(Opcode::JumpIfTrue, r(t.value), t.target, t.position);
                    emitJump(Opcode::Jump, 0, t.falseTarget, t.position);
                }
                break;
            case TerminatorKind::Return: emit(Opcode::Return, r(t.value), 0, 0, t.position); break;
            case TerminatorKind::None:
            case TerminatorKind::Unreachable: emit(Opcode::Unreachable, 0, 0, 0, t.position); break;
            }
        }
        for (const auto& [index, target] : patches) {
            out.code[index].setTarget(blockStart[target]);
        }
    }

    const IrModule& ir_;
    Diagnostics& diagnostics_;
    Module module_;
    std::unordered_map<std::string, std::uint32_t> strings_;
    std::map<std::pair<int, std::uint64_t>, std::uint16_t> constants_;
    std::map<std::pair<std::uint32_t, std::vector<Type>>, std::uint16_t> imports_;
    std::unordered_map<std::uint32_t, std::uint16_t> enums_;
    std::unordered_map<std::uint32_t, std::uint16_t> externals_;
};

} // namespace

Module generateBytecode(const IrModule& module, Diagnostics& diagnostics)
{
    return Generator(module, diagnostics).run();
}

} // namespace schuimm::script

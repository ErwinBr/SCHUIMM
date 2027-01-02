#include "Script/Compiler/TypeChecker.h"

#include "Core/Common/StringBuilder.h"
#include "Script/Bytecode/Semantics.h"
#include "Script/Compiler/Lexer.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string_view>

namespace schuimm::script {

std::string SemanticModel::typeName(Type type) const
{
    if (isArray(type)) return concat("array[", typeName(arrayElement(type)), "]");
    if (isEnum(type) && enumIndexOf(type) < enums_.size()) {
        return enums_[enumIndexOf(type)].name;
    }
    return toString(type);
}

const ExprInfo& SemanticModel::expression(const Expr& expression) const
{
    static const ExprInfo unknown;
    const auto found = expressions_.find(&expression);
    return found != expressions_.end() ? found->second : unknown;
}

const ExprInfo* SemanticModel::findExpression(const Expr& expression) const
{
    const auto found = expressions_.find(&expression);
    return found != expressions_.end() ? &found->second : nullptr;
}

const StatementInfo& SemanticModel::statement(const Stmt& statement) const
{
    static const StatementInfo unknown;
    const auto found = statements_.find(&statement);
    return found != statements_.end() ? found->second : unknown;
}

namespace {

struct FunctionSymbol {
    CallKind kind = CallKind::Function;
    std::uint32_t index = 0;
    SourceRange declaration;
};

std::optional<Intrinsic> intrinsicFromName(std::string_view name) noexcept
{
    if (name == "int") return Intrinsic::ToInt;
    if (name == "float") return Intrinsic::ToFloat;
    if (name == "str") return Intrinsic::ToString;
    if (name == "vec2") return Intrinsic::MakeVec2;
    if (name == "len") return Intrinsic::ArrayLength;
    if (name == "append") return Intrinsic::ArrayAppend;
    if (name == "insert") return Intrinsic::ArrayInsert;
    if (name == "remove_at") return Intrinsic::ArrayRemove;
    if (name == "clear") return Intrinsic::ArrayClear;
    if (name == "copy") return Intrinsic::ArrayCopy;
    return std::nullopt;
}

// Names of types and of functions built into the language: no declaration may use them.
bool isReservedName(const std::string& name)
{
    return intrinsicFromName(name) || typeFromName(name) || name == "range" || name == "array";
}

SourceRange noRange()
{
    SourceRange range;
    range.begin = {0, 1, 1};
    return range;
}

bool isEqualityType(Type type) noexcept
{
    return type == Type::Bool || type == Type::String || type == Type::Vec2 || isEnum(type) || isReference(type) ||
           type == Type::Interface || type == Type::Sound || type == Type::Room || type == Type::Image;
}

} // namespace

ExternalNameIssue checkExternalName(const std::string& name, std::span<const NativeInterface* const> interfaces)
{
    if (!isIdentifierText(name) || isReservedName(name)) return ExternalNameIssue::Reserved;
    const auto declaredBy = [&](const NativeInterface& interface) {
        const auto named = [&](const auto& declaration) { return declaration.name == name; };
        if (std::ranges::any_of(interface.functions, named)) return ExternalNameIssue::Function;
        if (std::ranges::any_of(interface.enums, named)) return ExternalNameIssue::Enum;
        return ExternalNameIssue::None;
    };
    auto issue = declaredBy(coreInterface());
    for (const NativeInterface* interface : interfaces) {
        if (issue != ExternalNameIssue::None) break;
        if (interface != nullptr) issue = declaredBy(*interface);
    }
    return issue;
}

class TypeCheckerImpl {
public:
    TypeCheckerImpl(std::span<const SourceUnitInput> units, Diagnostics& diagnostics,
                    std::span<const NativeInterface* const> interfaces, std::span<const ExternalSymbol> externals)
        : units_(units)
        , diagnostics_(diagnostics)
        , externals_(externals)
    {
        for (const SourceUnitInput& unit : units_) {
            model_.sources_.push_back({unit.name, unit.role, unit.file});
        }
        interfaces_.push_back(&coreInterface());
        for (const NativeInterface* interface : interfaces) {
            if (interface != nullptr && interface != &coreInterface()) {
                interfaces_.push_back(interface);
            }
        }
    }

    SemanticModel run()
    {
        declareInterfaces();
        declareExternals();
        for (std::uint32_t u = 0; u < units_.size(); ++u) declareEnums(u);
        for (std::uint32_t u = 0; u < units_.size(); ++u) declareFunctions(u);
        for (std::uint32_t u = 0; u < units_.size(); ++u) declareGlobals(u);
        for (std::uint32_t u = 0; u < units_.size(); ++u) declareBehaviours(u);
        for (std::size_t i = 0; i < model_.functions_.size(); ++i) {
            checkFunction(*model_.functions_[i].declaration, i);
        }
        return std::move(model_);
    }

private:
    void error(const SourceRange& range, std::string message, std::vector<std::string> notes = {})
    {
        diagnostics_.error(DiagnosticPhase::Semantic, range, std::move(message), std::move(notes));
    }
    void warning(const SourceRange& range, std::string message, std::vector<std::string> notes = {})
    {
        diagnostics_.report(Severity::Warning, DiagnosticPhase::Semantic, range, std::move(message), std::move(notes));
    }

    [[nodiscard]] bool isReservedVariableName(const std::string& name) const
    {
        const auto intrinsic = intrinsicFromName(name);
        return (intrinsic && *intrinsic < Intrinsic::ArrayLength) || (name != "item" && name != "interface" && name != "sound" && name != "room" && name != "image" && name != "layer" && typeFromName(name)) || name == "range";
    }

    [[nodiscard]] std::string quoted(Type type) const { return concat("'", model_.typeName(type), "'"); }

    // Where `declared` is, as seen from a message about `reported`: "on line 3" in the same file,
    // "in 'Rooms/Kitchen.sch' on line 3" in another one.
    [[nodiscard]] std::string where(const SourceRange& declared, const SourceRange& reported) const
    {
        if (declared.file != reported.file) {
            for (const SourceUnitInput& unit : units_) {
                if (unit.file == declared.file && !unit.name.empty()) {
                    return concat("in '", unit.name, "' on line ", declared.begin.line);
                }
            }
        }
        return concat("on line ", declared.begin.line);
    }

    // --- Pass 0: interfaces and enums ---------------------------------------------------------
    // Interface functions and engine enums. They have no source position (line 0), which the
    // messages below use to say "built-in".
    void declareInterfaces()
    {
        std::unordered_map<std::string, std::string> interfaceNames;
        for (const NativeInterface* interface : interfaces_) {
            if (const std::string problem = checkInterface(*interface); !problem.empty()) {
                error(noRange(), concat("Native interface '", interface->name, "' is invalid: ", problem, "."));
                continue;
            }
            if (!interfaceNames.emplace(interface->name, interface->name).second) {
                error(noRange(), concat("Native interface '", interface->name, "' is supplied twice."));
                continue;
            }
            std::unordered_map<std::string, std::uint32_t> localEnums;
            for (const EnumDeclaration& declaration : interface->enums) {
                if (const auto existing = enumNames_.find(declaration.name); existing != enumNames_.end()) {
                    error(noRange(), concat("Enum '", declaration.name, "' is declared by both native interface '",
                                            model_.enums_[existing->second].qualifier, "' and '", interface->name, "'."));
                    continue;
                }
                const auto index = static_cast<std::uint32_t>(model_.enums_.size());
                model_.enums_.push_back({declaration.name, interface->name, declaration.members, {}});
                enumNames_.emplace(declaration.name, index);
                localEnums.emplace(declaration.name, index);
            }
            const auto convert = [&](const NativeType& type) {
                const ScriptType kind = type.scalarKind();
                Type scalar = fromNativeKind(kind);
                if (kind == ScriptType::Enum) {
                    const auto found = localEnums.find(type.enumName);
                    if (found == localEnums.end()) return Type::Error;
                    scalar = enumType(found->second);
                }
                return type.kind == ScriptType::Array ? arrayOf(scalar) : scalar;
            };
            for (const NativeDeclaration& declaration : interface->functions) {
                if (isReservedName(declaration.name)) {
                    error(noRange(), concat("Native function '", declaration.name, "' uses a reserved name."));
                    continue;
                }
                NativeSignature native;
                native.name = declaration.name;
                for (const NativeType& type : declaration.parameters) native.parameters.push_back(convert(type));
                native.returnType = convert(declaration.returnType);
                native.pure = declaration.pure;
                native.interfaceName = interface->name;
                native.hidden = declaration.hidden;
                native.variadic = declaration.variadic;
                auto& overloads = nativeOverloads_[native.name];
                const auto duplicate = std::find_if(overloads.begin(), overloads.end(), [&](std::uint32_t index) {
                    const auto& other = model_.natives_[index];
                    return native.parameters == other.parameters && native.variadic == other.variadic;
                });
                if (duplicate != overloads.end()) {
                    error(noRange(), concat("Function '", native.name, "' is declared by both native interface '",
                                            model_.natives_[*duplicate].interfaceName, "' and '", interface->name,
                                            "' with the same signature."));
                    continue;
                }
                const auto index = static_cast<std::uint32_t>(model_.natives_.size());
                overloads.push_back(index);
                symbols_.try_emplace(native.name, FunctionSymbol{CallKind::Native, index, {}});
                model_.natives_.push_back(std::move(native));
            }
        }
    }

    static Type fromNativeKind(ScriptType kind) noexcept
    {
        switch (kind) {
        case ScriptType::None: return Type::None;
        case ScriptType::Bool: return Type::Bool;
        case ScriptType::Int: return Type::Int;
        case ScriptType::Float: return Type::Float;
        case ScriptType::String: return Type::String;
        case ScriptType::Any: return Type::Any;
        case ScriptType::Object: return Type::Object;
        case ScriptType::Actor: return Type::Actor;
        case ScriptType::Item: return Type::Item;
        case ScriptType::Interface: return Type::Interface;
        case ScriptType::Sound: return Type::Sound;
        case ScriptType::Room: return Type::Room;
        case ScriptType::Image: return Type::Image;
        case ScriptType::Layer: return Type::Layer;
        case ScriptType::Entity: return Type::Entity;
        case ScriptType::Vec2: return Type::Vec2;
        case ScriptType::Coroutine: return Type::Coroutine;
        case ScriptType::Operation: return Type::Operation;
        case ScriptType::Enum:
        case ScriptType::Array: return Type::Error;
        }
        return Type::Error;
    }

    // Where a name is already used at the top level, for "X has the same name as ..." notes;
    // empty if it is free. Functions and natives are in symbols_, enums in enumNames_.
    [[nodiscard]] std::string describeExisting(const std::string& name, const SourceRange& reported) const
    {
        if (const auto symbol = symbols_.find(name); symbol != symbols_.end()) {
            if (symbol->second.declaration.begin.line == 0) return concat("'", name, "' is a built-in function.");
            return concat("A function '", name, "' was declared ", where(symbol->second.declaration, reported), ".");
        }
        if (const auto found = enumNames_.find(name); found != enumNames_.end()) {
            const EnumInfo& info = model_.enums_[found->second];
            if (info.isEngine()) return concat("'", name, "' is a built-in enum.");
            return concat("An enum '", name, "' was declared ", where(info.declaration, reported), ".");
        }
        if (const auto found = externalNames_.find(name); found != externalNames_.end()) {
            return externalNote(found->second);
        }
        return {};
    }

    [[nodiscard]] std::string externalNote(std::uint32_t index) const
    {
        const ExternalSemantics& external = model_.externals_[index];
        return concat("'", external.name, "' is the authored identifier of ",
                      external.origin.empty() ? std::string("an entity of the game") : external.origin,
                      "; it names that entity in every script.");
    }

    // --- External symbols ---------------------------------------------------------------------
    // Read-only names of the host (the authored identities of a game). They are declared before
    // any script declaration, so a script declaration reusing one is reported at the script.
    void declareExternals()
    {
        for (const ExternalSymbol& symbol : externals_) {
            const std::string& name = symbol.name;
            const std::string origin = symbol.origin.empty() ? std::string() : concat(" (", symbol.origin, ")");
            const bool referenceType = isEntityReference(symbol.type) || symbol.type == ScriptType::Interface || symbol.type == ScriptType::Room;
            if (!referenceType) {
                error(noRange(), concat("External symbol '", name, "'", origin, " must have a reference type, not '",
                                        toString(symbol.type), "'."));
                continue;
            }
            const ExternalNameIssue issue = checkExternalName(name, interfaces_);
            if (issue == ExternalNameIssue::Reserved) {
                error(noRange(), concat("'", name, "'", origin, " cannot be used as a script identifier."),
                      {"An identifier starts with a letter or '_', continues with letters, digits and '_', and is "
                       "not a keyword or built-in name. Rename the entity."});
                continue;
            }
            if (const auto existing = externalNames_.find(name); existing != externalNames_.end()) {
                const ExternalSemantics& first = model_.externals_[existing->second];
                error(noRange(), concat("Two entities have the identifier '", name, "'", origin, "."),
                      {concat("It also names ", first.origin.empty() ? std::string("another entity") : first.origin,
                              ". Every authored identifier must be unique in the game.")});
                continue;
            }
            if (issue != ExternalNameIssue::None) {
                error(noRange(), concat("The identifier '", name, "'", origin, " is the name of a built-in ",
                                        issue == ExternalNameIssue::Function ? "function" : "enum", "."),
                      {"Rename the entity."});
                continue;
            }
            externalNames_.emplace(name, static_cast<std::uint32_t>(model_.externals_.size()));
            model_.externals_.push_back({name, fromNativeKind(symbol.type), symbol.origin});
        }
    }

    void declareEnums(std::uint32_t u)
    {
        for (const auto& declaration : units_[u].unit->enums) {
            const std::string& name = declaration->name;
            if (isReservedName(name)) {
                error(declaration->nameRange, concat("'", name, "' is a built-in name and cannot be used as an enum name."));
                continue;
            }
            if (const std::string existing = describeExisting(name, declaration->nameRange); !existing.empty()) {
                error(declaration->nameRange, concat("Duplicate declaration of '", name, "'."), {existing});
                continue;
            }
            if (declaration->members.empty()) {
                error(declaration->nameRange, concat("Enum '", name, "' has no members."));
            }
            EnumInfo info;
            info.name = name;
            info.declaration = declaration->nameRange;
            std::unordered_map<std::string, SourceRange> members;
            for (const EnumMember& member : declaration->members) {
                if (const auto existing = members.find(member.name); existing != members.end()) {
                    error(member.range, concat("Duplicate member '", member.name, "' in enum '", name, "'."),
                          {concat("'", member.name, "' was first declared on line ", existing->second.begin.line, ".")});
                    continue;
                }
                members.emplace(member.name, member.range);
                info.members.push_back(member.name);
            }
            if (model_.enums_.size() >= maxEnumTypes) {
                error(declaration->nameRange, "Too many enums.");
                continue;
            }
            enumNames_.emplace(name, static_cast<std::uint32_t>(model_.enums_.size()));
            model_.enums_.push_back(std::move(info));
        }
    }

    // A type annotation: built-in types as written, names as enums.
    Type resolve(const TypeSyntax& syntax)
    {
        Type type = syntax.type;
        if (type == Type::Named) {
            if (const auto found = enumNames_.find(syntax.name); found != enumNames_.end()) {
                type = enumType(found->second);
            } else {
                error(syntax.range, concat("Unknown type '", syntax.name, "'."),
                      {"The types are int, float, bool, string, vec2, entity, actor, object, item, layer, interface, sound, room, "
                       "image, coroutine, operation, enums "
                       "and array[element_type]."});
                return Type::Error;
            }
        }
        if (!syntax.array || type == Type::Error) return type;
        if (!isArrayElement(toTypeRef(type).kind)) {
            error(syntax.range, "An array needs a concrete element type.");
            return Type::Error;
        }
        return arrayOf(type);
    }

    // --- Pass 1: function and extern signatures ----------------------------------------------
    void declareFunctions(std::uint32_t u)
    {
        for (const auto& function : units_[u].unit->functions) {
            const std::string& name = function->name;
            bool valid = true;
            std::vector<Type> parameters;
            for (const Parameter& parameter : function->parameters) {
                parameters.push_back(resolve(parameter.type));
            }
            const Type returnType = resolve(function->returnType);
            if (function->isExtern) {
                // The same extern declaration in several files declares one native.
                if (const auto existing = symbols_.find(name); existing != symbols_.end() &&
                    existing->second.kind == CallKind::Native && existing->second.declaration.begin.line != 0) {
                    const NativeSignature& native = model_.natives_[existing->second.index];
                    if (native.parameters != parameters || native.returnType != returnType) {
                        error(function->nameRange, concat("Conflicting declaration of native function '", name, "'."),
                              {concat("'", name, "' was declared with another signature ",
                                      where(existing->second.declaration, function->nameRange),
                                      "; every file must declare it alike.")});
                    }
                    checkParameterNames(*function);
                    continue;
                }
            }
            if (isReservedName(name)) {
                error(function->nameRange, concat("'", name, "' is a built-in name and cannot be redefined."));
                valid = false;
            } else if (const auto existing = symbols_.find(name); existing != symbols_.end()) {
                if (existing->second.kind == CallKind::Native && existing->second.declaration.begin.line == 0) {
                    error(function->nameRange, concat("'", name, "' is a built-in function and cannot be redefined."),
                          {concat("It is declared by the native interface '",
                                  model_.natives_[existing->second.index].interfaceName,
                                  "', which every script of this kind can call without declaring it.")});
                } else {
                    error(function->nameRange, concat("Duplicate declaration of function '", name, "'."),
                          {concat("'", name, "' was first declared ", where(existing->second.declaration, function->nameRange),
                                  ".")});
                }
                valid = false;
            } else if (const std::string other = describeExisting(name, function->nameRange); !other.empty()) {
                error(function->nameRange,
                      concat("Function '", name, "' has the same name as ",
                             externalNames_.count(name) != 0 ? "an authored identifier." : "an enum."),
                      {other});
                valid = false;
            }
            checkParameterNames(*function);
            if (function->isExtern) {
                NativeSignature native;
                native.name = name;
                native.parameters = parameters;
                native.returnType = returnType;
                const auto index = static_cast<std::uint32_t>(model_.natives_.size());
                model_.natives_.push_back(std::move(native));
                if (valid) {
                    symbols_[name] = {CallKind::Native, index, function->nameRange};
                }
            } else {
                FunctionSemantics semantics;
                semantics.declaration = function.get();
                semantics.source = u;
                semantics.parameters = std::move(parameters);
                semantics.returnType = returnType;
                const auto functionIndex = static_cast<std::uint32_t>(model_.functions_.size());
                model_.functions_.push_back(std::move(semantics));
                if (valid) {
                    symbols_[name] = {CallKind::Function, functionIndex, function->nameRange};
                }
            }
        }
    }

    void checkParameterNames(const FunctionDecl& function)
    {
        for (std::size_t p = 0; p < function.parameters.size(); ++p) {
            for (std::size_t q = 0; q < p; ++q) {
                if (function.parameters[p].name == function.parameters[q].name) {
                    error(function.parameters[p].nameRange, concat("Duplicate parameter '", function.parameters[p].name, "'."));
                }
            }
        }
    }

    // --- Persistent variables ------------------------------------------------------------------
    // A constant expression, syntactically: a literal, a negated number, Enum.MEMBER or
    // vec2(number, number). Only these may initialise global and instance variables.
    [[nodiscard]] bool isConstantSyntax(const Expr& e) const
    {
        const auto number = [](const Expr& n) {
            const Expr* x = &n;
            if (x->kind == ExprKind::Unary && x->unaryOp == UnaryOp::Negate) x = x->left.get();
            return x->kind == ExprKind::IntLiteral || x->kind == ExprKind::FloatLiteral;
        };
        switch (e.kind) {
        case ExprKind::IntLiteral:
        case ExprKind::FloatLiteral:
        case ExprKind::StringLiteral:
        case ExprKind::BoolLiteral:
        case ExprKind::NoneLiteral: return true;
        case ExprKind::ArrayLiteral:
            return std::all_of(e.arguments.begin(), e.arguments.end(), [&](const auto& element) {
                return element->kind != ExprKind::ArrayLiteral && isConstantSyntax(*element);
            });
        case ExprKind::Unary: return number(e);
        case ExprKind::Member: return e.left->kind == ExprKind::Name && enumNames_.count(e.left->text) != 0;
        case ExprKind::Call:
            return e.text == "vec2" && e.arguments.size() == 2 && number(*e.arguments[0]) && number(*e.arguments[1]);
        default: return false;
        }
    }

    // The value of a type-checked constant expression, converted to `type`.
    [[nodiscard]] ConstantValue evaluateConstant(const Expr& e, Type type) const
    {
        const auto numberOf = [](const Expr& n) {
            const bool negate = n.kind == ExprKind::Unary;
            const Expr& literal = negate ? *n.left : n;
            const double value =
                literal.kind == ExprKind::FloatLiteral ? literal.floatValue : static_cast<double>(literal.intValue);
            return negate ? -value : value;
        };
        ConstantValue value = defaultValue(type);
        switch (e.kind) {
        case ExprKind::ArrayLiteral:
            for (const auto& element : e.arguments) value.elements.push_back(evaluateConstant(*element, arrayElement(type)));
            break;
        case ExprKind::IntLiteral:
            value.intValue = e.intValue;
            value.floatValue = static_cast<double>(e.intValue);
            break;
        case ExprKind::FloatLiteral: value.floatValue = e.floatValue; break;
        case ExprKind::StringLiteral: value.text = e.text; break;
        case ExprKind::BoolLiteral: value.boolValue = e.boolValue; break;
        case ExprKind::Unary:
            if (e.left->kind == ExprKind::IntLiteral) {
                value.intValue = negInt(e.left->intValue).value;
                value.floatValue = -static_cast<double>(e.left->intValue);
            } else {
                value.floatValue = -e.left->floatValue;
            }
            break;
        case ExprKind::Member: value.ordinal = model_.expression(e).enumMember; break;
        case ExprKind::Call:
            value.floatValue = numberOf(*e.arguments[0]);
            value.y = numberOf(*e.arguments[1]);
            break;
        default: break; // None: the null value.
        }
        return value;
    }

    // "var name[: type] [= constant]" at the top level or in a behaviour: its type and initial
    // value (type Error after an error).
    PersistentVariable persistent(const Stmt& statement, std::uint32_t source, const char* what)
    {
        PersistentVariable variable;
        variable.name = statement.name;
        variable.declaration = statement.nameRange;
        variable.source = source;
        Type declared = statement.annotation ? resolve(*statement.annotation) : Type::Error;
        if (!statement.value) {
            variable.type = declared;
            variable.initial = defaultValue(declared);
            return variable;
        }
        const Expr& value = *statement.value;
        if (!isConstantSyntax(value)) {
            error(value.range, concat("The initial value of ", what, " '", statement.name, "' must be a constant."),
                  {"Use a literal, a negative number, an enum member, vec2(x, y) with numbers or None. Compute other "
                   "values in a handler, e.g. the room's init()."});
            variable.type = declared;
            variable.initial = defaultValue(declared);
            return variable;
        }
        const Type type = checkExpression(value, declared);
        if (!statement.annotation) {
            declared = type;
            if (type == Type::Null) {
                error(value.range, concat("The type of ", what, " '", statement.name, "' cannot be inferred from None."),
                      {concat("Write the type: 'var ", statement.name, ": actor = None'.")});
                declared = Type::Error;
            }
        } else if (type == Type::Error) {
            declared = Type::Error;
        } else if (!convertTo(value, type, declared)) {
            error(value.range, concat("Cannot assign a value of type ", quoted(type), " to ", what, " '", statement.name,
                                      "' of type ", quoted(declared), "."));
            declared = Type::Error;
        }
        variable.type = declared;
        variable.initial = declared == Type::Error ? defaultValue(declared) : evaluateConstant(value, declared);
        return variable;
    }

    void declareGlobals(std::uint32_t u)
    {
        for (const auto& statement : units_[u].unit->variables) {
            const std::string& name = statement->name;
            const SourceRange& at = statement->nameRange;
            bool valid = true;
            if (isReservedVariableName(name) || name == "self") {
                error(at, concat("'", name, "' is a built-in name and cannot be used as a variable name."));
                valid = false;
            } else if (const auto existing = globalNames_.find(name); existing != globalNames_.end()) {
                error(at, concat("Duplicate declaration of global variable '", name, "'."),
                      {concat("'", name, "' was first declared ", where(model_.globals_[existing->second].declaration, at),
                              "; a global variable exists once in the whole game.")});
                valid = false;
            } else if (const std::string other = describeExisting(name, at); !other.empty()) {
                error(at, concat("Global variable '", name, "' has the same name as ",
                                 symbols_.count(name) != 0  ? "a function."
                                 : enumNames_.count(name) != 0 ? "an enum."
                                                              : "an authored identifier."),
                      {other});
                valid = false;
            }
            PersistentVariable variable = persistent(*statement, u, "global variable");
            if (valid) {
                globalNames_.emplace(name, static_cast<std::uint32_t>(model_.globals_.size()));
                model_.globals_.push_back(std::move(variable));
            }
        }
    }

    // The instance variables of a behaviour.
    void declareInstanceVariables(const std::vector<std::unique_ptr<Stmt>>& statements, std::uint32_t source,
                                  BehaviourSemantics& behaviour)
    {
        for (const auto& statement : statements) {
            const std::string& name = statement->name;
            const SourceRange& at = statement->nameRange;
            bool valid = true;
            if (isReservedVariableName(name) || name == "self") {
                error(at, concat("'", name, "' is a built-in name and cannot be used as a variable name."));
                valid = false;
            } else if (symbols_.count(name) != 0) {
                error(at, concat("'", name, "' is the name of a function and cannot be used as a variable name."));
                valid = false;
            } else if (enumNames_.count(name) != 0) {
                error(at, concat("'", name, "' is the name of an enum and cannot be used as a variable name."));
                valid = false;
            } else {
                for (const PersistentVariable& other : behaviour.variables) {
                    if (other.name == name) {
                        error(at, concat("Duplicate declaration of variable '", name, "'."),
                              {concat("'", name, "' was first declared on line ", other.declaration.begin.line, ".")});
                        valid = false;
                        break;
                    }
                }
            }
            if (valid) {
                if (const auto global = globalNames_.find(name); global != globalNames_.end()) {
                    warning(at, concat("Instance variable '", name, "' shadows the global variable '", name, "'."),
                            {concat("The global variable is declared ",
                                    where(model_.globals_[global->second].declaration, at), ". Here '", name,
                                    "' means the instance variable; rename one of them to use both.")});
                } else if (const auto external = externalNames_.find(name); external != externalNames_.end()) {
                    warning(at, concat("Instance variable '", name, "' shadows the authored identifier '", name, "'."),
                            {externalNote(external->second),
                             concat("Here '", name, "' means the instance variable; rename it to use both.")});
                }
            }
            PersistentVariable variable = persistent(*statement, source, "instance variable");
            if (valid) behaviour.variables.push_back(std::move(variable));
        }
    }

    // Behaviour declarations and their handlers. Object names are unique per room script and do
    // not enter the game-wide namespace (two rooms may each have a "door"); handler names are
    // scoped to their behaviour.
    void declareBehaviours(std::uint32_t u)
    {
        const SourceUnitInput& input = units_[u];
        std::unordered_map<std::string, SourceRange> objectNames;
        std::array<const SourceRange*, behaviourKindCount> unnamed{};
        const char* const roleName = input.role == ScriptRole::Actor  ? "an actor"
                                     : input.role == ScriptRole::Item ? "an item"
                                     : input.role == ScriptRole::Interface ? "an interface"
                                     : input.role == ScriptRole::Room ? "a room"
                                                                      : "a global";
        for (const auto& declaration : input.unit->behaviours) {
            const BehaviourDecl& object = *declaration;
            if (object.kind != BehaviourKind::Object) {
                const char* const kind = toString(object.kind);
                const SourceRange*& previous = unnamed[static_cast<std::size_t>(object.kind)];
                if (input.role != behaviourRole(object.kind)) {
                    const char* note = object.kind == BehaviourKind::Room
                        ? "A room's behaviour is declared in the script its room resource refers to."
                        : object.kind == BehaviourKind::Actor
                            ? "An actor's behaviour is declared in the script its actor resource refers to; room "
                              "scripts cannot declare actor handlers."
                            : "Declare the behaviour in the script referenced by its resource.";
                    error(object.nameRange, concat("'", kind, ":' declarations belong in ", kind,
                                                   " scripts; this is ", roleName, " script."), {note});
                } else if (previous != nullptr) {
                    error(object.nameRange, concat("A script has at most one '", kind, ":' declaration."),
                          {concat("The first one is on line ", previous->begin.line, "; put all its handlers and "
                                  "variables there.")});
                } else {
                    previous = &object.nameRange;
                }
            } else if (input.role != ScriptRole::Room && input.role != ScriptRole::Interface) {
                error(object.nameRange, concat("Object declarations belong in room or interface scripts; this is ", roleName, " script."),
                      {"Declare the object's handlers in the script of the room that contains it."});
            }
            if (object.kind != BehaviourKind::Object) {
                // Unnamed: nothing more to check about the name.
            } else if (isReservedName(object.name)) {
                error(object.nameRange, concat("'", object.name, "' is a built-in name and cannot be used as an object name."));
            } else if (const auto existing = objectNames.find(object.name); existing != objectNames.end()) {
                error(object.nameRange, concat("Duplicate declaration of object '", object.name, "'."),
                      {concat("'", object.name, "' was first declared on line ", existing->second.begin.line,
                              "; put all handlers of an object in one declaration.")});
            } else {
                objectNames.emplace(object.name, object.nameRange);
            }
            const auto behaviourIndex = static_cast<std::uint32_t>(model_.behaviours_.size());
            BehaviourSemantics semantics;
            semantics.kind = object.kind == BehaviourKind::Object && input.role == ScriptRole::Interface
                ? BehaviourKind::InterfaceObject : object.kind;
            semantics.source = u;
            semantics.declaration = &object;
            semantics.name = object.name;
            declareInstanceVariables(object.variables, u, semantics);
            std::unordered_map<std::string, SourceRange> handlerNames;
            for (const auto& handler : object.handlers) {
                checkParameterNames(*handler);
                const auto functionIndex = static_cast<std::uint32_t>(model_.functions_.size());
                FunctionSemantics function;
                function.declaration = handler.get();
                function.source = u;
                function.behaviour = behaviourIndex;
                for (const Parameter& parameter : handler->parameters) {
                    function.parameters.push_back(resolve(parameter.type));
                }
                function.returnType = resolve(handler->returnType);
                model_.functions_.push_back(std::move(function));
                if (isReservedName(handler->name)) {
                    error(handler->nameRange, concat("'", handler->name, "' is a built-in name and cannot be used as a handler name."));
                } else if (const auto existing = handlerNames.find(handler->name); existing != handlerNames.end()) {
                    error(handler->nameRange,
                          concat("Duplicate handler '", handler->name, "' in ", behaviourLabel(semantics), "."),
                          {concat("'", handler->name, "' was first declared on line ", existing->second.begin.line, ".")});
                } else {
                    handlerNames.emplace(handler->name, handler->nameRange);
                    semantics.handlers.push_back({handler->name, functionIndex});
                    if (const auto global = symbols_.find(handler->name);
                        global != symbols_.end() && global->second.kind == CallKind::Function) {
                        warning(handler->nameRange,
                                concat("Handler '", handler->name, "' shadows the global function '", handler->name, "'."),
                                {concat("The global function is declared ", where(global->second.declaration, handler->nameRange),
                                        ". Inside ", behaviourLabel(semantics), " a call of '", handler->name,
                                        "' calls the handler; rename one of them to call both.")});
                    }
                }
            }
            model_.behaviours_.push_back(std::move(semantics));
        }
    }

    // "object 'blender'", "the room declaration" (messages).
    [[nodiscard]] static std::string behaviourLabel(const BehaviourSemantics& behaviour)
    {
        if (namedBehaviour(behaviour.kind)) return concat("object '", behaviour.name, "'");
        return concat("the ", toString(behaviour.kind), " declaration");
    }

    // "blender.use" for handlers, "use" for global functions (messages only).
    [[nodiscard]] std::string displayName(const FunctionDecl& function) const
    {
        if (current_ != nullptr && current_->isHandler()) {
            const BehaviourSemantics& behaviour = model_.behaviours_[current_->behaviour];
            return concat(namedBehaviour(behaviour.kind) ? behaviour.name : toString(behaviour.kind), ".",
                          function.name);
        }
        return function.name;
    }

    // --- Pass 2: function bodies -------------------------------------------------------------
    void checkFunction(const FunctionDecl& function, std::size_t index)
    {
        current_ = &model_.functions_[index];
        scopes_.clear();
        scopes_.emplace_back();
        for (std::size_t p = 0; p < function.parameters.size(); ++p) {
            const Parameter& parameter = function.parameters[p];
            if (scopes_.back().count(parameter.name) == 0) {
                declareVariable(parameter.name, current_->parameters[p], parameter.nameRange, true);
            }
        }
        if (function.body) {
            const Type returnType = current_->returnType;
            checkBlock(*function.body, function);
            if (returnType != Type::None && returnType != Type::Error && !alwaysReturns(*function.body)) {
                error(function.nameRange,
                      concat("Function '", displayName(function), "' must return a value of type ", quoted(returnType),
                             " on every path."),
                      {"Add a 'return' statement at the end of the function."});
            }
        }
        current_ = nullptr;
    }

    std::uint32_t declareVariable(const std::string& name, Type type, SourceRange range, bool isParameter)
    {
        if (symbols_.count(name) != 0 || isReservedVariableName(name)) {
            error(range, concat("'", name, "' is the name of a function and cannot be used as a variable name."));
        } else if (enumNames_.count(name) != 0) {
            error(range, concat("'", name, "' is the name of an enum and cannot be used as a variable name."));
        }
        if (name != "self") {
            const char* kind = isParameter ? "Parameter '" : "Variable '";
            if (const auto instance = findInstanceVariable(name)) {
                const PersistentVariable& shadowed = model_.behaviours_[current_->behaviour].variables[*instance];
                warning(range, concat(kind, name, "' shadows the instance variable '", name, "'."),
                        {concat("The instance variable is declared on line ", shadowed.declaration.begin.line,
                                ". Here '", name, "' means the new variable; rename it to use both.")});
            } else if (const auto global = globalNames_.find(name); global != globalNames_.end()) {
                warning(range, concat(kind, name, "' shadows the global variable '", name, "'."),
                        {concat("The global variable is declared ", where(model_.globals_[global->second].declaration, range),
                                ". Here '", name, "' means the new variable; assign the global one without 'var', or "
                                "rename this one to use both.")});
            } else if (const auto external = externalNames_.find(name); external != externalNames_.end()) {
                warning(range, concat(kind, name, "' shadows the authored identifier '", name, "'."),
                        {externalNote(external->second),
                         concat("Here '", name, "' means the new variable; rename it to use both.")});
            }
        }
        const auto index = static_cast<std::uint32_t>(current_->variables.size());
        current_->variables.push_back({name, type, range, isParameter});
        scopes_.back()[name] = index;
        return index;
    }

    // An instance variable of the behaviour the current function belongs to.
    [[nodiscard]] std::optional<std::uint32_t> findInstanceVariable(const std::string& name) const
    {
        if (current_ == nullptr || !current_->isHandler()) return std::nullopt;
        const std::vector<PersistentVariable>& variables = model_.behaviours_[current_->behaviour].variables;
        for (std::size_t i = 0; i < variables.size(); ++i) {
            if (variables[i].name == name) return static_cast<std::uint32_t>(i);
        }
        return std::nullopt;
    }

    struct VariableRef {
        VariableStorage storage = VariableStorage::Local;
        std::uint32_t index = 0;
        Type type = Type::Error;
        SourceRange declaration;
    };

    // Name resolution of variables (Language.md §7): the function's own variables and
    // parameters, then the instance variables of its behaviour, then the global variables.
    [[nodiscard]] std::optional<VariableRef> lookupAny(const std::string& name) const
    {
        if (current_ != nullptr) {
            if (const auto local = lookupVariable(name)) {
                const VariableInfo& info = current_->variables[*local];
                return VariableRef{VariableStorage::Local, *local, info.type, info.declaration};
            }
            if (const auto instance = findInstanceVariable(name)) {
                const PersistentVariable& info = model_.behaviours_[current_->behaviour].variables[*instance];
                return VariableRef{VariableStorage::Instance, *instance, info.type, info.declaration};
            }
        }
        if (const auto global = globalNames_.find(name); global != globalNames_.end()) {
            const PersistentVariable& info = model_.globals_[global->second];
            return VariableRef{VariableStorage::Global, global->second, info.type, info.declaration};
        }
        if (const auto external = externalNames_.find(name); external != externalNames_.end()) {
            return VariableRef{VariableStorage::External, external->second, model_.externals_[external->second].type, noRange()};
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<std::uint32_t> lookupVariable(const std::string& name) const
    {
        for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
            if (const auto found = scope->find(name); found != scope->end()) {
                return found->second;
            }
        }
        return std::nullopt;
    }

    void checkBlock(const Block& block, const FunctionDecl& function)
    {
        scopes_.emplace_back();
        for (const auto& statement : block.statements) {
            checkStatement(*statement, function);
        }
        scopes_.pop_back();
    }

    void requireBool(const Expr& condition, const char* what)
    {
        const Type type = checkExpression(condition);
        if (type != Type::Bool && type != Type::Error) {
            error(condition.range, concat("The ", what, " must be of type 'bool', got ", quoted(type), "."),
                  {"There is no implicit conversion to bool; compare explicitly, e.g. 'count > 0'."});
        }
    }

    // Checks that `value` (already checked, of type `from`) fits `to`; marks int -> float widening.
    bool convertTo(const Expr& value, Type from, Type to)
    {
        if (!isAssignable(from, to)) {
            return false;
        }
        if (from == Type::Int && to == Type::Float) {
            model_.expressions_[&value].widenToFloat = true;
        }
        if (from == Type::Null && to != Type::Error) {
            model_.expressions_[&value].type = to; // None becomes the null value of the target type.
        }
        return true;
    }

    void checkStatement(const Stmt& statement, const FunctionDecl& function)
    {
        switch (statement.kind) {
        case StmtKind::Pass: return;
        case StmtKind::Expression: {
            const Expr& value = *statement.value;
            checkExpression(value);
            if (value.kind != ExprKind::Call && value.kind != ExprKind::Spawn && value.kind != ExprKind::Error) {
                std::vector<std::string> notes;
                if (value.kind == ExprKind::Binary && value.binaryOp == BinaryOp::Equal && value.left->kind == ExprKind::Name) {
                    notes.push_back("Use '=' to assign a value; '==' compares.");
                }
                error(value.range, "This expression has no effect; only function calls and spawn can be used as statements.",
                      std::move(notes));
            }
            return;
        }
        case StmtKind::Assign: checkAssignment(statement); return;
        case StmtKind::IndexAssign: {
            const Type element = checkExpression(*statement.indexTarget);
            const Type value = checkExpression(*statement.value, element);
            if (!convertTo(*statement.value, value, element)) {
                error(statement.value->range, concat("Cannot assign ", quoted(value), " to array element of type ", quoted(element), "."));
            }
            return;
        }
        case StmtKind::If:
            for (const IfBranch& branch : statement.branches) {
                requireBool(*branch.condition, "condition");
                checkBlock(*branch.body, function);
            }
            if (statement.elseBlock) {
                checkBlock(*statement.elseBlock, function);
            }
            return;
        case StmtKind::While:
            requireBool(*statement.value, "loop condition");
            checkBlock(*statement.body, function);
            return;
        case StmtKind::For: {
            Type element = Type::Int;
            if (statement.value) {
                const Type array = checkExpression(*statement.value);
                if (isArray(array)) {
                    element = arrayElement(array);
                } else {
                    if (array != Type::Error) error(statement.value->range, "A for loop needs an array or range(...).");
                    element = Type::Error;
                }
            }
            for (const auto& argument : statement.rangeArguments) {
                const Type type = checkExpression(*argument);
                if (type != Type::Int && type != Type::Error) {
                    error(argument->range, concat("range() arguments must be of type 'int', got ", quoted(type), "."));
                }
            }
            scopes_.emplace_back();
            StatementInfo info;
            if (const auto existing = lookupVariable(statement.name)) {
                error(statement.nameRange, concat("Loop variable '", statement.name, "' shadows an existing variable."),
                      {concat("'", statement.name, "' was declared on line ",
                              current_->variables[*existing].declaration.begin.line, "; choose another name.")});
            }
            info.variable = declareVariable(statement.name, element, statement.nameRange, false);
            info.declares = true;
            model_.statements_[&statement] = info;
            checkBlock(*statement.body, function);
            scopes_.pop_back();
            return;
        }
        case StmtKind::Return: {
            const Type returnType = current_->returnType;
            if (!statement.value) {
                if (returnType != Type::None && returnType != Type::Error) {
                    error(statement.range, concat("Function '", function.name, "' must return a value of type ",
                                                  quoted(returnType), "."));
                }
                return;
            }
            const Type type = checkExpression(*statement.value, returnType);
            if (returnType == Type::None) {
                if (type != Type::None && type != Type::Null && type != Type::Error) {
                    error(statement.value->range, concat("Function '", function.name, "' has no return type and cannot return a value."),
                          {concat("Declare the return type: 'func ", function.name, "(...) -> ", model_.typeName(type), ":'.")});
                }
                return;
            }
            if (!convertTo(*statement.value, type, returnType)) {
                error(statement.value->range, concat("Cannot return a value of type ", quoted(type), " from function '",
                                                     function.name, "', which returns ", quoted(returnType), "."));
            }
            return;
        }
        }
    }

    void checkAssignment(const Stmt& statement)
    {
        const auto existing = statement.declaration ? std::nullopt : lookupAny(statement.name);
        const Type annotated = statement.annotation ? resolve(*statement.annotation) : Type::Error;
        const Type expected = existing ? existing->type : annotated;
        const Type type = statement.value ? checkExpression(*statement.value, expected) : Type::Error;
        StatementInfo info;
        const auto noValue = [&]() {
            error(statement.value->range, "Cannot assign a value of type 'None': the expression has no value.");
        };
        if (statement.declaration) {
            if (const auto local = lookupVariable(statement.name)) {
                const VariableInfo& previous = current_->variables[*local];
                error(statement.nameRange,
                      concat(previous.isParameter ? "Parameter '" : "Variable '", statement.name, "' is already declared."),
                      {concat("It was declared on line ", previous.declaration.begin.line,
                              "; assign it without 'var' to change it, or choose another name.")});
                return;
            }
            Type declared = statement.annotation ? annotated : type;
            if (!statement.value) {
                // "var name: type": the type's default value.
            } else if (type == Type::None) {
                noValue();
                if (!statement.annotation) declared = Type::Error;
            } else if (!statement.annotation && type == Type::Null) {
                error(statement.value->range, concat("The type of variable '", statement.name, "' cannot be inferred from None."),
                      {concat("Write the type: 'var ", statement.name, ": actor = None'.")});
                declared = Type::Error;
            } else if (!convertTo(*statement.value, type, declared)) {
                error(statement.value->range, concat("Cannot assign a value of type ", quoted(type), " to variable '",
                                                     statement.name, "' of type ", quoted(declared), "."));
            }
            info.variable = declareVariable(statement.name, declared, statement.nameRange, false);
            info.declares = true;
            model_.statements_[&statement] = info;
            return;
        }
        if (!existing) {
            std::vector<std::string> notes;
            if (statement.member.empty()) {
                notes.push_back(concat("Declare a new variable with 'var ", statement.name, " = ...'."));
            }
            error(statement.nameRange, concat("Undefined variable '", statement.name, "'."), std::move(notes));
            // Declared anyway (as the value's type), so later uses do not report it again.
            const Type guess = type == Type::None || type == Type::Null ? Type::Error : type;
            info.variable = declareVariable(statement.name, guess, statement.nameRange, false);
            info.declares = true;
            model_.statements_[&statement] = info;
            return;
        }
        if (existing->storage == VariableStorage::External) {
            error(statement.nameRange, concat("Cannot assign to '", statement.name, "': it is an authored identifier."),
                  {externalNote(existing->index),
                   concat("To keep a reference, declare a variable: 'var my_", statement.name, " = ", statement.name, "'.")});
            return;
        }
        info.variable = existing->index;
        info.storage = existing->storage;
        const Type variableType = existing->type;
        if (!statement.member.empty()) {
            if (variableType != Type::Vec2 && variableType != Type::Error) {
                error(statement.memberRange, concat("Variable '", statement.name, "' of type ", quoted(variableType),
                                                    " has no component '", statement.member, "'."));
            } else if (statement.member != "x" && statement.member != "y") {
                error(statement.memberRange, concat("A vec2 has components 'x' and 'y', not '", statement.member, "'."));
            } else if (type == Type::None) {
                noValue();
            } else if (!convertTo(*statement.value, type, Type::Float)) {
                error(statement.value->range, concat("Cannot assign a value of type ", quoted(type), " to component '",
                                                     statement.member, "' of type 'float'."));
            }
            info.component = true;
            info.componentIndex = statement.member == "y" ? 1 : 0;
            model_.statements_[&statement] = info;
            return;
        }
        if (type == Type::None) {
            noValue();
        } else if (!convertTo(*statement.value, type, variableType)) {
            error(statement.value->range, concat("Cannot assign a value of type ", quoted(type), " to variable '",
                                                 statement.name, "' of type ", quoted(variableType), "."),
                  {concat("'", statement.name, "' was declared as ", quoted(variableType), " ",
                          where(existing->declaration, statement.nameRange), ".")});
        }
        model_.statements_[&statement] = info;
    }

    // --- Expressions --------------------------------------------------------------------------
    Type record(const Expr& expression, ExprInfo info)
    {
        const Type type = info.type;
        ExprInfo& slot = model_.expressions_[&expression];
        const bool widen = slot.widenToFloat;
        slot = info;
        slot.widenToFloat = widen;
        return type;
    }

    Type inferredElement(const Expr& literal) const
    {
        Type element = Type::Error;
        for (const auto& item : literal.arguments) {
            const Type type = model_.expression(*item).type;
            if (type == Type::Null) continue;
            if (!isArrayElement(toTypeRef(type).kind)) return Type::Error;
            if (element == Type::Error || isAssignable(element, type)) {
                element = type;
            } else if (isReference(element) && isReference(type)) {
                element = Type::Entity;
            } else if (!isAssignable(type, element)) {
                return Type::Error;
            }
        }
        return element;
    }

    Type checkArrayLiteral(const Expr& literal, Type expected)
    {
        for (const auto& item : literal.arguments) {
            if (!model_.findExpression(*item)) checkExpression(*item);
        }
        const Type element = isArray(expected) ? arrayElement(expected) : inferredElement(literal);
        if (element == Type::Error) {
            error(literal.range, "Cannot infer a common array element type. Declare the type or use compatible elements.");
            return record(literal, {});
        }
        for (const auto& item : literal.arguments) {
            const Type type = model_.expression(*item).type;
            if (!convertTo(*item, type, element)) {
                error(item->range, concat("Array element has type ", quoted(type), ", expected ", quoted(element), "."));
            }
        }
        ExprInfo info;
        info.type = arrayOf(element);
        return record(literal, info);
    }

    Type checkExpression(const Expr& expression, Type expected = Type::Error)
    {
        ExprInfo info;
        switch (expression.kind) {
        case ExprKind::ArrayLiteral: return checkArrayLiteral(expression, expected);
        case ExprKind::Index: {
            const Type array = checkExpression(*expression.left);
            const Type index = checkExpression(*expression.right);
            if (!isArray(array) && array != Type::Error) error(expression.left->range, "Indexing requires an array.");
            if (index != Type::Int && index != Type::Error) error(expression.right->range, "Array indices must have type 'int'.");
            info.type = isArray(array) ? arrayElement(array) : Type::Error;
            break;
        }
        case ExprKind::Error: info.type = Type::Error; break;
        case ExprKind::IntLiteral: info.type = Type::Int; break;
        case ExprKind::FloatLiteral: info.type = Type::Float; break;
        case ExprKind::StringLiteral: info.type = Type::String; break;
        case ExprKind::BoolLiteral: info.type = Type::Bool; break;
        case ExprKind::NoneLiteral: info.type = Type::Null; break;
        case ExprKind::Name: return checkName(expression);
        case ExprKind::Self: {
            // The entity the behaviour instance runs for: an object or an actor reference.
            const BehaviourSemantics* behaviour =
                current_ != nullptr && current_->isHandler() ? &model_.behaviours_[current_->behaviour] : nullptr;
            if (behaviour == nullptr) {
                error(expression.range, "'self' is only available inside actor, object, item and interface handlers.",
                      {"A global function runs for no entity: pass the actor or object it needs as a parameter, "
                       "e.g. 'func greet(character: actor):'."});
                info.type = Type::Error;
            } else if (behaviour->kind == BehaviourKind::Room) {
                error(expression.range, "'self' is not available in room handlers.",
                      {"A room is not an entity; get its actors and objects with get_actor(\"id\") and get_object(\"id\")."});
                info.type = Type::Error;
            } else {
                info.type = fromNativeKind(behaviourSelfType(behaviour->kind));
            }
            break;
        }
        case ExprKind::Unary: return checkUnary(expression);
        case ExprKind::Binary: return checkBinary(expression);
        case ExprKind::Call: return checkCall(expression);
        case ExprKind::Member: return checkMember(expression);
        case ExprKind::Spawn: return checkSpawn(expression);
        }
        return record(expression, info);
    }

    Type checkName(const Expr& expression)
    {
        ExprInfo info;
        if (const auto variable = lookupAny(expression.text)) {
            info.variable = variable->index;
            info.storage = variable->storage;
            info.type = variable->type;
            return record(expression, info);
        }
        std::vector<std::string> notes;
        const std::string& name = expression.text;
        if (name == "true") notes.push_back("Did you mean 'True'?");
        if (name == "false") notes.push_back("Did you mean 'False'?");
        if (name == "none" || name == "null" || name == "nil") notes.push_back("Did you mean 'None'?");
        if (symbols_.count(name) != 0 || intrinsicFromName(name)) {
            error(expression.range, concat("'", name, "' is a function; call it with ", name, "(...)."));
        } else if (enumNames_.count(name) != 0) {
            error(expression.range, concat("'", name, "' is an enum; name one of its members, e.g. '", name, ".",
                                           model_.enums_[enumNames_.at(name)].members.empty()
                                               ? std::string("MEMBER")
                                               : model_.enums_[enumNames_.at(name)].members.front(),
                                           "'."));
        } else {
            error(expression.range, concat("Undefined variable '", name, "'."), std::move(notes));
        }
        info.type = Type::Error;
        return record(expression, info);
    }

    // "Enum.MEMBER" (when the left side names an enum, not a variable) or "vector.x" / ".y".
    Type checkMember(const Expr& expression)
    {
        ExprInfo info;
        const Expr& object = *expression.left;
        if (object.kind == ExprKind::Name && !lookupAny(object.text)) {
            if (const auto found = enumNames_.find(object.text); found != enumNames_.end()) {
                const EnumInfo& declaration = model_.enums_[found->second];
                info.type = enumType(found->second);
                info.isEnumMember = true;
                bool known = false;
                for (std::size_t m = 0; m < declaration.members.size(); ++m) {
                    if (declaration.members[m] == expression.text) {
                        info.enumMember = static_cast<std::uint32_t>(m);
                        known = true;
                    }
                }
                if (!known) {
                    std::string members;
                    for (std::size_t m = 0; m < declaration.members.size(); ++m) {
                        members += concat(m == 0 ? "" : ", ", declaration.members[m]);
                    }
                    error(expression.nameRange, concat("Enum '", declaration.name, "' has no member '", expression.text, "'."),
                          {concat("The members are ", members, ".")});
                    info.type = Type::Error;
                }
                return record(expression, info);
            }
        }
        const Type type = checkExpression(object);
        if (type == Type::Error) {
            info.type = Type::Error;
        } else if (type != Type::Vec2) {
            error(expression.nameRange, concat("A value of type ", quoted(type), " has no member '", expression.text, "'."));
            info.type = Type::Error;
        } else if (expression.text != "x" && expression.text != "y") {
            error(expression.nameRange, concat("A vec2 has components 'x' and 'y', not '", expression.text, "'."));
            info.type = Type::Error;
        } else {
            info.type = Type::Float;
            info.component = expression.text == "y" ? 1 : 0;
        }
        return record(expression, info);
    }

    Type checkUnary(const Expr& expression)
    {
        const Type operand = checkExpression(*expression.left);
        ExprInfo info;
        if (operand == Type::Error) {
            info.type = Type::Error;
        } else if (expression.unaryOp == UnaryOp::Not) {
            info.type = Type::Bool;
            if (operand != Type::Bool) {
                error(expression.range, concat("Operator 'not' requires a 'bool' operand, got ", quoted(operand), "."));
            }
        } else if (isNumeric(operand) || operand == Type::Vec2) {
            info.type = operand;
        } else {
            error(expression.range, concat("Operator '-' cannot be applied to ", quoted(operand), "."));
            info.type = Type::Error;
        }
        return record(expression, info);
    }

    // Both operands numeric: the common type, widening an int operand when the other is float.
    Type unifyNumeric(const Expr& expression, Type left, Type right)
    {
        if (left == Type::Int && right == Type::Int) {
            return Type::Int;
        }
        if (left == Type::Int) model_.expressions_[expression.left.get()].widenToFloat = true;
        if (right == Type::Int) model_.expressions_[expression.right.get()].widenToFloat = true;
        return Type::Float;
    }

    void widen(const Expr& operand, Type type)
    {
        if (type == Type::Int) model_.expressions_[&operand].widenToFloat = true;
    }

    Type checkBinary(const Expr& expression)
    {
        const Type left = checkExpression(*expression.left);
        const Type right = checkExpression(*expression.right);
        ExprInfo info;
        const BinaryOp op = expression.binaryOp;
        const bool comparison = isComparison(op);
        if (left == Type::Error || right == Type::Error) {
            info.type = (comparison || op == BinaryOp::And || op == BinaryOp::Or) ? Type::Bool : Type::Error;
            return record(expression, info);
        }
        const auto incompatible = [&](std::vector<std::string> notes = {}) {
            error(expression.range, concat("Operator '", toString(op), "' cannot be applied to ", quoted(left), " and ",
                                           quoted(right), "."),
                  std::move(notes));
            return Type::Error;
        };
        switch (op) {
        case BinaryOp::In:
            info.type = Type::Bool;
            if (!isArray(right) || !convertTo(*expression.left, left, arrayElement(right))) incompatible();
            break;
        case BinaryOp::And:
        case BinaryOp::Or:
            info.type = Type::Bool;
            if (left != Type::Bool || right != Type::Bool) {
                error(expression.range, concat("Operator '", toString(op), "' requires 'bool' operands, got ", quoted(left),
                                               " and ", quoted(right), "."));
            }
            break;
        case BinaryOp::Add:
            if (left == Type::String && right == Type::String) {
                info.type = Type::String;
            } else if (left == Type::Vec2 && right == Type::Vec2) {
                info.type = Type::Vec2;
            } else if (isNumeric(left) && isNumeric(right)) {
                info.type = unifyNumeric(expression, left, right);
            } else if (left == Type::String || right == Type::String) {
                info.type = incompatible({"Convert the other operand with str(...) to concatenate."});
            } else {
                info.type = incompatible();
            }
            break;
        case BinaryOp::Subtract:
            if (left == Type::Vec2 && right == Type::Vec2) {
                info.type = Type::Vec2;
                break;
            }
            info.type = (isNumeric(left) && isNumeric(right)) ? unifyNumeric(expression, left, right) : incompatible();
            break;
        case BinaryOp::Multiply:
            if (left == Type::Vec2 && isNumeric(right)) {
                widen(*expression.right, right);
                info.type = Type::Vec2;
                break;
            }
            if (isNumeric(left) && right == Type::Vec2) {
                widen(*expression.left, left);
                info.type = Type::Vec2;
                info.swapOperands = true;
                break;
            }
            info.type = (isNumeric(left) && isNumeric(right)) ? unifyNumeric(expression, left, right) : incompatible();
            break;
        case BinaryOp::FloorDivide:
        case BinaryOp::Modulo:
            info.type = (isNumeric(left) && isNumeric(right)) ? unifyNumeric(expression, left, right) : incompatible();
            break;
        case BinaryOp::Divide:
            if (left == Type::Vec2 && isNumeric(right)) {
                widen(*expression.right, right);
                info.type = Type::Vec2;
            } else if (isNumeric(left) && isNumeric(right)) {
                if (left == Type::Int) model_.expressions_[expression.left.get()].widenToFloat = true;
                if (right == Type::Int) model_.expressions_[expression.right.get()].widenToFloat = true;
                info.type = Type::Float;
            } else {
                info.type = incompatible({"'/' always divides as float; use '//' for integer division."});
            }
            break;
        case BinaryOp::Equal:
        case BinaryOp::NotEqual:
            info.type = Type::Bool;
            if (isNumeric(left) && isNumeric(right)) {
                unifyNumeric(expression, left, right);
            } else if ((left == Type::Null && (isReference(right) || right == Type::Interface || right == Type::Sound || right == Type::Room || right == Type::Image)) ||
                       ((isReference(left) || left == Type::Interface || left == Type::Sound || left == Type::Room || left == Type::Image) && right == Type::Null)) {
                // "target == None": None becomes the null reference of the other operand's type.
                const Expr& none = left == Type::Null ? *expression.left : *expression.right;
                model_.expressions_[&none].type = left == Type::Null ? right : left;
            } else if (isReference(left) && isReference(right)) {
                if (left != right && left != Type::Entity && right != Type::Entity) {
                    incompatible({(left == Type::Actor || left == Type::Object) && (right == Type::Actor || right == Type::Object)
                                      ? "An actor is never the same entity as a room object."
                                      : "References of different concrete entity types cannot identify the same entity."});
                }
            } else if (left != right || !isEqualityType(left)) {
                incompatible();
            }
            break;
        case BinaryOp::Less:
        case BinaryOp::LessEqual:
        case BinaryOp::Greater:
        case BinaryOp::GreaterEqual:
            info.type = Type::Bool;
            if (isNumeric(left) && isNumeric(right)) {
                unifyNumeric(expression, left, right);
            } else if (!(left == Type::String && right == Type::String)) {
                incompatible();
            }
            break;
        }
        return record(expression, info);
    }

    Type checkArrayCall(const Expr& call, Intrinsic intrinsic, const std::vector<Type>& arguments)
    {
        ExprInfo info;
        info.callKind = CallKind::Intrinsic;
        info.intrinsic = intrinsic;
        const std::size_t count = intrinsic == Intrinsic::ArrayInsert ? 3
                                  : intrinsic == Intrinsic::ArrayAppend || intrinsic == Intrinsic::ArrayRemove ? 2 : 1;
        if (arguments.size() != count) {
            error(call.range, concat("Function '", call.text, "' takes ", count, " arguments."));
            return record(call, info);
        }
        const Type array = arguments[0];
        if (!isArray(array)) {
            if (array != Type::Error) error(call.arguments[0]->range, "Expected an array.");
            return record(call, info);
        }
        if (intrinsic == Intrinsic::ArrayInsert || intrinsic == Intrinsic::ArrayRemove) {
            if (arguments[1] != Type::Int && arguments[1] != Type::Error) {
                error(call.arguments[1]->range, "Array indices must have type 'int'.");
            }
        }
        if (intrinsic == Intrinsic::ArrayInsert || intrinsic == Intrinsic::ArrayAppend) {
            const Type type = arguments.back();
            if (!convertTo(*call.arguments.back(), type, arrayElement(array))) {
                error(call.arguments.back()->range, concat("Array element has type ", quoted(type), ", expected ",
                                                         quoted(arrayElement(array)), "."));
            }
        }
        info.type = intrinsic == Intrinsic::ArrayLength ? Type::Int : intrinsic == Intrinsic::ArrayCopy ? array : Type::None;
        return record(call, info);
    }

    // A bare array literal is contextual. Use its inferred type to break ties, or examine
    // its already checked elements when a candidate supplies an explicit element type.
    int argumentRank(const Expr& argument, Type actual, Type expected) const
    {
        if (argument.kind == ExprKind::ArrayLiteral && isArray(expected)) {
            if (actual == expected) return 0;
            for (const auto& item : argument.arguments) {
                if (!isAssignable(model_.expression(*item).type, arrayElement(expected))) return -1;
            }
            return 1;
        }
        if (argument.kind == ExprKind::ArrayLiteral && actual == Type::Error) return -1;
        if (!isAssignable(actual, expected)) return -1;
        if (actual == expected) return 0;
        return expected == Type::Any ? 2 : 1;
    }

    std::optional<std::uint32_t> chooseNative(const Expr& call, const std::vector<Type>& arguments,
                                               std::span<const std::uint32_t> overloads)
    {
        if (overloads.size() == 1 && !model_.natives_[overloads.front()].variadic) return overloads.front();
        struct Candidate {
            std::uint32_t index;
            std::vector<int> ranks;
        };
        std::vector<Candidate> viable;
        for (const auto index : overloads) {
            const auto& native = model_.natives_[index];
            const auto fixed = native.parameters.size();
            if (arguments.size() < fixed || (arguments.size() > fixed && !native.variadic)) continue;
            Candidate candidate{index, {}};
            for (std::size_t i = 0; i < arguments.size(); ++i) {
                const Type type = arguments[i];
                const int rank = i < fixed ? argumentRank(*call.arguments[i], type, native.parameters[i])
                                 : type == Type::None || type == Type::Null || type == Type::Any ||
                                   (type == Type::Error && call.arguments[i]->kind == ExprKind::ArrayLiteral) ? -1 : 3;
                if (rank < 0) break;
                candidate.ranks.push_back(rank);
            }
            if (candidate.ranks.size() == arguments.size()) viable.push_back(std::move(candidate));
        }
        if (viable.empty()) {
            error(call.range, concat("No native overload of '", call.text, "' accepts these arguments."));
            return std::nullopt;
        }
        const auto better = [&](const Candidate& a, const Candidate& b) {
            bool preferred = false;
            for (std::size_t i = 0; i < a.ranks.size(); ++i) {
                if (a.ranks[i] > b.ranks[i]) return false;
                if (a.ranks[i] < b.ranks[i]) preferred = true;
            }
            return preferred || (!model_.natives_[a.index].variadic && model_.natives_[b.index].variadic);
        };
        std::optional<std::uint32_t> best;
        for (const auto& candidate : viable) {
            if (std::any_of(viable.begin(), viable.end(), [&](const auto& other) { return better(other, candidate); })) continue;
            if (best) {
                error(call.range, concat("Ambiguous native call to '", call.text, "'."));
                return std::nullopt;
            }
            best = candidate.index;
        }
        return best;
    }

    Type checkCall(const Expr& call)
    {
        ExprInfo info;
        std::vector<Type> arguments;
        for (const auto& argument : call.arguments) {
            if (argument->kind != ExprKind::ArrayLiteral) {
                arguments.push_back(checkExpression(*argument));
                continue;
            }
            for (const auto& item : argument->arguments) checkExpression(*item);
            const Type element = inferredElement(*argument);
            arguments.push_back(element == Type::Error ? Type::Error : arrayOf(element));
        }
        const std::string& name = call.text;
        if (const auto intrinsic = intrinsicFromName(name)) {
            for (std::size_t i = 0; i < arguments.size(); ++i) {
                if (call.arguments[i]->kind == ExprKind::ArrayLiteral) arguments[i] = checkArrayLiteral(*call.arguments[i], Type::Error);
            }
            return *intrinsic >= Intrinsic::ArrayLength ? checkArrayCall(call, *intrinsic, arguments)
                                                       : checkIntrinsic(call, *intrinsic, arguments);
        }
        if (name == "range") {
            error(call.nameRange, "range() can only be used in a for loop: 'for i in range(...):'.");
            info.type = Type::Error;
            return record(call, info);
        }
        // wait(operation) is lowered to the hidden core native await_operation.
        const bool waitForOperation = name == "wait" && arguments.size() == 1 && arguments[0] == Type::Operation;
        // A handler of the caller's own behaviour comes first (it runs for the same instance),
        // then the game-wide functions and natives.
        std::optional<FunctionSymbol> sibling;
        if (current_ != nullptr && current_->isHandler() && !waitForOperation) {
            for (const HandlerSemantics& handler : model_.behaviours_[current_->behaviour].handlers) {
                if (handler.name == name) sibling = FunctionSymbol{CallKind::Function, handler.function, {}};
            }
        }
        auto symbol = symbols_.find(waitForOperation ? std::string("await_operation") : name);
        if (symbol != symbols_.end() && symbol->second.kind == CallKind::Native && !waitForOperation) {
            const auto registered = nativeOverloads_.find(symbol->first);
            if (registered != nativeOverloads_.end() &&
                std::ranges::all_of(registered->second, [&](std::uint32_t index) {
                    return model_.natives_[index].hidden;
                })) {
                symbol = symbols_.end();
            }
        }
        if (!sibling && symbol == symbols_.end()) {
            if (lookupAny(name)) {
                error(call.nameRange, concat("'", name, "' is a variable, not a function."));
            } else if (const std::string owner = handlerElsewhere(name); !owner.empty()) {
                error(call.nameRange, concat("Undefined function '", name, "'."),
                      {concat("'", name, "' is a handler of ", owner, "; a handler can be called only from its own "
                              "declaration. Put shared code in a global function.")});
            } else {
                error(call.nameRange, concat("Undefined function '", name, "'."),
                      {"Declare engine functions with 'extern func name(...)'."});
            }
            info.type = Type::Error;
            return record(call, info);
        }
        FunctionSymbol target = sibling ? *sibling : symbol->second;
        const std::vector<Type>* parameters = nullptr;
        bool variadic = false;
        if (target.kind == CallKind::Native) {
            const auto registered = nativeOverloads_.find(symbol->first);
            if (registered != nativeOverloads_.end()) {
                std::vector<std::uint32_t> callable;
                for (const auto index : registered->second) {
                    if (waitForOperation || !model_.natives_[index].hidden) callable.push_back(index);
                }
                const auto chosen = chooseNative(call, arguments, callable);
                if (!chosen) return record(call, info);
                target.index = *chosen;
            }
            const NativeSignature& native = model_.natives_[target.index];
            parameters = &native.parameters;
            variadic = native.variadic;
            info.type = native.returnType;
            model_.nativeCalls_.push_back(&call);
        } else {
            const FunctionSemantics& function = model_.functions_[target.index];
            parameters = &function.parameters;
            info.type = function.returnType;
        }
        info.callKind = target.kind;
        info.callee = target.index;
        if (arguments.size() > 255) {
            error(call.range, "Calls accept at most 255 arguments.");
        } else if (arguments.size() < parameters->size() || (!variadic && arguments.size() != parameters->size())) {
            error(call.range, concat("Function '", name, "' takes ", parameters->size(),
                                     parameters->size() == 1 ? " argument" : " arguments", ", got ", arguments.size(), "."));
        } else {
            for (std::size_t i = 0; i < arguments.size(); ++i) {
                const Expr& argument = *call.arguments[i];
                const bool tail = i >= parameters->size();
                const Type expected = tail ? Type::Error : (*parameters)[i];
                if (argument.kind == ExprKind::ArrayLiteral) arguments[i] = checkArrayLiteral(argument, expected);
                if (arguments[i] == Type::None) {
                    error(argument.range, concat("Argument ", i + 1, " of '", name, "' has no value (type 'None')."));
                } else if (tail && (arguments[i] == Type::Null || arguments[i] == Type::Any)) {
                    error(argument.range, "A variadic argument needs a concrete value type.");
                } else if (!tail && !convertTo(argument, arguments[i], expected)) {
                    error(argument.range, concat("Argument ", i + 1, " of '", name, "' must be of type ", quoted(expected),
                                                 ", got ", quoted(arguments[i]), "."));
                }
            }
        }
        return record(call, info);
    }

    // "spawn f(args)": the call is checked as usual; the expression is the new coroutine.
    Type checkSpawn(const Expr& expression)
    {
        const Expr& call = *expression.left;
        checkCall(call);
        ExprInfo info;
        info.type = Type::Coroutine;
        const ExprInfo& target = model_.expressions_[&call];
        if (target.callee == invalidIndex) {
            // The call itself was reported (undefined function, range(), ...).
            if (target.callKind == CallKind::Intrinsic) {
                error(call.nameRange, concat("'", call.text, "' is built into the language and cannot be spawned."));
            }
            return record(expression, info);
        }
        if (target.callKind == CallKind::Function) {
            info.callee = target.callee;
            return record(expression, info);
        }
        const NativeSignature& native = model_.natives_[target.callee];
        for (const Type parameter : native.parameters) {
            if (parameter == Type::Any) {
                error(call.nameRange, concat("'", call.text, "' takes a value of any type and cannot be spawned."),
                      {"Spawn a script function that calls it instead."});
                return record(expression, info);
            }
        }
        NativeSpawnWrapper signature{target.callee, native.parameters};
        for (std::size_t i = native.parameters.size(); i < call.arguments.size(); ++i) {
            signature.parameters.push_back(model_.expression(*call.arguments[i]).type);
        }
        const auto existing = std::find(model_.spawnWrappers_.begin(), model_.spawnWrappers_.end(), signature);
        const auto wrapper = static_cast<std::uint32_t>(existing - model_.spawnWrappers_.begin());
        if (existing == model_.spawnWrappers_.end()) model_.spawnWrappers_.push_back(std::move(signature));
        info.callee = static_cast<std::uint32_t>(model_.functions_.size()) + wrapper;
        return record(expression, info);
    }

    // The behaviour (other than the caller's) that has a handler `name`, for a hint; empty if none.
    [[nodiscard]] std::string handlerElsewhere(const std::string& name) const
    {
        for (std::size_t b = 0; b < model_.behaviours_.size(); ++b) {
            if (current_ != nullptr && current_->isHandler() && current_->behaviour == b) continue;
            for (const HandlerSemantics& handler : model_.behaviours_[b].handlers) {
                if (handler.name == name) return behaviourLabel(model_.behaviours_[b]);
            }
        }
        return {};
    }

    Type checkIntrinsic(const Expr& call, Intrinsic intrinsic, const std::vector<Type>& arguments)
    {
        ExprInfo info;
        info.callKind = CallKind::Intrinsic;
        info.intrinsic = intrinsic;
        if (intrinsic == Intrinsic::MakeVec2) {
            info.type = Type::Vec2;
            if (arguments.size() != 2) {
                error(call.range, concat("vec2() takes exactly 2 arguments (x, y), got ", arguments.size(), "."));
                return record(call, info);
            }
            for (std::size_t i = 0; i < 2; ++i) {
                if (isNumeric(arguments[i])) {
                    widen(*call.arguments[i], arguments[i]);
                } else if (arguments[i] != Type::Error) {
                    error(call.arguments[i]->range, concat("Argument ", i + 1, " of vec2() must be a number, got ",
                                                           quoted(arguments[i]), "."));
                }
            }
            return record(call, info);
        }
        info.type = intrinsic == Intrinsic::ToInt ? Type::Int : (intrinsic == Intrinsic::ToFloat ? Type::Float : Type::String);
        if (arguments.size() != 1) {
            error(call.range, concat(call.text, "() takes exactly 1 argument, got ", arguments.size(), "."));
            return record(call, info);
        }
        const Type argument = arguments[0];
        bool valid = argument == Type::Error;
        switch (intrinsic) {
        case Intrinsic::ToInt: valid = valid || argument == Type::Int || argument == Type::Float || argument == Type::Bool; break;
        case Intrinsic::ToFloat: valid = valid || argument == Type::Int || argument == Type::Float; break;
        case Intrinsic::ToString:
            valid = valid || argument == Type::Int || argument == Type::Float || argument == Type::Bool || argument == Type::String;
            break;
        case Intrinsic::MakeVec2:
        case Intrinsic::ArrayLength:
        case Intrinsic::ArrayAppend:
        case Intrinsic::ArrayInsert:
        case Intrinsic::ArrayRemove:
        case Intrinsic::ArrayClear:
        case Intrinsic::ArrayCopy: break;
        }
        if (!valid) {
            error(call.arguments[0]->range, concat(call.text, "() cannot convert a value of type ", quoted(argument), "."));
        }
        return record(call, info);
    }

    // True if control never reaches the end of the block (every path returns or loops forever).
    static bool alwaysReturns(const Block& block)
    {
        for (const auto& statement : block.statements) {
            if (alwaysReturns(*statement)) {
                return true;
            }
        }
        return false;
    }

    static bool alwaysReturns(const Stmt& statement)
    {
        switch (statement.kind) {
        case StmtKind::Return: return true;
        case StmtKind::If:
            if (!statement.elseBlock || !alwaysReturns(*statement.elseBlock)) return false;
            for (const IfBranch& branch : statement.branches) {
                if (!alwaysReturns(*branch.body)) return false;
            }
            return true;
        case StmtKind::While:
            // "while True:" without break (there is no break) never falls through.
            return statement.value && statement.value->kind == ExprKind::BoolLiteral && statement.value->boolValue;
        default: return false;
        }
    }

    std::span<const SourceUnitInput> units_;
    Diagnostics& diagnostics_;
    std::span<const ExternalSymbol> externals_;
    SemanticModel model_;
    std::vector<const NativeInterface*> interfaces_;
    std::unordered_map<std::string, FunctionSymbol> symbols_;
    std::unordered_map<std::string, std::vector<std::uint32_t>> nativeOverloads_;
    std::unordered_map<std::string, std::uint32_t> enumNames_;
    std::unordered_map<std::string, std::uint32_t> globalNames_; // Index into model_.globals_.
    std::unordered_map<std::string, std::uint32_t> externalNames_; // Index into model_.externals_.
    std::vector<std::unordered_map<std::string, std::uint32_t>> scopes_;
    FunctionSemantics* current_ = nullptr;
};

SemanticModel checkTypes(std::span<const SourceUnitInput> units, Diagnostics& diagnostics,
                         std::span<const NativeInterface* const> interfaces, std::span<const ExternalSymbol> externals)
{
    return TypeCheckerImpl(units, diagnostics, interfaces, externals).run();
}

SemanticModel checkTypes(const SourceUnit& unit, Diagnostics& diagnostics, std::span<const NativeInterface* const> interfaces)
{
    const SourceUnitInput input{&unit, {}, ScriptRole::Room, 0};
    return checkTypes(std::span<const SourceUnitInput>(&input, 1), diagnostics, interfaces);
}

} // namespace schuimm::script

#include "Script/Runtime/NativeRegistry.h"

#include "Core/Common/StringBuilder.h"

#include <algorithm>

namespace schuimm::script {

const char* toString(CoroutineState state) noexcept
{
    switch (state) {
    case CoroutineState::Ready: return "Ready";
    case CoroutineState::Running: return "Running";
    case CoroutineState::Waiting: return "Waiting";
    case CoroutineState::Finished: return "Finished";
    case CoroutineState::Failed: return "Failed";
    case CoroutineState::Cancelled: return "Cancelled";
    }
    return "?";
}

const char* toString(ScriptErrorKind kind) noexcept
{
    switch (kind) {
    case ScriptErrorKind::Runtime: return "Runtime error";
    case ScriptErrorKind::Native: return "Native function error";
    case ScriptErrorKind::ExecutionLimit: return "Execution limit exceeded";
    case ScriptErrorKind::InvalidBytecode: return "Invalid bytecode";
    }
    return "Error";
}

std::string describe(const ScriptError& error)
{
    std::string text = concat(error.script.empty() ? "<script>" : error.script);
    if (error.position.line != 0) {
        text += concat(":", error.position.line, ":", error.position.column);
    }
    text += concat(": ", toString(error.kind));
    if (!error.function.empty()) {
        text += concat(" in '", error.function, "'");
    }
    text += concat(": ", error.message);
    for (std::size_t i = 1; i < error.stack.size(); ++i) {
        const StackFrameInfo& frame = error.stack[i];
        if (!frame.script.empty() && frame.script != error.script) {
            text += concat("\n    called from '", frame.function, "' (", frame.script, ":", frame.position.line, ")");
        } else {
            text += concat("\n    called from '", frame.function, "' (line ", frame.position.line, ")");
        }
    }
    return text;
}

namespace {

bool isIdentifier(std::string_view name) noexcept
{
    return !name.empty() && !(name[0] >= '0' && name[0] <= '9') && std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    });
}

bool sameParameters(const NativeFunction& a, const NativeFunction& b)
{
    return a.parameters == b.parameters && a.variadic == b.variadic;
}

} // namespace

std::string formatSignature(const NativeFunction& function)
{
    std::string text = function.name + "(";
    for (std::size_t i = 0; i < function.parameters.size(); ++i) {
        text += concat(i == 0 ? "" : ", ", formatNativeType(function.parameters[i]));
    }
    if (function.variadic) text += function.parameters.empty() ? "..." : ", ...";
    return concat(text, ") -> ", formatNativeType(function.returnType));
}

std::string NativeRegistry::describeApi() const
{
    std::vector<std::string> lines;
    for (const auto& [name, overloads] : functions_) {
        for (const auto& function : overloads) {
            lines.push_back(concat("function ", formatSignature(*function), " [", toString(function->category), "]"));
        }
    }
    for (const auto& [name, members] : enums_) {
        std::string line = concat("enum ", name, ":");
        for (const std::string& member : members) line += concat(" ", member);
        lines.push_back(std::move(line));
    }
    for (const auto& [type, resolver] : externals_) {
        lines.push_back(concat("externals ", static_cast<int>(type)));
    }
    std::sort(lines.begin(), lines.end());
    std::string text;
    for (const std::string& line : lines) text += line + "\n";
    return text;
}

Status NativeRegistry::add(NativeFunction function)
{
    const auto invalid = [&](const char* reason) {
        return makeError(ErrorCode::InvalidArgument, concat("Cannot register native function '", function.name, "': ", reason));
    };
    if (!isIdentifier(function.name)) {
        return invalid("the name is not a valid identifier");
    }
    if (!function.implementation) {
        return invalid("no implementation");
    }
    if (function.returnType.kind == ScriptType::Any) {
        return invalid("the return type cannot be 'any'");
    }
    if (function.parameters.size() > 255) {
        return invalid("too many parameters");
    }
    const auto knownEnum = [&](const NativeType& type) {
        if (!scriptTypeFromByte(static_cast<std::uint8_t>(type.kind)) ||
            (type.kind == ScriptType::Array ? !isArrayElement(type.elementKind) : type.elementKind != ScriptType::None)) {
            return false;
        }
        return type.scalarKind() == ScriptType::Enum ? enums_.count(type.enumName) != 0 : type.enumName.empty();
    };
    for (const NativeType& type : function.parameters) {
        if (type.kind == ScriptType::None) {
            return invalid("a parameter cannot have type None");
        }
        if (!knownEnum(type)) {
            return invalid("a parameter names an unregistered enum");
        }
    }
    if (!knownEnum(function.returnType)) {
        return invalid("the return type names an unregistered enum");
    }
    const auto registered = overloads(function.name);
    if (std::any_of(registered.begin(), registered.end(), [&](const auto& other) { return sameParameters(function, *other); })) {
        return invalid("a native with this signature is already registered");
    }
    auto shared = std::make_shared<const NativeFunction>(std::move(function));
    functions_[shared->name].push_back(std::move(shared));
    return {};
}

Status NativeRegistry::bind(const NativeInterface& interface,
                            std::unordered_map<std::string, NativeImplementation> implementations)
{
    const auto invalid = [&](const std::string& reason) {
        return makeError(ErrorCode::InvalidArgument, concat("Cannot bind native interface '", interface.name, "': ", reason));
    };
    if (auto problem = checkInterface(interface); !problem.empty()) {
        return invalid(problem);
    }
    // Check everything first, so a failed bind registers nothing.
    for (const EnumDeclaration& declaration : interface.enums) {
        const auto found = enums_.find(qualifiedEnumName(interface.name, declaration.name));
        if (found != enums_.end() && found->second != declaration.members) {
            return invalid(concat("enum '", found->first, "' is already registered with different members"));
        }
    }
    for (const NativeDeclaration& declaration : interface.functions) {
        const auto implementation = implementations.find(declaration.name);
        if (implementation == implementations.end() || !implementation->second) {
            return invalid(concat("no implementation for ", formatSignature(declaration)));
        }
    }
    for (const auto& entry : implementations) {
        if (interface.findFunction(entry.first) == nullptr) {
            return invalid(concat("'", entry.first, "' is not declared by the interface"));
        }
    }
    const auto qualify = [&](NativeType type) {
        if (type.scalarKind() == ScriptType::Enum) type.enumName = qualifiedEnumName(interface.name, type.enumName);
        return type;
    };
    std::vector<std::shared_ptr<const NativeFunction>> pending;
    for (const NativeDeclaration& declaration : interface.functions) {
        NativeFunction function;
        function.name = declaration.name;
        for (const NativeType& type : declaration.parameters) function.parameters.push_back(qualify(type));
        function.returnType = qualify(declaration.returnType);
        function.implementation = implementations.at(declaration.name);
        function.documentation = declaration.documentation;
        function.category = declaration.category;
        function.interfaceName = interface.name;
        function.variadic = declaration.variadic;
        const auto registered = overloads(function.name);
        if (std::any_of(registered.begin(), registered.end(), [&](const auto& other) { return sameParameters(function, *other); })) {
            return invalid(concat("native signature ", formatSignature(declaration), " is already registered"));
        }
        pending.push_back(std::make_shared<const NativeFunction>(std::move(function)));
    }
    for (const EnumDeclaration& declaration : interface.enums) {
        enums_.emplace(qualifiedEnumName(interface.name, declaration.name), declaration.members);
    }
    for (auto& function : pending) functions_[function->name].push_back(std::move(function));
    return {};
}

Status NativeRegistry::bindExternals(ScriptType type, ExternalResolver resolver)
{
    if (!isEntityReference(type) && type != ScriptType::Interface && type != ScriptType::Room) {
        return makeError(ErrorCode::InvalidArgument,
                         concat("External symbols must have a reference type, not '", toString(type), "'"));
    }
    if (!resolver.slot || !resolver.load) {
        return makeError(ErrorCode::InvalidArgument, "An external resolver needs both a slot and a load function");
    }
    if (externals_.contains(type)) {
        return makeError(ErrorCode::InvalidArgument, concat("External symbols of type '", toString(type), "' are already bound"));
    }
    externals_.emplace(type, std::make_shared<const ExternalResolver>(std::move(resolver)));
    return {};
}

std::shared_ptr<const ExternalResolver> NativeRegistry::externalResolver(ScriptType type) const
{
    const auto found = externals_.find(type);
    return found != externals_.end() ? found->second : nullptr;
}

const std::vector<std::string>* NativeRegistry::findEnum(std::string_view qualifiedName) const
{
    const auto found = enums_.find(std::string(qualifiedName));
    return found != enums_.end() ? &found->second : nullptr;
}

std::shared_ptr<const NativeFunction> NativeRegistry::find(std::string_view name) const
{
    const auto candidates = overloads(name);
    return candidates.size() == 1 ? candidates.front() : nullptr;
}

std::span<const std::shared_ptr<const NativeFunction>> NativeRegistry::overloads(std::string_view name) const
{
    const auto found = functions_.find(std::string(name));
    return found != functions_.end() ? std::span<const std::shared_ptr<const NativeFunction>>(found->second)
                                     : std::span<const std::shared_ptr<const NativeFunction>>{};
}

std::vector<std::string> NativeRegistry::names() const
{
    std::vector<std::string> result;
    for (const auto& entry : functions_) {
        result.push_back(entry.first);
    }
    std::sort(result.begin(), result.end());
    return result;
}

} // namespace schuimm::script

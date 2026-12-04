#include "Script/Bytecode/NativeInterface.h"

#include "Core/Common/StringBuilder.h"

#include <algorithm>
#include <set>

namespace schuimm::script {

namespace {

bool isIdentifier(std::string_view text) noexcept
{
    if (text.empty() || (text[0] >= '0' && text[0] <= '9')) return false;
    return std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    });
}

} // namespace

std::string formatNativeType(const NativeType& type)
{
    const ScriptType scalar = type.scalarKind();
    const std::string text = scalar == ScriptType::Enum ? type.enumName : toString(scalar);
    return type.kind == ScriptType::Array ? concat("array[", text, "]") : text;
}

const char* toString(NativeCategory category) noexcept
{
    switch (category) {
    case NativeCategory::Immediate: return "immediate";
    case NativeCategory::Suspending: return "suspending";
    case NativeCategory::Background: return "background";
    }
    return "?";
}

const EnumDeclaration* NativeInterface::findEnum(std::string_view enumName) const noexcept
{
    for (const EnumDeclaration& declaration : enums) {
        if (declaration.name == enumName) return &declaration;
    }
    return nullptr;
}

const NativeDeclaration* NativeInterface::findFunction(std::string_view functionName) const noexcept
{
    for (const NativeDeclaration& declaration : functions) {
        if (declaration.name == functionName) return &declaration;
    }
    return nullptr;
}

std::string qualifiedEnumName(std::string_view interfaceName, std::string_view enumName)
{
    return concat(interfaceName, ".", enumName);
}

std::string formatSignature(const NativeDeclaration& declaration)
{
    std::string text = declaration.name + "(";
    for (std::size_t i = 0; i < declaration.parameters.size(); ++i) {
        text += concat(i == 0 ? "" : ", ", formatNativeType(declaration.parameters[i]));
    }
    if (declaration.variadic) text += declaration.parameters.empty() ? "..." : ", ...";
    return concat(text, ") -> ", formatNativeType(declaration.returnType));
}

std::string checkInterface(const NativeInterface& interface)
{
    if (!isIdentifier(interface.name)) return concat("interface name '", interface.name, "' is not an identifier");
    std::set<std::string_view> enumNames;
    for (const EnumDeclaration& declaration : interface.enums) {
        if (!isIdentifier(declaration.name)) return concat("enum name '", declaration.name, "' is not an identifier");
        if (!enumNames.insert(declaration.name).second) return concat("duplicate enum '", declaration.name, "'");
        if (declaration.members.empty()) return concat("enum '", declaration.name, "' has no members");
        if (declaration.members.size() > 0x10000) return concat("enum '", declaration.name, "' has too many members");
        std::set<std::string_view> members;
        for (const std::string& member : declaration.members) {
            if (!isIdentifier(member)) return concat("member '", member, "' of enum '", declaration.name, "' is not an identifier");
            if (!members.insert(member).second) return concat("duplicate member '", member, "' in enum '", declaration.name, "'");
        }
    }
    const auto checkType = [&](const NativeType& type, const std::string& where) -> std::string {
        if (!scriptTypeFromByte(static_cast<std::uint8_t>(type.kind)) ||
            (type.kind == ScriptType::Array ? !isArrayElement(type.elementKind) : type.elementKind != ScriptType::None)) {
            return concat(where, " has an invalid type");
        }
        if (type.scalarKind() == ScriptType::Enum) {
            if (interface.findEnum(type.enumName) == nullptr) {
                return concat(where, " uses enum '", type.enumName, "', which the interface does not declare");
            }
        } else if (!type.enumName.empty()) {
            return concat(where, " names an enum for a non-enum type");
        }
        return {};
    };
    for (std::size_t index = 0; index < interface.functions.size(); ++index) {
        const NativeDeclaration& declaration = interface.functions[index];
        if (!isIdentifier(declaration.name)) return concat("function name '", declaration.name, "' is not an identifier");
        for (std::size_t previous = 0; previous < index; ++previous) {
            const auto& other = interface.functions[previous];
            if (declaration.name == other.name && declaration.parameters == other.parameters &&
                declaration.variadic == other.variadic) {
                return concat("duplicate native signature '", formatSignature(declaration), "'");
            }
        }
        if (declaration.parameters.size() > 255) return concat("function '", declaration.name, "' has too many parameters");
        for (std::size_t i = 0; i < declaration.parameters.size(); ++i) {
            const NativeType& parameter = declaration.parameters[i];
            if (parameter.kind == ScriptType::None) return concat("parameter ", i + 1, " of '", declaration.name, "' has type None");
            if (auto problem = checkType(parameter, concat("parameter ", i + 1, " of '", declaration.name, "'")); !problem.empty()) {
                return problem;
            }
        }
        if (declaration.returnType.kind == ScriptType::Any) {
            return concat("function '", declaration.name, "' cannot return ", toString(declaration.returnType.kind));
        }
        if (auto problem = checkType(declaration.returnType, concat("the result of '", declaration.name, "'")); !problem.empty()) {
            return problem;
        }
    }
    return {};
}

const NativeInterface& coreInterface()
{
    static const NativeInterface core = [] {
        NativeInterface interface;
        interface.name = "core";
        using enum ScriptType;
        const auto add = [&](std::string name, std::vector<NativeType> parameters, NativeType result,
                             NativeCategory category, bool pure, std::string documentation, bool hidden = false) {
            interface.functions.push_back({std::move(name), std::move(parameters), std::move(result), category, pure,
                                           std::move(documentation), hidden});
        };
        add("print", {Any}, None, NativeCategory::Immediate, false, "Writes a value as text to the script output.");
        add("wait", {Float}, None, NativeCategory::Suspending, false,
            "Suspends the coroutine for the given number of seconds of game time.");
        add("yield", {}, None, NativeCategory::Suspending, false, "Suspends the coroutine until the next scheduler update.");
        add("await_operation", {Operation}, None, NativeCategory::Suspending, false,
            "wait(operation): suspends the coroutine until the operation completes; cancels it if the operation is "
            "cancelled.",
            true);
        add("cancel", {Coroutine}, None, NativeCategory::Immediate, false,
            "Stops a coroutine. Harmless for a coroutine that has ended. A coroutine that cancels itself stops at once.");
        add("length", {Vec2}, Float, NativeCategory::Immediate, true, "The length of a vector.");
        add("distance", {Vec2, Vec2}, Float, NativeCategory::Immediate, true, "The distance between two points.");
        add("normalize", {Vec2}, Vec2, NativeCategory::Immediate, true,
            "The vector scaled to length 1; vec2(0, 0) for a zero (or non-finite) vector.");
        add("lerp", {Vec2, Vec2, Float}, Vec2, NativeCategory::Immediate, true,
            "a + (b - a) * t (t is not clamped).");
        add("get_image_width", {Image}, Int, NativeCategory::Immediate, true, "The width of an image in pixels.");
        add("get_image_height", {Image}, Int, NativeCategory::Immediate, true, "The height of an image in pixels.");
        add("get_image_size", {Image}, Vec2, NativeCategory::Immediate, true,
            "The size of an image in pixels, as vec2(width, height).");
        return interface;
    }();
    return core;
}

} // namespace schuimm::script

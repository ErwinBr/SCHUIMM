#pragma once

#include "Script/Bytecode/ScriptType.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::script {

// Static types as the compiler sees them. Error marks an expression whose type could not be
// determined because of an earlier error; it is compatible with everything, so one mistake
// does not cascade into many diagnostics.
//
// Enum types are Type::EnumBase + i, where i indexes SemanticModel::enums() (and
// IrModule::enums). Named is only produced by the parser: a type written as a name that is not
// a built-in type, which the type checker resolves to an enum (or reports).
enum class Type : std::uint32_t {
    Error,
    None,
    Bool,
    Int,
    Float,
    String,
    Any,
    Object,    // A room object (the type of "self").
    Actor,
    Item,
    Interface,
    Sound,
    Room,
    Image,
    Layer,     // A scenery layer of a room or interface.
    Entity,    // An actor, object, item or layer.
    Vec2,
    Coroutine,
    Operation,
    Null,      // The value None: the null reference, assignable to the handle types (isNullable).
    Named,
    EnumBase = 0x100,
    ArrayBase = 0x20000,
};

inline constexpr std::uint32_t maxEnumTypes = 0x10000;

[[nodiscard]] constexpr bool isEnum(Type type) noexcept { return type >= Type::EnumBase && type < Type::ArrayBase; }
[[nodiscard]] constexpr bool isArray(Type type) noexcept { return type >= Type::ArrayBase; }
[[nodiscard]] constexpr Type arrayOf(Type element) noexcept
{
    return static_cast<Type>(static_cast<std::uint32_t>(Type::ArrayBase) + static_cast<std::uint32_t>(element));
}
[[nodiscard]] constexpr Type arrayElement(Type array) noexcept
{
    return static_cast<Type>(static_cast<std::uint32_t>(array) - static_cast<std::uint32_t>(Type::ArrayBase));
}
[[nodiscard]] constexpr std::uint32_t enumIndexOf(Type type) noexcept
{
    return static_cast<std::uint32_t>(type) - static_cast<std::uint32_t>(Type::EnumBase);
}
[[nodiscard]] constexpr Type enumType(std::uint32_t index) noexcept
{
    return static_cast<Type>(static_cast<std::uint32_t>(Type::EnumBase) + index);
}
[[nodiscard]] constexpr bool isReference(Type type) noexcept
{
    return type == Type::Object || type == Type::Actor || type == Type::Item || type == Type::Layer || type == Type::Entity;
}

// The spelling of a built-in type; "enum" for enum types (callers that know the enum names
// print those instead).
[[nodiscard]] const char* toString(Type type) noexcept;
// Enum types keep their (compiler) index; the code generator renumbers them.
[[nodiscard]] TypeRef toTypeRef(Type type) noexcept;

// Built-in type names usable in annotations: int, float, bool, string, entity, actor, vec2,
// coroutine, operation (None and object are keywords; enums are resolved by the type checker).
[[nodiscard]] std::optional<Type> typeFromName(std::string_view name) noexcept;

// Types whose values include the null handle None: references, coroutines and operations.
[[nodiscard]] constexpr bool isNullable(Type type) noexcept
{
    return isReference(type) || type == Type::Interface || type == Type::Sound || type == Type::Room || type == Type::Image || type == Type::Coroutine || type == Type::Operation;
}

// A compile-time constant: the initial value of a global or instance variable (also the default
// value of a type). `type` says which field holds it; vec2 uses x (floatValue) and y; enums the
// ordinal; the nullable types have only the null value.
struct ConstantValue {
    Type type = Type::Error;
    std::int64_t intValue = 0;
    double floatValue = 0.0;
    double y = 0.0;
    bool boolValue = false;
    std::string text;
    std::uint32_t ordinal = 0;
    std::vector<ConstantValue> elements{};
};

// The default value of a variable of `type` declared without a value: 0, 0.0, False, "",
// vec2(0, 0), the first member of an enum, None for the nullable types.
[[nodiscard]] ConstantValue defaultValue(Type type);

[[nodiscard]] inline bool isNumeric(Type type) noexcept { return type == Type::Int || type == Type::Float; }

// Whether a value of type `from` may be stored where `to` is expected: identical types, the
// implicit int -> float and actor/object/item/layer -> entity widenings, the value None into the nullable
// types, anything (but None) into Any, and Error either way.
[[nodiscard]] bool isAssignable(Type from, Type to) noexcept;

} // namespace schuimm::script

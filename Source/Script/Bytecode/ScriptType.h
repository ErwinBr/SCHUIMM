#pragma once

#include <cstdint>
#include <compare>
#include <optional>
#include <string>

namespace schuimm::script {

// Value types shared by the compiler, the bytecode format and the VM. The numeric values are
// part of the bytecode format (signatures, register types) and must not change within a format
// major version.
enum class ScriptType : std::uint8_t {
    None = 0,      // "no value": the return type of functions without a result.
    Bool = 1,
    Int = 2,       // Signed 64-bit integer.
    Float = 3,     // IEEE 754 binary64.
    String = 4,    // Immutable UTF-8 text.
    Any = 5,       // Native parameters only: accepts any value except None (e.g. print).
    Object = 6,    // Reference to a live interactive room object (ObjectRef).
    Actor = 7,     // Reference to a live actor (ObjectRef).
    Entity = 8,    // Declared type only: an actor, object, item or layer reference (values are one of those).
    Vec2 = 9,      // Two floats (x, y), a value type.
    Enum = 10,     // A value of a scoped enum; the enum is identified by TypeRef::enumIndex.
    Coroutine = 11, // Reference to one coroutine invocation.
    Operation = 12, // Reference to one engine operation (e.g. an animation playback).
    Array = 13,     // Reference to mutable homogeneous storage.
    Item = 14,      // Reference to a persistent inventory item.
    Interface = 15, // Reference to a persistent interface scene.
    Sound = 16,     // Reference to one playback of a recording (format 4.4).
    Room = 17,      // An authored room definition, valid whether or not it is entered (format 4.5).
    Image = 18,     // Reference to immutable RGBA pixels (format 4.6).
    Layer = 19,     // Reference to a live scenery layer of a room or interface (format 4.7).
};

[[nodiscard]] const char* toString(ScriptType type) noexcept;

// Decodes a serialised type; nullopt for unknown values.
[[nodiscard]] std::optional<ScriptType> scriptTypeFromByte(std::uint8_t value) noexcept;

// References to engine entities: actor, object, item and layer values, and the entity type they
// widen to.
[[nodiscard]] constexpr bool isEntityReference(ScriptType type) noexcept
{
    return type == ScriptType::Object || type == ScriptType::Actor || type == ScriptType::Item || type == ScriptType::Layer ||
           type == ScriptType::Entity;
}

// A type as it appears in signatures and register tables: the kind, and for Enum the index of
// the enum in the module's enum table (Module::enums).
struct TypeRef {
    ScriptType kind = ScriptType::None;
    std::uint16_t enumIndex = 0;
    ScriptType elementKind = ScriptType::None;

    constexpr TypeRef() noexcept = default;
    constexpr TypeRef(ScriptType type) noexcept // NOLINT(google-explicit-constructor): a plain kind.
        : kind(type)
    {
    }
    constexpr TypeRef(ScriptType type, std::uint16_t index) noexcept
        : kind(type)
        , enumIndex(type == ScriptType::Enum ? index : 0)
    {
    }

    [[nodiscard]] static constexpr TypeRef enumType(std::uint16_t index) noexcept { return {ScriptType::Enum, index}; }
    [[nodiscard]] static constexpr TypeRef arrayOf(TypeRef element) noexcept
    {
        TypeRef result{ScriptType::Array};
        result.elementKind = element.kind;
        result.enumIndex = element.enumIndex;
        return result;
    }
    [[nodiscard]] constexpr TypeRef elementType() const noexcept { return {elementKind, enumIndex}; }
    friend constexpr auto operator<=>(const TypeRef&, const TypeRef&) noexcept = default;
};

[[nodiscard]] constexpr bool isArrayElement(ScriptType type) noexcept
{
    return type == ScriptType::Item || type == ScriptType::Interface || type == ScriptType::Sound || type == ScriptType::Room || type == ScriptType::Image || type == ScriptType::Layer || (type >= ScriptType::Bool && type < ScriptType::Array && type != ScriptType::Any);
}

// Whether a value statically typed `from` may be stored where `to` is declared, without any
// conversion instruction: identical types, an actor or object reference into entity, and
// anything but None into Any. (int -> float is an explicit IntToFloat in bytecode.)
// Types whose values include null: references, images, coroutines and operations.
[[nodiscard]] constexpr bool isNullableType(ScriptType type) noexcept
{
    return isEntityReference(type) || type == ScriptType::Interface || type == ScriptType::Sound || type == ScriptType::Room || type == ScriptType::Image || type == ScriptType::Coroutine ||
           type == ScriptType::Operation;
}

[[nodiscard]] constexpr bool isAssignableType(TypeRef from, TypeRef to) noexcept
{
    if (from == to) return true;
    if (to.kind == ScriptType::Entity) return isEntityReference(from.kind);
    if (to.kind == ScriptType::Any) return from.kind != ScriptType::None;
    return false;
}

} // namespace schuimm::script

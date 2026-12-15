#pragma once

// Typed binary records (ResourceFormats.md, "Generated binary formats"): the validated,
// normalized definitions a JSON loader produced, stored field by field so the runtime reads the
// result of that work directly. A record type describes its fields once, as a function template
// over the codec:
//
//   template <class Io, class Layer> Status layerFields(Io& io, Layer& layer)
//   {
//       SCHUIMM_RECORD_TRY(io.identifier("id", layer.id));
//       SCHUIMM_RECORD_TRY(io.optional("sprite", layer.sprite));
//       SCHUIMM_RECORD_TRY(io.point("position", layer.position));
//       return io.list("depth_line", layer.depthLine, maxDepthLinePoints);
//   }
//
// RecordWriter runs it on a const value and writes; RecordReader runs it on a fresh value and
// reads, checking every count, length, enumerator and range before the value is used. Field names
// only build the reader's messages ("objects[2].depth_line[1]: ..."), named like the authored
// properties; nothing of them is stored.
//
// Encoding (all little-endian): bool u8 (0 or 1); integers in their own width (i32, u32, i64);
// float f32 bit pattern; point 2 f32; digest 32 raw bytes; string u32 length + UTF-8; asset path string; enumerator u8;
// optional u8 presence (0 or 1) + value; list u32 count + elements; map u32 count + (key string,
// value) in strictly increasing key order. Cross-field rules (unique ids, references between
// fields, polygon shapes) are the record type's own checks after reading.

#include "Core/Common/BinaryIO.h"
#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"
#include "Core/Common/Sha256.h"
#include "Core/Common/StringBuilder.h"
#include "Resource/AssetPath.h"

#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// Returns the error of `expression` (a Status or a Result) from the enclosing function. Each use
// names its variable after __COUNTER__, so a field layout passed as a lambda inside `expression`
// can use the macro again without shadowing (GCC -Wshadow).
#define SCHUIMM_RECORD_TRY(expression) SCHUIMM_RECORD_TRY_NAMED(expression, SCHUIMM_RECORD_JOIN(recordStatus_, __COUNTER__))
#define SCHUIMM_RECORD_JOIN(a, b) SCHUIMM_RECORD_JOIN_(a, b)
#define SCHUIMM_RECORD_JOIN_(a, b) a##b
#define SCHUIMM_RECORD_TRY_NAMED(expression, name)                                                 \
    do {                                                                                           \
        if (auto name = (expression); !name) return std::unexpected(std::move(name.error()));      \
    } while (false)

namespace schuimm {

// The coordinate limit of authored points (json::maxCoordinate): beyond 2^20 pixels a float no
// longer has sub-pixel precision.
inline constexpr double recordMaxCoordinate = 1048576.0;
// Strings and asset paths; the file's own size limit is lower than the u32 length allows.
inline constexpr std::size_t maxRecordStringBytes = 16u << 20;

// How the reader makes an element before reading it: value-initialized, or a placeholder for a
// type without a default (the read overwrites every field or fails).
template <class T>
struct RecordBlank {
    static T make() { return T{}; }
};
template <>
struct RecordBlank<AssetPath> {
    static AssetPath make();
};

class RecordWriter {
public:
    static constexpr bool reading = false;

    explicit RecordWriter(ByteWriter& out)
        : out_(out)
    {
    }

    Status boolean(std::string_view, const bool& value)
    {
        out_.boolean(value);
        return {};
    }
    template <std::integral T>
    Status integer(std::string_view, const T& value, T = std::numeric_limits<T>::lowest(), T = std::numeric_limits<T>::max())
    {
        static_assert(sizeof(T) == 4 || sizeof(T) == 8, "records store 32- and 64-bit integers");
        if constexpr (sizeof(T) == 4 && std::is_signed_v<T>) out_.i32(value);
        else if constexpr (sizeof(T) == 4) out_.u32(value);
        else if constexpr (std::is_signed_v<T>) out_.i64(value);
        else out_.u64(value);
        return {};
    }
    Status number(std::string_view, const float& value, double, double)
    {
        out_.f32(value);
        return {};
    }
    Status point(std::string_view, const Vec2& value)
    {
        out_.f32(value.x);
        out_.f32(value.y);
        return {};
    }
    Status identifier(std::string_view, const std::string& value)
    {
        out_.string(value);
        return {};
    }
    Status digest(std::string_view, const Sha256Digest& value)
    {
        out_.bytes(std::as_bytes(std::span(value)));
        return {};
    }
    Status text(std::string_view, const std::string& value)
    {
        out_.string(value);
        return {};
    }
    Status path(std::string_view, const AssetPath& value)
    {
        out_.string(value.view());
        return {};
    }
    template <class E>
        requires std::is_enum_v<E>
    Status enumeration(std::string_view, const E& value, std::size_t)
    {
        out_.u8(static_cast<std::uint8_t>(value));
        return {};
    }
    // The alternative of a variant, given by the caller (0 to count - 1).
    Status tag(std::string_view, std::uint8_t& value, std::size_t)
    {
        out_.u8(value);
        return {};
    }

    // The value fields of the plain types: booleans, points, asset paths and text.
    Status value(std::string_view name, const bool& v) { return boolean(name, v); }
    Status value(std::string_view name, const Vec2& v) { return point(name, v); }
    Status value(std::string_view name, const AssetPath& v) { return path(name, v); }
    Status value(std::string_view name, const std::string& v) { return text(name, v); }

    template <class T, class F>
    Status optional(std::string_view, const std::optional<T>& value, F&& fields)
    {
        out_.boolean(value.has_value());
        if (value) return std::invoke(fields, *this, *value);
        return {};
    }
    template <class T>
    Status optional(std::string_view name, const std::optional<T>& value)
    {
        return optional(name, value, [](RecordWriter& io, const T& v) { return io.value({}, v); });
    }
    template <class T, class F>
    Status list(std::string_view name, const std::vector<T>& values, std::size_t limit, F&& fields)
    {
        if (auto status = checkCount(name, values.size(), limit); !status) return status;
        out_.u32(static_cast<std::uint32_t>(values.size()));
        for (const T& v : values) {
            if (auto status = std::invoke(fields, *this, v); !status) return status;
        }
        return {};
    }
    template <class T>
    Status list(std::string_view name, const std::vector<T>& values, std::size_t limit)
    {
        return list(name, values, limit, [](RecordWriter& io, const T& v) { return io.value({}, v); });
    }
    // Keys are identifiers; the map's order is the sorted order the reader requires.
    template <class T, class F>
    Status map(std::string_view name, const std::map<std::string, T, std::less<>>& values, std::size_t limit, F&& fields)
    {
        if (auto status = checkCount(name, values.size(), limit); !status) return status;
        out_.u32(static_cast<std::uint32_t>(values.size()));
        for (const auto& [key, v] : values) {
            out_.string(key);
            if (auto status = std::invoke(fields, *this, v); !status) return status;
        }
        return {};
    }
    template <class T>
    Status map(std::string_view name, const std::map<std::string, T, std::less<>>& values, std::size_t limit)
    {
        return map(name, values, limit, [](RecordWriter& io, const T& v) { return io.value({}, v); });
    }
    template <class F>
    Status group(std::string_view, F&& fields)
    {
        return std::invoke(fields, *this);
    }

private:
    // The reader's limit holds for the writer too: a record it would reject is never written.
    static Status checkCount(std::string_view name, std::size_t count, std::size_t limit)
    {
        if (count <= limit) return {};
        return makeError(ErrorCode::InvalidData, concat(name, ": ", count, " entries exceed the limit of ", limit));
    }

    ByteWriter& out_;
};

class RecordReader {
public:
    static constexpr bool reading = true;

    // `body` starts at `baseOffset` of the file (for offsets in messages). Messages:
    // "<sourceName>: <what>: <field path>: <reason>", InvalidData.
    RecordReader(std::span<const std::byte> body, std::size_t baseOffset, std::string_view sourceName, std::string_view what)
        : in_(body, baseOffset)
        , source_(sourceName)
        , what_(what)
    {
    }

    Status boolean(std::string_view name, bool& value)
    {
        std::uint8_t raw = 0;
        if (!in_.u8(raw)) return truncated(name);
        if (raw > 1) return fail(name, concat("expected a boolean (0 or 1), found ", static_cast<unsigned>(raw)));
        value = raw == 1;
        return {};
    }
    template <std::integral T>
    Status integer(std::string_view name, T& value, T minimum = std::numeric_limits<T>::lowest(),
                   T maximum = std::numeric_limits<T>::max())
    {
        static_assert(sizeof(T) == 4 || sizeof(T) == 8, "records store 32- and 64-bit integers");
        bool read = false;
        if constexpr (sizeof(T) == 4 && std::is_signed_v<T>) {
            std::int32_t raw = 0;
            read = in_.i32(raw);
            value = raw;
        } else if constexpr (sizeof(T) == 4) {
            std::uint32_t raw = 0;
            read = in_.u32(raw);
            value = raw;
        } else if constexpr (std::is_signed_v<T>) {
            std::int64_t raw = 0;
            read = in_.i64(raw);
            value = raw;
        } else {
            std::uint64_t raw = 0;
            read = in_.u64(raw);
            value = raw;
        }
        if (!read) return truncated(name);
        if (value < minimum || value > maximum) return fail(name, concat(value, " is outside ", minimum, " to ", maximum));
        return {};
    }
    Status number(std::string_view name, float& value, double minimum, double maximum)
    {
        if (!in_.f32(value)) return truncated(name);
        if (!isFinite(value) || !(static_cast<double>(value) >= minimum) || static_cast<double>(value) > maximum) {
            return fail(name, concat(value, " is not a finite number from ", minimum, " to ", maximum));
        }
        return {};
    }
    Status point(std::string_view name, Vec2& value)
    {
        if (!in_.f32(value.x) || !in_.f32(value.y)) return truncated(name);
        for (const float c : {value.x, value.y}) {
            if (!isFinite(c) || static_cast<double>(c) > recordMaxCoordinate || static_cast<double>(c) < -recordMaxCoordinate) {
                return fail(name, concat("(", value.x, ", ", value.y, ") is not a point within ", recordMaxCoordinate));
            }
        }
        return {};
    }
    Status identifier(std::string_view name, std::string& value);
    Status digest(std::string_view name, Sha256Digest& value)
    {
        std::span<const std::byte> raw;
        if (!in_.span(value.size(), raw)) return truncated(name);
        for (std::size_t i = 0; i < value.size(); ++i) value[i] = static_cast<std::uint8_t>(raw[i]);
        return {};
    }
    Status text(std::string_view name, std::string& value)
    {
        if (!in_.string(value, maxRecordStringBytes)) return badString(name);
        return {};
    }
    Status path(std::string_view name, AssetPath& value);
    template <class E>
        requires std::is_enum_v<E>
    Status enumeration(std::string_view name, E& value, std::size_t count)
    {
        std::uint8_t raw = 0;
        if (auto status = tag(name, raw, count); !status) return status;
        value = static_cast<E>(raw);
        return {};
    }
    Status tag(std::string_view name, std::uint8_t& value, std::size_t count)
    {
        if (!in_.u8(value)) return truncated(name);
        if (value >= count) return fail(name, concat("unknown value ", static_cast<unsigned>(value), " (expected 0 to ", count - 1, ")"));
        return {};
    }

    Status value(std::string_view name, bool& v) { return boolean(name, v); }
    Status value(std::string_view name, Vec2& v) { return point(name, v); }
    Status value(std::string_view name, AssetPath& v) { return path(name, v); }
    Status value(std::string_view name, std::string& v) { return text(name, v); }

    template <class T, class F>
    Status optional(std::string_view name, std::optional<T>& value, F&& fields)
    {
        bool present = false;
        if (auto status = boolean(name, present); !status) return status;
        value.reset();
        if (!present) return {};
        const Scope scope(*this, name);
        T item = RecordBlank<T>::make();
        if (auto status = std::invoke(fields, *this, item); !status) return status;
        value = std::move(item);
        return {};
    }
    template <class T>
    Status optional(std::string_view name, std::optional<T>& value)
    {
        return optional(name, value, [](RecordReader& io, T& v) { return io.value({}, v); });
    }
    template <class T, class F>
    Status list(std::string_view name, std::vector<T>& values, std::size_t limit, F&& fields)
    {
        std::uint32_t count = 0;
        if (auto status = itemCount(name, limit, count); !status) return status;
        const Scope scope(*this, name);
        values.clear();
        values.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            const Scope element(*this, i);
            T item = RecordBlank<T>::make();
            if (auto status = std::invoke(fields, *this, item); !status) return status;
            values.push_back(std::move(item));
        }
        return {};
    }
    template <class T>
    Status list(std::string_view name, std::vector<T>& values, std::size_t limit)
    {
        return list(name, values, limit, [](RecordReader& io, T& v) { return io.value({}, v); });
    }
    template <class T, class F>
    Status map(std::string_view name, std::map<std::string, T, std::less<>>& values, std::size_t limit, F&& fields)
    {
        std::uint32_t count = 0;
        if (auto status = itemCount(name, limit, count); !status) return status;
        const Scope scope(*this, name);
        values.clear();
        std::string previous;
        for (std::uint32_t i = 0; i < count; ++i) {
            std::string key;
            if (auto status = identifier({}, key); !status) return status;
            if (i > 0 && !(previous < key)) {
                return fail({}, concat("key '", key, "' is not after '", previous, "' (keys are sorted and unique)"));
            }
            const Scope entry(*this, std::string_view(key));
            T item = RecordBlank<T>::make();
            if (auto status = std::invoke(fields, *this, item); !status) return status;
            previous = key;
            values.emplace(std::move(key), std::move(item));
        }
        return {};
    }
    template <class T>
    Status map(std::string_view name, std::map<std::string, T, std::less<>>& values, std::size_t limit)
    {
        return map(name, values, limit, [](RecordReader& io, T& v) { return io.value({}, v); });
    }
    template <class F>
    Status group(std::string_view name, F&& fields)
    {
        const Scope scope(*this, name);
        return std::invoke(fields, *this);
    }

    // After the last field: nothing may follow.
    [[nodiscard]] Status finish() const;
    // A failure of a record type's own checks: "<source>: <what>: <path>: <reason>".
    [[nodiscard]] std::unexpected<Error> fail(std::string_view name, std::string_view reason) const;

private:
    // Appends ".name" (or "[index]") to the field path while it lives.
    class Scope {
    public:
        Scope(RecordReader& reader, std::string_view name)
            : reader_(reader)
            , size_(reader.path_.size())
        {
            if (name.empty()) return;
            if (!reader.path_.empty()) reader.path_ += '.';
            reader.path_ += name;
        }
        Scope(RecordReader& reader, std::uint32_t index)
            : reader_(reader)
            , size_(reader.path_.size())
        {
            reader.path_ += concat("[", index, "]");
        }
        ~Scope() { reader_.path_.resize(size_); }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

    private:
        RecordReader& reader_;
        std::size_t size_;
    };

    static bool isFinite(float value) noexcept { return std::isfinite(value); }
    Status itemCount(std::string_view name, std::size_t limit, std::uint32_t& count);
    [[nodiscard]] std::unexpected<Error> truncated(std::string_view name) const;
    [[nodiscard]] std::unexpected<Error> badString(std::string_view name) const;

    ByteReader in_;
    std::string source_;
    std::string_view what_;
    std::string path_;
};

} // namespace schuimm

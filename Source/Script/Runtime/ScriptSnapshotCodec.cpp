#include "Script/Runtime/ScriptSnapshotCodec.h"

#include "Core/Common/CheckedMath.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Text/Utf8.h"

#include <limits>

namespace schuimm::script::snapshot {

namespace {

// What decoding charges per element: a fixed estimate of the memory it takes (the same on every
// platform, so the same bytes are accepted or refused everywhere).
constexpr std::size_t valueCost = 64;
constexpr std::size_t frameCost = 16;
constexpr std::size_t recordCost = 128;
constexpr std::size_t coroutineCost = 256;

constexpr std::size_t maxImageSide = 1u << 15;
constexpr std::size_t maxStackFrames = 4096;

} // namespace

// --- decoder -----------------------------------------------------------------------------------------

std::string SnapshotDecoder::concatWhat(std::string_view a, std::string_view b) { return concat(a, b); }

Error SnapshotDecoder::error() const
{
    return Error{ErrorCode::InvalidData, concat("snapshot encoding invalid: ", problem_.empty() ? "unknown problem" : problem_)};
}

bool SnapshotDecoder::fail(std::string_view what)
{
    if (problem_.empty()) problem_ = concat(what, " at offset ", reader_.offset());
    return false;
}

#define SCHUIMM_READ(call, what) \
    do { \
        if (failed()) return false; \
        if (!reader_.call) return fail(concat("truncated ", what)); \
        return true; \
    } while (false)

bool SnapshotDecoder::u8(std::uint8_t& v, std::string_view what) { SCHUIMM_READ(u8(v), what); }
bool SnapshotDecoder::u16(std::uint16_t& v, std::string_view what) { SCHUIMM_READ(u16(v), what); }
bool SnapshotDecoder::u32(std::uint32_t& v, std::string_view what) { SCHUIMM_READ(u32(v), what); }
bool SnapshotDecoder::u64(std::uint64_t& v, std::string_view what) { SCHUIMM_READ(u64(v), what); }
bool SnapshotDecoder::i32(std::int32_t& v, std::string_view what) { SCHUIMM_READ(i32(v), what); }
bool SnapshotDecoder::i64(std::int64_t& v, std::string_view what) { SCHUIMM_READ(i64(v), what); }
bool SnapshotDecoder::f32(float& v, std::string_view what) { SCHUIMM_READ(f32(v), what); }
bool SnapshotDecoder::f64(double& v, std::string_view what) { SCHUIMM_READ(f64(v), what); }

#undef SCHUIMM_READ

bool SnapshotDecoder::boolean(bool& v, std::string_view what)
{
    if (failed()) return false;
    std::uint8_t raw = 0;
    if (!reader_.u8(raw)) return fail(concat("truncated ", what));
    if (raw > 1) return fail(concat("an invalid boolean ", static_cast<unsigned>(raw), " in ", what));
    v = raw == 1;
    return true;
}

bool SnapshotDecoder::string(std::string& v, std::string_view what)
{
    if (failed()) return false;
    std::uint32_t length = 0;
    if (!reader_.u32(length)) return fail(concat("truncated ", what));
    if (length > maxEncodedString) return fail(concat("a ", length, "-byte ", what, " (at most ", maxEncodedString, ")"));
    if (length > reader_.remaining()) return fail(concat("truncated ", what));
    if (!charge(length, what)) return false;
    if (!reader_.text(length, v)) return fail(concat("truncated ", what));
    if (!utf8::isValid(v)) return fail(concat(what, " is not valid UTF-8"));
    return true;
}

bool SnapshotDecoder::count(std::size_t& v, std::size_t maxCount, std::size_t minimumSize, std::size_t elementCost,
                            std::string_view what)
{
    std::uint32_t raw = 0;
    if (!u32(raw, concat("the count of ", what))) return false;
    if (raw > maxCount) return fail(concat(raw, " ", what, " (at most ", maxCount, ")"));
    if (!reader_.plausibleCount(raw, minimumSize)) return fail(concat(raw, " ", what, " cannot fit in the rest of the input"));
    if (!charge(static_cast<std::uint64_t>(raw) * elementCost, what)) return false;
    v = raw;
    return true;
}

bool SnapshotDecoder::charge(std::uint64_t bytes, std::string_view what)
{
    if (failed()) return false;
    if (bytes > budget_) return fail(concat(what, " exceed the decoding budget"));
    budget_ -= bytes;
    return true;
}

bool SnapshotDecoder::finish()
{
    if (failed()) return false;
    if (!reader_.atEnd()) return fail(concat(reader_.remaining(), " unexpected trailing bytes"));
    return true;
}

// --- primitives --------------------------------------------------------------------------------------

namespace {

void encodeType(ByteWriter& out, const TypeRef& type)
{
    out.u8(static_cast<std::uint8_t>(type.kind));
    out.u16(type.enumIndex);
    out.u8(static_cast<std::uint8_t>(type.elementKind));
}

bool decodeScriptType(SnapshotDecoder& in, ScriptType& type, std::string_view what)
{
    std::uint8_t raw = 0;
    if (!in.u8(raw, what)) return false;
    const auto decoded = scriptTypeFromByte(raw);
    if (!decoded) return in.fail(concat("an unknown type ", static_cast<unsigned>(raw), " in ", what));
    type = *decoded;
    return true;
}

bool decodeType(SnapshotDecoder& in, TypeRef& type)
{
    return decodeScriptType(in, type.kind, "a type") && in.u16(type.enumIndex, "an enum index") &&
           decodeScriptType(in, type.elementKind, "an element type");
}

bool usesReference(ScriptType type) noexcept
{
    switch (type) {
    case ScriptType::Object:
    case ScriptType::Actor:
    case ScriptType::Item:
    case ScriptType::Layer:
    case ScriptType::Interface:
    case ScriptType::Sound:
    case ScriptType::Room:
    case ScriptType::Coroutine:
    case ScriptType::Operation:
    case ScriptType::Array:
    case ScriptType::Image: return true;
    default: return false;
    }
}

void encodePosition(ByteWriter& out, const SourcePosition& position)
{
    out.u32(position.line);
    out.u32(position.column);
}

bool decodePosition(SnapshotDecoder& in, SourcePosition& position)
{
    return in.u32(position.line, "a source line") && in.u32(position.column, "a source column");
}

} // namespace

void encodeReference(ByteWriter& out, const Reference& reference)
{
    out.u8(static_cast<std::uint8_t>(reference.domain));
    out.u8(static_cast<std::uint8_t>(reference.state));
    out.u32(reference.isNull() ? 0 : reference.id);
}

bool decodeReference(SnapshotDecoder& in, Reference& reference)
{
    if (!in.enumeration(reference.domain, lastDomain, "a reference domain") ||
        !in.enumeration(reference.state, Reference::State::Stale, "a reference state") || !in.u32(reference.id, "a reference id")) {
        return false;
    }
    if (reference.isNull() && reference.id != 0) return in.fail("a null reference with an id");
    return true;
}

void encodeValue(ByteWriter& out, const ValueRecord& value)
{
    out.u8(static_cast<std::uint8_t>(value.type));
    switch (value.type) {
    case ScriptType::None: break;
    case ScriptType::Bool: out.boolean(value.boolValue); break;
    case ScriptType::Int: out.i64(value.intValue); break;
    case ScriptType::Float: out.f64(value.x); break;
    case ScriptType::Vec2:
        out.f64(value.x);
        out.f64(value.y);
        break;
    case ScriptType::String: out.string(value.text); break;
    case ScriptType::Enum:
        out.u16(value.enumIndex);
        out.u32(value.ordinal);
        break;
    default:
        if (usesReference(value.type)) encodeReference(out, value.reference);
        break;
    }
}

bool decodeValue(SnapshotDecoder& in, ValueRecord& value)
{
    value = ValueRecord{};
    if (!decodeScriptType(in, value.type, "a value type")) return false;
    switch (value.type) {
    case ScriptType::None: return true;
    case ScriptType::Bool: return in.boolean(value.boolValue, "a bool value");
    case ScriptType::Int: return in.i64(value.intValue, "an int value");
    case ScriptType::Float: return in.f64(value.x, "a float value");
    case ScriptType::Vec2: return in.f64(value.x, "a vec2 value") && in.f64(value.y, "a vec2 value");
    case ScriptType::String: return in.string(value.text, "a string value");
    case ScriptType::Enum: return in.u16(value.enumIndex, "an enum index") && in.u32(value.ordinal, "an enum ordinal");
    case ScriptType::Any:
    case ScriptType::Entity: return in.fail(concat("a value of the declared-only type ", toString(value.type)));
    default:
        if (usesReference(value.type)) return decodeReference(in, value.reference);
        return in.fail("a value of an unknown type");
    }
}

void encodePause(ByteWriter& out, const PauseRecord& pause)
{
    out.u8(static_cast<std::uint8_t>(pause.key));
    encodeReference(out, pause.hostKey);
    out.boolean(pause.override.has_value());
    if (pause.override) out.boolean(*pause.override);
}

bool decodePause(SnapshotDecoder& in, PauseRecord& pause)
{
    bool hasOverride = false;
    if (!in.enumeration(pause.key, PauseRecord::Key::Host, "a pause key kind") || !decodeReference(in, pause.hostKey) ||
        !in.boolean(hasOverride, "a pause override flag")) {
        return false;
    }
    pause.override.reset();
    if (hasOverride) {
        bool value = false;
        if (!in.boolean(value, "a pause override")) return false;
        pause.override = value;
    }
    return true;
}

void encodeError(ByteWriter& out, const ScriptError& error)
{
    out.u8(static_cast<std::uint8_t>(error.kind));
    out.string(error.message);
    out.string(error.script);
    out.string(error.function);
    encodePosition(out, error.position);
    encodeVector(out, error.stack, [](ByteWriter& o, const StackFrameInfo& frame) {
        o.string(frame.function);
        o.string(frame.script);
        encodePosition(o, frame.position);
    });
}

bool decodeError(SnapshotDecoder& in, ScriptError& error)
{
    return in.enumeration(error.kind, ScriptErrorKind::InvalidBytecode, "an error kind") && in.string(error.message, "an error message") &&
           in.string(error.script, "an error script") && in.string(error.function, "an error function") &&
           decodePosition(in, error.position) &&
           decodeVector(in, error.stack, maxStackFrames, 16, recordCost, "stack frames", [](SnapshotDecoder& d, StackFrameInfo& frame) {
               return d.string(frame.function, "a stack frame function") && d.string(frame.script, "a stack frame script") &&
                      decodePosition(d, frame.position);
           });
}

// --- records -----------------------------------------------------------------------------------------

namespace {

void encodeToken(ByteWriter& out, const TokenRecord& token)
{
    out.u8(static_cast<std::uint8_t>(token.state));
    out.boolean(token.delivered);
    out.boolean(token.awaitable);
    out.string(token.notAwaitableMessage);
    encodeValue(out, token.result);
    out.boolean(token.error.has_value());
    if (token.error) encodeError(out, *token.error);
    out.string(token.cancelReason);
}

bool decodeToken(SnapshotDecoder& in, TokenRecord& token)
{
    bool hasError = false;
    if (!in.enumeration(token.state, CompletionToken::State::Cancelled, "a token state") || !in.boolean(token.delivered, "a token delivery") ||
        !in.boolean(token.awaitable, "a token awaitability") || !in.string(token.notAwaitableMessage, "a token message") ||
        !decodeValue(in, token.result) || !in.boolean(hasError, "a token error flag")) {
        return false;
    }
    token.error.reset();
    if (hasError) {
        ScriptError error;
        if (!decodeError(in, error)) return false;
        token.error = std::move(error);
    }
    return in.string(token.cancelReason, "a token cancel reason");
}

void encodeImage(ByteWriter& out, const ImageRecord& image)
{
    out.i32(image.width);
    out.i32(image.height);
    out.u32(static_cast<std::uint32_t>(image.pixels.size()));
    out.bytes(std::span<const std::byte>(reinterpret_cast<const std::byte*>(image.pixels.data()), image.pixels.size()));
}

bool decodeImage(SnapshotDecoder& in, ImageRecord& image)
{
    std::uint32_t length = 0;
    if (!in.i32(image.width, "an image width") || !in.i32(image.height, "an image height") || !in.u32(length, "an image size")) {
        return false;
    }
    if (image.width < 0 || image.height < 0 || static_cast<std::size_t>(image.width) > maxImageSide ||
        static_cast<std::size_t>(image.height) > maxImageSide) {
        return in.fail(concat("an image of ", image.width, " x ", image.height, " pixels"));
    }
    // At most 2^15 × 2^15 × 4 = 2^32: fits in 64 bits everywhere.
    const std::uint64_t expected = static_cast<std::uint64_t>(image.width) * static_cast<std::uint64_t>(image.height) * 4u;
    if (length != expected) return in.fail(concat("an image of ", image.width, " x ", image.height, " with ", length, " bytes of pixels"));
    std::span<const std::byte> pixels;
    if (length > in.reader().remaining()) return in.fail("truncated image pixels");
    if (!in.charge(length, "image pixels")) return false;
    if (!in.reader().span(length, pixels)) return in.fail("truncated image pixels");
    image.pixels.resize(length);
    for (std::size_t i = 0; i < length; ++i) image.pixels[i] = static_cast<std::uint8_t>(pixels[i]);
    return true;
}

void encodeBehaviour(ByteWriter& out, const BehaviourRecord& behaviour)
{
    out.u32(behaviour.behaviour);
    encodeValue(out, behaviour.self);
    encodeVector(out, behaviour.variables, encodeValue);
    out.boolean(behaviour.expired);
}

bool decodeBehaviour(SnapshotDecoder& in, BehaviourRecord& behaviour)
{
    return in.u32(behaviour.behaviour, "a behaviour index") && decodeValue(in, behaviour.self) &&
           decodeVector(in, behaviour.variables, maxRecordsPerDomain, 1, valueCost, "instance variables", decodeValue) &&
           in.boolean(behaviour.expired, "a behaviour expiry");
}

void encodeCoroutine(ByteWriter& out, const CoroutineRecord& coroutine)
{
    out.boolean(coroutine.suspendable);
    encodeReference(out, coroutine.behaviour);
    encodeVector(out, coroutine.frames, [](ByteWriter& o, const FrameRecord& frame) {
        o.u32(frame.function);
        o.u32(frame.ip);
        o.u32(frame.base);
        o.u32(frame.returnRegister);
    });
    encodeVector(out, coroutine.registers, encodeValue);
    out.u8(static_cast<std::uint8_t>(coroutine.resume));
    out.u8(static_cast<std::uint8_t>(coroutine.state));
    out.boolean(coroutine.timedWait);
    out.i64(coroutine.waitRemaining);
    encodePause(out, coroutine.pause);
    encodeReference(out, coroutine.owner);
    encodeReference(out, coroutine.awaiting);
    out.u32(coroutine.awaitResultRegister);
    out.u32(coroutine.awaitImport);
    out.boolean(coroutine.abandonCancels);
    encodeReference(out, coroutine.completion);
    out.boolean(coroutine.budgetWarned);
}

bool decodeCoroutine(SnapshotDecoder& in, CoroutineRecord& coroutine)
{
    return in.boolean(coroutine.suspendable, "a coroutine's suspendability") && decodeReference(in, coroutine.behaviour) &&
           decodeVector(in, coroutine.frames, maxRecordsPerDomain, 16, frameCost, "call frames",
                        [](SnapshotDecoder& d, FrameRecord& frame) {
                            return d.u32(frame.function, "a frame function") && d.u32(frame.ip, "a frame ip") &&
                                   d.u32(frame.base, "a frame base") && d.u32(frame.returnRegister, "a frame return register");
                        }) &&
           decodeVector(in, coroutine.registers, maxRecordsPerDomain, 1, valueCost, "registers", decodeValue) &&
           in.enumeration(coroutine.resume, ResumeKind::Preempted, "a resume kind") &&
           in.enumeration(coroutine.state, CoroutineState::Cancelled, "a coroutine state") &&
           in.boolean(coroutine.timedWait, "a timed wait flag") && in.i64(coroutine.waitRemaining, "a wait time") &&
           decodePause(in, coroutine.pause) && decodeReference(in, coroutine.owner) && decodeReference(in, coroutine.awaiting) &&
           in.u32(coroutine.awaitResultRegister, "an await result register") && in.u32(coroutine.awaitImport, "an await import") &&
           in.boolean(coroutine.abandonCancels, "an abandon flag") && decodeReference(in, coroutine.completion) &&
           in.boolean(coroutine.budgetWarned, "a budget warning flag");
}

} // namespace

void encodeScriptSnapshot(ByteWriter& out, const ScriptSnapshot& snapshot)
{
    encodeVector(out, snapshot.globals, encodeValue);
    encodeVector(out, snapshot.arrays, [](ByteWriter& o, const ArrayRecord& array) {
        encodeType(o, array.element);
        encodeVector(o, array.values, encodeValue);
    });
    encodeVector(out, snapshot.images, encodeImage);
    encodeVector(out, snapshot.tokens, encodeToken);
    encodeVector(out, snapshot.behaviours, encodeBehaviour);
    encodeVector(out, snapshot.coroutines, encodeCoroutine);
    out.u32(snapshot.staleCoroutines);
    out.i64(snapshot.timeNanoseconds);
}

bool decodeScriptSnapshot(SnapshotDecoder& in, ScriptSnapshot& snapshot)
{
    return decodeVector(in, snapshot.globals, maxRecordsPerDomain, 1, valueCost, "globals", decodeValue) &&
           decodeVector(in, snapshot.arrays, maxRecordsPerDomain, 8, recordCost, "arrays",
                        [](SnapshotDecoder& d, ArrayRecord& array) {
                            return decodeType(d, array.element) &&
                                   decodeVector(d, array.values, maxRecordsPerDomain, 1, valueCost, "array values", decodeValue);
                        }) &&
           decodeVector(in, snapshot.images, maxRecordsPerDomain, 12, recordCost, "images", decodeImage) &&
           decodeVector(in, snapshot.tokens, maxRecordsPerDomain, 13, recordCost, "tokens", decodeToken) &&
           decodeVector(in, snapshot.behaviours, maxRecordsPerDomain, 10, recordCost, "behaviours", decodeBehaviour) &&
           decodeVector(in, snapshot.coroutines, maxRecordsPerDomain, 60, coroutineCost, "coroutines", decodeCoroutine) &&
           in.u32(snapshot.staleCoroutines, "the stale coroutine count") && in.i64(snapshot.timeNanoseconds, "the scheduler clock");
}

} // namespace schuimm::script::snapshot

#pragma once

// The binary encoding of script snapshots (Documentation/Architecture/SaveFiles.md, "Snapshot
// encoding"): every field of every record, explicitly, little-endian (Core/Common/BinaryIO.h).
//
//   * Encoding is deterministic: the records are ordered vectors and are written in order.
//   * Decoding treats its input as untrusted. It checks lengths, counts, tags and enum values
//     before it allocates anything and charges every allocation to a budget; it produces a
//     structurally valid ScriptSnapshot only. Whether that snapshot is consistent (references in
//     range, types that fit the program, ...) is validateScriptSnapshot's question.
//
// The adventure layer encodes the rest of a session with the same writer and decoder.

#include "Core/Common/BinaryIO.h"
#include "Core/Common/Error.h"
#include "Script/Runtime/ScriptSnapshot.h"

#include <cstdint>
#include <utility>
#include <vector>
#include <string>
#include <string_view>

namespace schuimm::script::snapshot {

// Decoding limits (SaveFiles.md, "Decoding limits").
inline constexpr std::size_t maxEncodedString = 1u << 20;       // Bytes of one string.
inline constexpr std::uint64_t maxDecodedBytes = 768ull << 20;  // Everything a snapshot allocates.

// A bounded reader of untrusted snapshot bytes: the reader, an allocation budget and the first
// problem found. Each read returns false once something is wrong; error() says what and where.
class SnapshotDecoder {
public:
    explicit SnapshotDecoder(std::span<const std::byte> bytes, std::uint64_t budget = maxDecodedBytes)
        : reader_(bytes)
        , budget_(budget)
    {
    }

    [[nodiscard]] ByteReader& reader() noexcept { return reader_; }
    [[nodiscard]] bool failed() const noexcept { return !problem_.empty(); }
    // InvalidData naming the first problem and its offset.
    [[nodiscard]] Error error() const;
    // Records a problem (the first one wins); always returns false.
    bool fail(std::string_view what);

    bool u8(std::uint8_t& v, std::string_view what);
    bool u16(std::uint16_t& v, std::string_view what);
    bool u32(std::uint32_t& v, std::string_view what);
    bool u64(std::uint64_t& v, std::string_view what);
    bool i32(std::int32_t& v, std::string_view what);
    bool i64(std::int64_t& v, std::string_view what);
    bool f32(float& v, std::string_view what);
    bool f64(double& v, std::string_view what);
    bool boolean(bool& v, std::string_view what);
    bool string(std::string& v, std::string_view what);
    // An enum stored as one byte, at most `last`.
    template <typename E>
    bool enumeration(E& v, E last, std::string_view what)
    {
        std::uint8_t raw = 0;
        if (!u8(raw, what)) return false;
        if (raw > static_cast<std::uint8_t>(last)) return fail(concatWhat("an unknown value of ", what));
        v = static_cast<E>(raw);
        return true;
    }
    // A u32 element count, at most `maxCount`, that the remaining input can hold at
    // `minimumSize` bytes per element; charges count × `elementCost` to the budget.
    bool count(std::size_t& v, std::size_t maxCount, std::size_t minimumSize, std::size_t elementCost, std::string_view what);
    // Charges `bytes` to the budget.
    bool charge(std::uint64_t bytes, std::string_view what);
    // Fails unless every byte was read.
    bool finish();

private:
    static std::string concatWhat(std::string_view a, std::string_view b);

    ByteReader reader_;
    std::uint64_t budget_;
    std::string problem_;
};

// A u32 count, then the elements.
template <typename T, typename Encode>
void encodeVector(ByteWriter& out, const std::vector<T>& items, Encode encode)
{
    out.u32(static_cast<std::uint32_t>(items.size()));
    for (const T& item : items) encode(out, item);
}

template <typename T, typename Decode>
bool decodeVector(SnapshotDecoder& in, std::vector<T>& items, std::size_t maxCount, std::size_t minimumSize,
                  std::size_t elementCost, std::string_view what, Decode decode)
{
    std::size_t count = 0;
    if (!in.count(count, maxCount, minimumSize, elementCost, what)) return false;
    items.clear();
    items.reserve(count); // Checked against the input and the budget by count().
    for (std::size_t i = 0; i < count; ++i) {
        T item{};
        if (!decode(in, item)) return false;
        items.push_back(std::move(item));
    }
    return true;
}

// The parts, exposed for the adventure codec and for tests.
void encodeReference(ByteWriter& out, const Reference& reference);
bool decodeReference(SnapshotDecoder& in, Reference& reference);
void encodeValue(ByteWriter& out, const ValueRecord& value);
bool decodeValue(SnapshotDecoder& in, ValueRecord& value);
void encodePause(ByteWriter& out, const PauseRecord& pause);
bool decodePause(SnapshotDecoder& in, PauseRecord& pause);
void encodeError(ByteWriter& out, const ScriptError& error);
bool decodeError(SnapshotDecoder& in, ScriptError& error);

void encodeScriptSnapshot(ByteWriter& out, const ScriptSnapshot& snapshot);
bool decodeScriptSnapshot(SnapshotDecoder& in, ScriptSnapshot& snapshot);

} // namespace schuimm::script::snapshot

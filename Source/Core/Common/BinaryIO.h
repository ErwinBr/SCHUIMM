#pragma once

// Little-endian binary reading and writing for the engine's own formats (compiled bytecode,
// save files). Explicit sizes only: no struct dumps, no size_t, no native byte order.
//
//   * ByteWriter appends to a byte vector.
//   * ByteReader reads from a span and never reads past its end: every read returns false at
//     the end and leaves the value unspecified. Variable-length data is checked against what
//     remains before anything is allocated (plausibleCount).
//
// Floating-point values are written as their IEEE 754 bit patterns, so every value (NaN
// payloads, signed zeros, infinities) reads back exactly.

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm {

class ByteWriter {
public:
    void u8(std::uint8_t value) { bytes_.push_back(static_cast<std::byte>(value)); }
    void u16(std::uint16_t value)
    {
        u8(static_cast<std::uint8_t>(value & 0xFFu));
        u8(static_cast<std::uint8_t>(value >> 8));
    }
    void u32(std::uint32_t value)
    {
        for (int shift = 0; shift < 32; shift += 8) u8(static_cast<std::uint8_t>((value >> shift) & 0xFFu));
    }
    void u64(std::uint64_t value)
    {
        for (int shift = 0; shift < 64; shift += 8) u8(static_cast<std::uint8_t>((value >> shift) & 0xFFu));
    }
    void i32(std::int32_t value) { u32(static_cast<std::uint32_t>(value)); }
    void i64(std::int64_t value) { u64(static_cast<std::uint64_t>(value)); }
    void f32(float value) { u32(std::bit_cast<std::uint32_t>(value)); }
    void f64(double value) { u64(std::bit_cast<std::uint64_t>(value)); }
    void boolean(bool value) { u8(value ? 1 : 0); }
    // The bytes of `text`, without a length.
    void bytes(std::string_view text)
    {
        for (const char ch : text) u8(static_cast<std::uint8_t>(ch));
    }
    void bytes(std::span<const std::byte> data) { bytes_.insert(bytes_.end(), data.begin(), data.end()); }
    // A u32 length, then the bytes. The caller keeps strings below 4 GiB (the formats' own
    // limits are far lower).
    void string(std::string_view text)
    {
        u32(static_cast<std::uint32_t>(text.size()));
        bytes(text);
    }
    void patchU32(std::size_t offset, std::uint32_t value)
    {
        for (int i = 0; i < 4; ++i) {
            bytes_[offset + static_cast<std::size_t>(i)] = static_cast<std::byte>((value >> (8 * i)) & 0xFFu);
        }
    }
    void patchU64(std::size_t offset, std::uint64_t value)
    {
        for (int i = 0; i < 8; ++i) {
            bytes_[offset + static_cast<std::size_t>(i)] = static_cast<std::byte>((value >> (8 * i)) & 0xFFu);
        }
    }
    [[nodiscard]] std::size_t size() const noexcept { return bytes_.size(); }
    [[nodiscard]] std::vector<std::byte>& data() noexcept { return bytes_; }
    [[nodiscard]] std::vector<std::byte> take() noexcept { return std::move(bytes_); }

private:
    std::vector<std::byte> bytes_;
};

class ByteReader {
public:
    // `baseOffset`: where `data` starts in the whole input, for offsets in messages.
    explicit ByteReader(std::span<const std::byte> data, std::size_t baseOffset = 0)
        : data_(data)
        , base_(baseOffset)
    {
    }

    [[nodiscard]] std::size_t remaining() const noexcept { return data_.size() - position_; }
    [[nodiscard]] std::size_t offset() const noexcept { return base_ + position_; }
    [[nodiscard]] bool atEnd() const noexcept { return position_ == data_.size(); }

    bool u8(std::uint8_t& value)
    {
        if (remaining() < 1) return false;
        value = static_cast<std::uint8_t>(data_[position_++]);
        return true;
    }
    bool u16(std::uint16_t& value)
    {
        if (remaining() < 2) return false;
        value = static_cast<std::uint16_t>(static_cast<unsigned>(data_[position_]) |
                                           (static_cast<unsigned>(data_[position_ + 1]) << 8));
        position_ += 2;
        return true;
    }
    bool u32(std::uint32_t& value)
    {
        if (remaining() < 4) return false;
        value = 0;
        for (std::size_t i = 0; i < 4; ++i) value |= static_cast<std::uint32_t>(data_[position_ + i]) << (8 * i);
        position_ += 4;
        return true;
    }
    bool u64(std::uint64_t& value)
    {
        if (remaining() < 8) return false;
        value = 0;
        for (std::size_t i = 0; i < 8; ++i) value |= static_cast<std::uint64_t>(data_[position_ + i]) << (8 * i);
        position_ += 8;
        return true;
    }
    bool i32(std::int32_t& value)
    {
        std::uint32_t raw = 0;
        if (!u32(raw)) return false;
        value = static_cast<std::int32_t>(raw);
        return true;
    }
    bool i64(std::int64_t& value)
    {
        std::uint64_t raw = 0;
        if (!u64(raw)) return false;
        value = static_cast<std::int64_t>(raw);
        return true;
    }
    bool f32(float& value)
    {
        std::uint32_t raw = 0;
        if (!u32(raw)) return false;
        value = std::bit_cast<float>(raw);
        return true;
    }
    bool f64(double& value)
    {
        std::uint64_t raw = 0;
        if (!u64(raw)) return false;
        value = std::bit_cast<double>(raw);
        return true;
    }
    // Strictly 0 or 1.
    bool boolean(bool& value)
    {
        std::uint8_t raw = 0;
        if (!u8(raw) || raw > 1) return false;
        value = raw == 1;
        return true;
    }
    // `length` bytes as text.
    bool text(std::size_t length, std::string& out)
    {
        if (remaining() < length) return false;
        out.assign(reinterpret_cast<const char*>(data_.data() + position_), length);
        position_ += length;
        return true;
    }
    // `length` raw bytes, in place.
    bool span(std::size_t length, std::span<const std::byte>& out)
    {
        if (remaining() < length) return false;
        out = data_.subspan(position_, length);
        position_ += length;
        return true;
    }
    // A u32 length (at most `maxLength`), then that many bytes of valid UTF-8.
    bool string(std::string& out, std::size_t maxLength);

    // Whether `count` entries of at least `minimumSize` bytes each can still follow: rejects
    // counts the input cannot hold before anything is allocated.
    [[nodiscard]] bool plausibleCount(std::uint64_t count, std::size_t minimumSize) const noexcept;

private:
    std::span<const std::byte> data_;
    std::size_t base_;
    std::size_t position_ = 0;
};

} // namespace schuimm

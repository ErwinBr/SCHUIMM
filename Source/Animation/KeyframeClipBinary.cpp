#include "Animation/KeyframeClipBinary.h"

#include "Animation/AnimationResource.h"
#include "Core/Common/BinaryIO.h"
#include "Core/Common/Crc32.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Image/Image.h"
#include "Resource/Json/JsonDecoder.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <utility>

namespace schuimm::animation {

namespace {

constexpr char magic[4] = {'S', 'C', 'K', 'C'};
constexpr std::size_t maxPathBytes = 4096;
constexpr std::size_t maxNodeNameBytes = 256;

void writeValue(ByteWriter& out, NodeProperty property, const KeyValue& value)
{
    switch (property) {
    case NodeProperty::Sprite:
    case NodeProperty::Visible:
    case NodeProperty::FlipX:
    case NodeProperty::FlipY:
    case NodeProperty::DrawOrder: out.i32(value.integer); break;
    case NodeProperty::Position:
    case NodeProperty::Scale:
        out.f32(value.vector.x);
        out.f32(value.vector.y);
        break;
    case NodeProperty::Rotation:
    case NodeProperty::Opacity: out.f32(value.scalar); break;
    case NodeProperty::Tint:
        for (const float factor : value.tint) out.f32(factor);
        break;
    }
}

class Reader {
public:
    Reader(std::span<const std::byte> body, std::string_view source)
        : in_(body, compiledClipHeaderSize)
        , source_(source)
    {
    }

    Result<KeyframeClip> read()
    {
        KeyframeClip clip;
        if (!in_.u32(clip.fps) || !in_.u32(clip.length) || !in_.boolean(clip.loop)) return truncated("the clip");
        if (clip.fps < static_cast<std::uint32_t>(minClipFps) || clip.fps > static_cast<std::uint32_t>(maxClipFps)) {
            return invalid(concat("fps ", clip.fps, " is outside ", minClipFps, " to ", maxClipFps));
        }
        if (clip.length < 1 || clip.length > maxClipLength) {
            return invalid(concat("length ", clip.length, " is outside 1 to ", maxClipLength));
        }
        if (auto status = readSprites(clip); !status) return std::unexpected(status.error());
        if (auto status = readTracks(clip); !status) return std::unexpected(status.error());
        if (auto status = readPaths(clip.spriteSheets, "spritesheet"); !status) return std::unexpected(status.error());
        if (auto status = readPaths(clip.images, "image"); !status) return std::unexpected(status.error());
        if (auto status = readEvents(clip); !status) return std::unexpected(status.error());
        if (!in_.atEnd()) return invalid(concat(in_.remaining(), " unexpected bytes at offset ", in_.offset()));
        return clip;
    }

private:
    Error error(std::string reason) const
    {
        return Error{ErrorCode::InvalidData, concat(source_, ": compiled clip: ", reason)};
    }
    std::unexpected<Error> invalid(std::string reason) const { return std::unexpected(error(std::move(reason))); }
    std::unexpected<Error> truncated(std::string_view what) const
    {
        return invalid(concat("truncated in ", what, " at offset ", in_.offset()));
    }

    Status count(std::uint32_t& out, std::size_t limit, std::size_t minimumSize, std::string_view what)
    {
        if (!in_.u32(out)) return truncated(what);
        if (out > limit) return invalid(concat(out, " ", what, " exceed the limit of ", limit));
        if (!in_.plausibleCount(out, minimumSize)) return truncated(what);
        return {};
    }

    Result<AssetPath> readPath(std::string_view what)
    {
        std::string text;
        if (!in_.string(text, maxPathBytes)) return truncated(what);
        auto parsed = AssetPath::parse(text);
        if (!parsed) return invalid(concat("invalid ", what, " path '", text, "': ", parsed.error().message));
        return parsed;
    }

    Status finite(float value, double limit, std::string_view what)
    {
        if (!std::isfinite(value) || std::fabs(static_cast<double>(value)) > limit) {
            return invalid(concat(what, " ", value, " is not a finite number within ", limit));
        }
        return {};
    }

    Status readSprites(KeyframeClip& clip)
    {
        std::uint32_t sprites = 0;
        if (auto status = count(sprites, maxClipKeyframes, 28, "sprites"); !status) return status;
        clip.sprites.reserve(sprites);
        for (std::uint32_t i = 0; i < sprites; ++i) {
            auto image = readPath("sprite image");
            if (!image) return std::unexpected(image.error());
            SpriteDefinition sprite{std::move(*image), {}, {}};
            if (!in_.i32(sprite.source.x) || !in_.i32(sprite.source.y) || !in_.i32(sprite.source.width) ||
                !in_.i32(sprite.source.height) || !in_.f32(sprite.pivot.x) || !in_.f32(sprite.pivot.y)) {
                return truncated("a sprite");
            }
            constexpr int maxSide = Image::maxDimension;
            if (sprite.source.x < 0 || sprite.source.y < 0 || sprite.source.width <= 0 || sprite.source.height <= 0 ||
                sprite.source.x > maxSide || sprite.source.y > maxSide || sprite.source.width > maxSide ||
                sprite.source.height > maxSide) {
                return invalid(concat("sprite ", i, " has an invalid source rectangle"));
            }
            if (auto status = finite(sprite.pivot.x, json::maxCoordinate, "a pivot coordinate"); !status) return status;
            if (auto status = finite(sprite.pivot.y, json::maxCoordinate, "a pivot coordinate"); !status) return status;
            clip.sprites.push_back(std::move(sprite));
        }
        return {};
    }

    Status readValue(NodeProperty property, std::int32_t spriteCount, KeyValue& value)
    {
        switch (property) {
        case NodeProperty::Sprite:
            if (!in_.i32(value.integer)) return truncated("a keyframe");
            if (value.integer < -1 || value.integer >= spriteCount) {
                return invalid(concat("sprite index ", value.integer, " is outside -1 to ", spriteCount - 1));
            }
            return {};
        case NodeProperty::Visible:
        case NodeProperty::FlipX:
        case NodeProperty::FlipY:
            if (!in_.i32(value.integer)) return truncated("a keyframe");
            if (value.integer != 0 && value.integer != 1) return invalid(concat("flag value ", value.integer, " is not 0 or 1"));
            return {};
        case NodeProperty::DrawOrder:
            if (!in_.i32(value.integer)) return truncated("a keyframe");
            if (value.integer < -maxDrawOrder || value.integer > maxDrawOrder) {
                return invalid(concat("draw order ", value.integer, " is outside ", -maxDrawOrder, " to ", maxDrawOrder));
            }
            return {};
        case NodeProperty::Position:
        case NodeProperty::Scale: {
            if (!in_.f32(value.vector.x) || !in_.f32(value.vector.y)) return truncated("a keyframe");
            const double limit = property == NodeProperty::Position ? json::maxCoordinate : maxNodeScale;
            if (auto status = finite(value.vector.x, limit, nodePropertyName(property)); !status) return status;
            return finite(value.vector.y, limit, nodePropertyName(property));
        }
        case NodeProperty::Rotation:
            if (!in_.f32(value.scalar)) return truncated("a keyframe");
            return finite(value.scalar, maxNodeRotation, "rotation");
        case NodeProperty::Opacity:
            if (!in_.f32(value.scalar)) return truncated("a keyframe");
            if (!(value.scalar >= 0.0f && value.scalar <= 1.0f)) return invalid(concat("opacity ", value.scalar, " is outside 0 to 1"));
            return {};
        case NodeProperty::Tint:
            for (float& factor : value.tint) {
                if (!in_.f32(factor)) return truncated("a keyframe");
                if (!(factor >= 0.0f && factor <= 1.0f)) return invalid(concat("tint factor ", factor, " is outside 0 to 1"));
            }
            return {};
        }
        return invalid("unknown property");
    }

    Status readTracks(KeyframeClip& clip)
    {
        std::uint32_t tracks = 0;
        if (auto status = count(tracks, maxClipTracks, 9, "tracks"); !status) return status;
        if (tracks == 0) return invalid("a clip needs at least one track");
        clip.tracks.reserve(tracks);
        std::set<std::pair<std::string, NodeProperty>> seen;
        std::size_t total = 0;
        const auto spriteCount = static_cast<std::int32_t>(clip.sprites.size());
        for (std::uint32_t t = 0; t < tracks; ++t) {
            Track track;
            std::uint8_t property = 0;
            if (!in_.string(track.node, maxNodeNameBytes) || !in_.u8(property)) return truncated("a track");
            if (!json::isValidIdentifier(track.node)) return invalid(concat("invalid node name '", track.node, "'"));
            if (property >= nodePropertyCount) return invalid(concat("unknown property ", static_cast<int>(property)));
            track.property = static_cast<NodeProperty>(property);
            if (!seen.emplace(track.node, track.property).second) {
                return invalid(concat("node '", track.node, "' has two ", nodePropertyName(track.property), " tracks"));
            }
            std::uint32_t keys = 0;
            if (auto status = count(keys, maxClipKeyframes, 9, "keyframes"); !status) return status;
            if (keys == 0) return invalid(concat("the track of node '", track.node, "' has no keyframes"));
            total += keys;
            if (total > maxClipKeyframes) return invalid(concat("more than ", maxClipKeyframes, " keyframes"));
            track.keyframes.reserve(keys);
            for (std::uint32_t k = 0; k < keys; ++k) {
                Keyframe key;
                std::uint8_t interpolation = 0;
                if (!in_.u32(key.frame) || !in_.u8(interpolation)) return truncated("a keyframe");
                if (key.frame > clip.length) return invalid(concat("keyframe frame ", key.frame, " is past the length ", clip.length));
                if (!track.keyframes.empty() && key.frame <= track.keyframes.back().frame) {
                    return invalid(concat("keyframes of node '", track.node, "' are not in increasing frame order"));
                }
                if (interpolation > static_cast<std::uint8_t>(Interpolation::EaseInOut)) {
                    return invalid(concat("unknown interpolation ", static_cast<int>(interpolation)));
                }
                key.interpolation = static_cast<Interpolation>(interpolation);
                if (isDiscrete(track.property) && key.interpolation != Interpolation::Step) {
                    return invalid(concat(nodePropertyName(track.property), " only changes in steps"));
                }
                if (auto status = readValue(track.property, spriteCount, key.value); !status) return status;
                track.keyframes.push_back(key);
            }
            clip.tracks.push_back(std::move(track));
        }
        return {};
    }

    Status readPaths(std::vector<AssetPath>& out, std::string_view what)
    {
        std::uint32_t paths = 0;
        if (auto status = count(paths, maxClipKeyframes, 4, what); !status) return status;
        out.reserve(paths);
        for (std::uint32_t i = 0; i < paths; ++i) {
            auto path = readPath(what);
            if (!path) return std::unexpected(path.error());
            if (!out.empty() && !(out.back() < *path)) return invalid(concat("the ", what, " paths are not sorted and unique"));
            out.push_back(std::move(*path));
        }
        return {};
    }

    Status readEvents(KeyframeClip& clip)
    {
        std::uint32_t events = 0;
        if (auto status = count(events, maxClipEvents, 8, "events"); !status) return status;
        clip.events.reserve(events);
        for (std::uint32_t i = 0; i < events; ++i) {
            ClipEvent event;
            if (!in_.u32(event.frame) || !in_.string(event.name, maxClipEventNameBytes)) return truncated("an event");
            if (!json::isValidIdentifier(event.name)) return invalid(concat("invalid event name '", event.name, "'"));
            if (event.frame > clip.length || (clip.loop && event.frame == clip.length)) {
                return invalid(concat("event '", event.name, "' at frame ", event.frame, " is outside the clip"));
            }
            if (!clip.events.empty() && event.frame < clip.events.back().frame) return invalid("events are not in frame order");
            clip.events.push_back(std::move(event));
        }
        return {};
    }

    ByteReader in_;
    std::string_view source_;
};

std::uint16_t loadU16(std::span<const std::byte> data, std::size_t at)
{
    return static_cast<std::uint16_t>(static_cast<unsigned>(data[at]) | (static_cast<unsigned>(data[at + 1]) << 8));
}

std::uint32_t loadU32(std::span<const std::byte> data, std::size_t at)
{
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) value |= static_cast<std::uint32_t>(data[at + i]) << (8 * i);
    return value;
}

} // namespace

std::vector<std::byte> encodeKeyframeClip(const KeyframeClip& clip)
{
    ByteWriter out;
    for (const char c : magic) out.u8(static_cast<std::uint8_t>(c));
    out.u16(compiledClipFormatMajor);
    out.u16(compiledClipFormatMinor);
    out.u32(0); // Flags.
    out.u32(0); // File size, patched below.
    out.u32(0); // CRC-32, patched below.
    for (int i = 0; i < 12; ++i) out.u8(0);

    out.u32(clip.fps);
    out.u32(clip.length);
    out.boolean(clip.loop);
    out.u32(static_cast<std::uint32_t>(clip.sprites.size()));
    for (const SpriteDefinition& sprite : clip.sprites) {
        out.string(sprite.image.view());
        out.i32(sprite.source.x);
        out.i32(sprite.source.y);
        out.i32(sprite.source.width);
        out.i32(sprite.source.height);
        out.f32(sprite.pivot.x);
        out.f32(sprite.pivot.y);
    }
    out.u32(static_cast<std::uint32_t>(clip.tracks.size()));
    for (const Track& track : clip.tracks) {
        out.string(track.node);
        out.u8(static_cast<std::uint8_t>(track.property));
        out.u32(static_cast<std::uint32_t>(track.keyframes.size()));
        for (const Keyframe& key : track.keyframes) {
            out.u32(key.frame);
            out.u8(static_cast<std::uint8_t>(key.interpolation));
            writeValue(out, track.property, key.value);
        }
    }
    for (const auto* paths : {&clip.spriteSheets, &clip.images}) {
        out.u32(static_cast<std::uint32_t>(paths->size()));
        for (const AssetPath& path : *paths) out.string(path.view());
    }
    out.u32(static_cast<std::uint32_t>(clip.events.size()));
    for (const ClipEvent& event : clip.events) {
        out.u32(event.frame);
        out.string(event.name);
    }
    out.patchU32(12, static_cast<std::uint32_t>(out.size()));
    out.patchU32(16, crc32(std::span<const std::byte>(out.data()).subspan(compiledClipHeaderSize)));
    return out.take();
}

Result<KeyframeClip> decodeKeyframeClipBinary(std::span<const std::byte> data, std::string_view sourceName)
{
    const auto fail = [&](ErrorCode code, std::string reason) {
        return std::unexpected(Error{code, concat(sourceName, ": compiled clip: ", reason)});
    };
    if (data.size() < compiledClipHeaderSize) return fail(ErrorCode::InvalidData, concat("truncated header (", data.size(), " bytes)"));
    if (!std::equal(std::begin(magic), std::end(magic), data.begin(),
                    [](char c, std::byte b) { return static_cast<std::byte>(c) == b; })) {
        return fail(ErrorCode::InvalidData, "not a compiled clip (wrong magic)");
    }
    const std::uint16_t major = loadU16(data, 4);
    const std::uint16_t minor = loadU16(data, 6);
    if (major != compiledClipFormatMajor || minor > compiledClipFormatMinor) {
        return fail(ErrorCode::Unsupported,
                    concat("format ", major, ".", minor, " is not supported (this engine reads ", compiledClipFormatMajor,
                           ".0 to ", compiledClipFormatMajor, ".", compiledClipFormatMinor,
                           "); rebuild the game's compiled assets with schuimmc --game ... --compiled-assets"));
    }
    if (loadU32(data, 8) != 0) return fail(ErrorCode::InvalidData, "unknown flags");
    if (loadU32(data, 12) != data.size()) {
        return fail(ErrorCode::InvalidData, concat("declared size ", loadU32(data, 12), " does not match the file size ", data.size()));
    }
    if (data.size() > maxCompiledClipBytes) return fail(ErrorCode::InvalidData, "file too large");
    for (std::size_t i = 20; i < compiledClipHeaderSize; ++i) {
        if (data[i] != std::byte{0}) return fail(ErrorCode::InvalidData, "reserved header bytes are not zero");
    }
    const auto body = data.subspan(compiledClipHeaderSize);
    if (crc32(body) != loadU32(data, 16)) return fail(ErrorCode::InvalidData, "checksum mismatch (the file is damaged)");
    return Reader(body, sourceName).read();
}

Result<AssetPath> compiledClipPath(const AssetPath& clip)
{
    constexpr std::string_view suffix = ".clip.json";
    const std::string_view text = clip.view();
    if (text.size() <= suffix.size() || text.substr(text.size() - suffix.size()) != suffix) {
        return makeError(ErrorCode::InvalidArgument, concat("'", text, "' is not a keyframe clip (*.clip.json)"));
    }
    return AssetPath::parse(concat(text.substr(0, text.size() - suffix.size()), ".clipb"));
}

} // namespace schuimm::animation

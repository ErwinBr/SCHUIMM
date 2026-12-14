#include "Animation/AnimationRecords.h"

#include "Core/Common/StringBuilder.h"
#include "Core/Image/Image.h"
#include "Resource/CompiledResource.h"
#include "Resource/RecordIO.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <cstdint>
#include <set>
#include <string>
#include <utility>

namespace schuimm {

// Types that name an image: a placeholder path until the record's path is read.
template <>
struct RecordBlank<animation::SpriteDefinition> {
    static animation::SpriteDefinition make() { return {RecordBlank<AssetPath>::make(), {}, {}}; }
};
template <>
struct RecordBlank<animation::SpriteSheetPage> {
    static animation::SpriteSheetPage make() { return {{}, RecordBlank<AssetPath>::make(), {}}; }
};
template <>
struct RecordBlank<animation::NamedSprite> {
    static animation::NamedSprite make() { return {{}, 0, RecordBlank<animation::SpriteDefinition>::make()}; }
};
template <>
struct RecordBlank<animation::AnimationFrame> {
    static animation::AnimationFrame make() { return {RecordBlank<animation::SpriteDefinition>::make(), 1}; }
};

} // namespace schuimm

namespace schuimm::animation {

namespace {

constexpr CompiledFormat sheetFormat{{'S', 'C', 'S', 'S'}, compiledSpriteSheetFormatMajor, compiledSpriteSheetFormatMinor,
                                     maxCompiledAnimationBytes, "compiled spritesheet"};
constexpr CompiledFormat rigFormat{{'S', 'C', 'R', 'G'}, compiledRigFormatMajor, compiledRigFormatMinor,
                                   maxCompiledAnimationBytes, "compiled rig"};
constexpr CompiledFormat animationFormat{{'S', 'C', 'A', 'N'}, compiledAnimationFormatMajor, compiledAnimationFormatMinor,
                                         maxCompiledAnimationBytes, "compiled animation resource"};

// Collection limits beyond those of the JSON formats (which have none for these): far above any
// authored resource, low enough to bound a damaged file's allocations.
constexpr std::size_t maxAnimationClips = 65536;
constexpr std::size_t maxReferencedPaths = 65536;
constexpr int maxSide = Image::maxDimension;

// --- Fields ---------------------------------------------------------------------------------------
//
// Each function describes one type's fields once, for RecordWriter (a const value) and
// RecordReader (a fresh value); rules across fields are in the checks below.

// A resolved sprite: its image, its source rectangle (inside an image, so within the largest
// image) and its pivot.
template <class Io, class S>
Status spriteFields(Io& io, S& sprite)
{
    SCHUIMM_RECORD_TRY(io.path("image", sprite.image));
    SCHUIMM_RECORD_TRY(io.group("source", [&](Io& r) -> Status {
        SCHUIMM_RECORD_TRY(r.integer("x", sprite.source.x, 0, maxSide));
        SCHUIMM_RECORD_TRY(r.integer("y", sprite.source.y, 0, maxSide));
        SCHUIMM_RECORD_TRY(r.integer("width", sprite.source.width, 1, maxSide));
        return r.integer("height", sprite.source.height, 1, maxSide);
    }));
    return io.point("pivot", sprite.pivot);
}

template <class Io, class E>
Status eventFields(Io& io, E& event)
{
    SCHUIMM_RECORD_TRY(io.integer("frame", event.frame, 0u, maxClipLength));
    SCHUIMM_RECORD_TRY(io.identifier("event", event.name));
    if constexpr (Io::reading) {
        if (event.name.size() > maxClipEventNameBytes) {
            return io.fail("event", concat("an event name has at most ", maxClipEventNameBytes, " bytes"));
        }
    }
    return {};
}

// Sorted asset paths without repeats (spritesheets, images).
template <class Io, class V>
Status pathsFields(Io& io, std::string_view name, V& paths)
{
    return io.list(name, paths, maxReferencedPaths);
}

// Spritesheets: the pages with their image sizes, and every sprite (grids already expanded).
template <class Io, class P>
Status pageFields(Io& io, P& page)
{
    SCHUIMM_RECORD_TRY(io.identifier("name", page.name));
    SCHUIMM_RECORD_TRY(io.path("image", page.image));
    return io.group("size", [&](Io& r) -> Status {
        SCHUIMM_RECORD_TRY(r.integer("width", page.size.width, 1, maxSide));
        return r.integer("height", page.size.height, 1, maxSide);
    });
}

template <class Io, class N>
Status namedSpriteFields(Io& io, N& named)
{
    SCHUIMM_RECORD_TRY(io.identifier("name", named.name));
    auto page = static_cast<std::uint32_t>(named.page);
    SCHUIMM_RECORD_TRY(io.integer("page", page, 0u, static_cast<std::uint32_t>(maxSpriteSheetPages - 1)));
    if constexpr (Io::reading) named.page = page;
    return spriteFields(io, named.sprite);
}

template <class Io, class T>
Status sheetFields(Io& io, T& sheet)
{
    SCHUIMM_RECORD_TRY(io.list("pages", sheet.pages, maxSpriteSheetPages,
                               [](Io& r, auto& page) -> Status { return pageFields(r, page); }));
    return io.list("sprites", sheet.sprites, maxSpritesPerSheet,
                   [](Io& r, auto& named) -> Status { return namedSpriteFields(r, named); });
}

// Rigs: each node's name, parent (by index), rest sprite and rest pose.
template <class Io, class V>
Status restFields(Io& io, V& rest)
{
    SCHUIMM_RECORD_TRY(io.point("position", rest.position));
    SCHUIMM_RECORD_TRY(io.number("rotation", rest.rotation, -maxNodeRotation, maxNodeRotation));
    SCHUIMM_RECORD_TRY(io.point("scale", rest.scale));
    if constexpr (Io::reading) {
        if (std::fabs(static_cast<double>(rest.scale.x)) > maxNodeScale || std::fabs(static_cast<double>(rest.scale.y)) > maxNodeScale) {
            return io.fail("scale", concat("a scale factor is outside -", maxNodeScale, " to ", maxNodeScale));
        }
    }
    SCHUIMM_RECORD_TRY(io.number("opacity", rest.opacity, 0.0, 1.0));
    SCHUIMM_RECORD_TRY(io.group("tint", [&](Io& r) -> Status {
        SCHUIMM_RECORD_TRY(r.number("r", rest.tint[0], 0.0, 1.0));
        SCHUIMM_RECORD_TRY(r.number("g", rest.tint[1], 0.0, 1.0));
        return r.number("b", rest.tint[2], 0.0, 1.0);
    }));
    SCHUIMM_RECORD_TRY(io.boolean("visible", rest.visible));
    SCHUIMM_RECORD_TRY(io.boolean("flip_x", rest.flipX));
    SCHUIMM_RECORD_TRY(io.boolean("flip_y", rest.flipY));
    return io.integer("draw_order", rest.drawOrder, -maxDrawOrder, maxDrawOrder);
}

template <class Io, class N>
Status nodeFields(Io& io, N& node)
{
    SCHUIMM_RECORD_TRY(io.identifier("name", node.name));
    std::optional<std::uint32_t> parent;
    if (node.parent) parent = static_cast<std::uint32_t>(*node.parent);
    SCHUIMM_RECORD_TRY(io.optional("parent", parent, [](Io& r, auto& index) -> Status {
        return r.integer({}, index, 0u, static_cast<std::uint32_t>(maxRigNodes - 1));
    }));
    if constexpr (Io::reading) {
        node.parent.reset();
        if (parent) node.parent = *parent;
    }
    SCHUIMM_RECORD_TRY(io.optional("sprite", node.restSprite, [](Io& r, auto& sprite) -> Status { return spriteFields(r, sprite); }));
    return io.group("rest", [&](Io& r) -> Status { return restFields(r, node.rest); });
}

template <class Io, class R>
Status rigFields(Io& io, R& rig)
{
    SCHUIMM_RECORD_TRY(io.list("nodes", rig.nodes, maxRigNodes, [](Io& r, auto& node) -> Status { return nodeFields(r, node); }));
    SCHUIMM_RECORD_TRY(pathsFields(io, "spritesheets", rig.spriteSheets));
    return pathsFields(io, "images", rig.images);
}

// Animation resources: each clip's timing, frames and events.
template <class Io, class F>
Status frameFields(Io& io, F& frame)
{
    SCHUIMM_RECORD_TRY(spriteFields(io, frame.sprite));
    return io.integer("hold", frame.hold, 1u, maxClipLength);
}

template <class Io, class C>
Status clipFields(Io& io, C& clip)
{
    SCHUIMM_RECORD_TRY(io.identifier("name", clip.name));
    SCHUIMM_RECORD_TRY(io.integer("fps", clip.fps, static_cast<std::uint32_t>(minClipFps), static_cast<std::uint32_t>(maxClipFps)));
    SCHUIMM_RECORD_TRY(io.boolean("loop", clip.loop));
    SCHUIMM_RECORD_TRY(io.list("frames", clip.frames, maxFramesPerClip,
                               [](Io& r, auto& frame) -> Status { return frameFields(r, frame); }));
    return io.list("events", clip.events, maxClipEvents, [](Io& r, auto& event) -> Status { return eventFields(r, event); });
}

template <class Io, class A>
Status animationFields(Io& io, A& resource)
{
    SCHUIMM_RECORD_TRY(io.list("clips", resource.clips, maxAnimationClips,
                               [](Io& r, auto& clip) -> Status { return clipFields(r, clip); }));
    SCHUIMM_RECORD_TRY(pathsFields(io, "spritesheets", resource.spriteSheets));
    return pathsFields(io, "images", resource.images);
}

// --- Checks across fields, after reading ------------------------------------------------------------

bool inside(const RectI& r, Extent2D page) noexcept
{
    return static_cast<std::int64_t>(r.x) + r.width <= page.width && static_cast<std::int64_t>(r.y) + r.height <= page.height;
}

// Strictly increasing by `key`: sorted, without repeats.
template <class V, class Key>
std::optional<std::size_t> unsortedAt(const V& values, Key key)
{
    for (std::size_t i = 1; i < values.size(); ++i) {
        if (!(key(values[i - 1]) < key(values[i]))) return i;
    }
    return std::nullopt;
}

Status checkPaths(const RecordReader& reader, std::string_view name, const std::vector<AssetPath>& paths)
{
    if (const auto at = unsortedAt(paths, [](const AssetPath& p) -> const AssetPath& { return p; })) {
        return reader.fail(concat(name, "[", *at, "]"), "the paths are not sorted and unique");
    }
    return {};
}

Status checkSheet(const RecordReader& reader, const SpriteSheet& sheet)
{
    if (sheet.pages.empty()) return reader.fail("pages", "a spritesheet needs at least one page");
    if (sheet.sprites.empty()) return reader.fail("sprites", "a spritesheet needs at least one sprite");
    if (const auto at = unsortedAt(sheet.pages, [](const SpriteSheetPage& p) -> const std::string& { return p.name; })) {
        return reader.fail(concat("pages[", *at, "].name"), "the pages are not sorted by unique names");
    }
    if (const auto at = unsortedAt(sheet.sprites, [](const NamedSprite& s) -> const std::string& { return s.name; })) {
        return reader.fail(concat("sprites[", *at, "].name"), "the sprites are not sorted by unique names");
    }
    for (std::size_t i = 0; i < sheet.sprites.size(); ++i) {
        const NamedSprite& named = sheet.sprites[i];
        if (named.page >= sheet.pages.size()) {
            return reader.fail(concat("sprites[", i, "].page"), concat("page ", named.page, " does not exist"));
        }
        const SpriteSheetPage& page = sheet.pages[named.page];
        if (named.sprite.image != page.image) {
            return reader.fail(concat("sprites[", i, "].image"), concat("'", named.sprite.image.view(),
                                                                        "' is not the image of page '", page.name, "'"));
        }
        if (!inside(named.sprite.source, page.size)) {
            return reader.fail(concat("sprites[", i, "].source"), concat("the rectangle is not inside page '", page.name, "'"));
        }
    }
    return {};
}

// Checks the parents and rebuilds what the loader derives from them: depths and the evaluation
// order (parents first; declaration order among equal depths).
Status completeRig(const RecordReader& reader, Rig& rig)
{
    if (rig.nodes.empty()) return reader.fail("nodes", "a rig needs at least one node");
    std::set<std::string_view> names;
    for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
        if (!names.insert(rig.nodes[i].name).second) {
            return reader.fail(concat("nodes[", i, "].name"), concat("duplicate node name '", rig.nodes[i].name, "'"));
        }
        if (rig.nodes[i].parent && *rig.nodes[i].parent >= rig.nodes.size()) {
            return reader.fail(concat("nodes[", i, "].parent"), concat("node ", *rig.nodes[i].parent, " does not exist"));
        }
    }
    for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
        std::size_t depth = 1;
        for (auto parent = rig.nodes[i].parent; parent; parent = rig.nodes[*parent].parent) {
            if (++depth > maxRigDepth) {
                return reader.fail(concat("nodes[", i, "].parent"),
                                   concat("the parents form a cycle or a chain deeper than ", maxRigDepth, " levels"));
            }
        }
        rig.nodes[i].depth = depth;
    }
    rig.evaluationOrder.resize(rig.nodes.size());
    for (std::size_t i = 0; i < rig.nodes.size(); ++i) rig.evaluationOrder[i] = i;
    std::stable_sort(rig.evaluationOrder.begin(), rig.evaluationOrder.end(),
                     [&rig](std::size_t a, std::size_t b) { return rig.nodes[a].depth < rig.nodes[b].depth; });
    SCHUIMM_RECORD_TRY(checkPaths(reader, "spritesheets", rig.spriteSheets));
    return checkPaths(reader, "images", rig.images);
}

// Checks the clips and rebuilds each one's length and frame starts from the holds.
Status completeAnimation(const RecordReader& reader, AnimationResource& resource)
{
    if (resource.clips.empty()) return reader.fail("clips", "an animation resource needs at least one clip");
    if (const auto at = unsortedAt(resource.clips, [](const AnimationClip& c) -> const std::string& { return c.name; })) {
        return reader.fail(concat("clips[", *at, "].name"), "the clips are not sorted by unique names");
    }
    for (std::size_t c = 0; c < resource.clips.size(); ++c) {
        AnimationClip& clip = resource.clips[c];
        if (clip.frames.empty()) return reader.fail(concat("clips[", c, "].frames"), "a clip needs at least one frame");
        clip.length = 0;
        clip.frameStarts.clear();
        clip.frameStarts.reserve(clip.frames.size());
        for (const AnimationFrame& frame : clip.frames) {
            if (static_cast<std::uint64_t>(clip.length) + frame.hold > maxClipLength) {
                return reader.fail(concat("clips[", c, "].frames"),
                                   concat("the clip is longer than ", maxClipLength, " timeline frames"));
            }
            clip.frameStarts.push_back(clip.length);
            clip.length += frame.hold;
        }
        for (std::size_t e = 0; e < clip.events.size(); ++e) {
            const ClipEvent& event = clip.events[e];
            if (event.frame > clip.length || (clip.loop && event.frame == clip.length)) {
                return reader.fail(concat("clips[", c, "].events[", e, "].frame"),
                                   concat("frame ", event.frame, " is outside the clip"));
            }
            if (e > 0 && event.frame < clip.events[e - 1].frame) {
                return reader.fail(concat("clips[", c, "].events[", e, "].frame"), "the events are not in frame order");
            }
        }
    }
    SCHUIMM_RECORD_TRY(checkPaths(reader, "spritesheets", resource.spriteSheets));
    return checkPaths(reader, "images", resource.images);
}

template <class T, class Fields>
std::vector<std::byte> encode(const CompiledFormat& format, const T& value, Fields fields)
{
    ByteWriter out;
    beginCompiledResource(out, format);
    RecordWriter writer(out);
    [[maybe_unused]] const Status status = fields(writer, value);
    return finishCompiledResource(std::move(out));
}

template <class T, class Fields, class Complete>
Result<T> decode(const CompiledFormat& format, std::span<const std::byte> data, std::string_view sourceName, Fields fields,
                 Complete complete)
{
    auto body = openCompiledResource(data, format, sourceName);
    if (!body) return std::unexpected(body.error());
    RecordReader reader(*body, compiledResourceHeaderSize, sourceName, format.what);
    T value{};
    SCHUIMM_RECORD_TRY(fields(reader, value));
    SCHUIMM_RECORD_TRY(reader.finish());
    SCHUIMM_RECORD_TRY(complete(reader, value));
    return value;
}

} // namespace

std::vector<std::byte> encodeSpriteSheetRecord(const SpriteSheet& sheet)
{
    return encode(sheetFormat, sheet, [](RecordWriter& io, const SpriteSheet& s) { return sheetFields(io, s); });
}

std::vector<std::byte> encodeRigRecord(const Rig& rig)
{
    return encode(rigFormat, rig, [](RecordWriter& io, const Rig& r) { return rigFields(io, r); });
}

std::vector<std::byte> encodeAnimationRecord(const AnimationResource& resource)
{
    return encode(animationFormat, resource, [](RecordWriter& io, const AnimationResource& a) { return animationFields(io, a); });
}

Result<SpriteSheet> decodeSpriteSheetRecord(std::span<const std::byte> data, std::string_view sourceName)
{
    return decode<SpriteSheet>(
        sheetFormat, data, sourceName, [](RecordReader& io, SpriteSheet& s) { return sheetFields(io, s); }, checkSheet);
}

Result<Rig> decodeRigRecord(std::span<const std::byte> data, std::string_view sourceName)
{
    return decode<Rig>(rigFormat, data, sourceName, [](RecordReader& io, Rig& r) { return rigFields(io, r); }, completeRig);
}

Result<AnimationResource> decodeAnimationRecord(std::span<const std::byte> data, std::string_view sourceName)
{
    return decode<AnimationResource>(
        animationFormat, data, sourceName, [](RecordReader& io, AnimationResource& a) { return animationFields(io, a); },
        completeAnimation);
}

Result<AssetPath> compiledSpriteSheetPath(const AssetPath& sheet)
{
    if (sheet.view().ends_with(".sprites.json")) return compiledResourcePath(sheet, ".sprites.json", ".spritesb", "a spritesheet");
    return compiledResourcePath(sheet, ".json", ".spritesb", "a spritesheet");
}

Result<AssetPath> compiledRigPath(const AssetPath& rig)
{
    return compiledResourcePath(rig, ".rig.json", ".rigb", "a rig");
}

Result<AssetPath> compiledAnimationPath(const AssetPath& resource)
{
    if (resource.view().ends_with(".anim.json")) {
        return compiledResourcePath(resource, ".anim.json", ".animb", "an animation resource");
    }
    return compiledResourcePath(resource, ".json", ".animb", "an animation resource");
}

} // namespace schuimm::animation

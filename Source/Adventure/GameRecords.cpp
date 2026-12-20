#include "Adventure/GameRecords.h"

#include "Resource/ResourceName.h"
#include "Core/Common/Identifier.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Image/Image.h"
#include "Resource/CompiledResource.h"
#include "Resource/RecordIO.h"
#include "Room/EntityAppearance.h"
#include "Room/SceneFields.h"
#include "Room/TextAppearance.h"

#include <cmath>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace schuimm {

// Fonts and recordings name their file: a placeholder until the record's path is read.
template <>
struct RecordBlank<adventure::FontDefinition> {
    static adventure::FontDefinition make() { return {{}, RecordBlank<AssetPath>::make(), 0}; }
};
template <>
struct RecordBlank<adventure::AudioDefinition> {
    static adventure::AudioDefinition make() { return {{}, RecordBlank<AssetPath>::make()}; }
};

// The export settings name their icon: a placeholder until the record's path is read.
template <>
struct RecordBlank<adventure::ExportSettings> {
    static adventure::ExportSettings make() { return {{}, {}, RecordBlank<AssetPath>::make(), {}}; }
};

} // namespace schuimm

namespace schuimm::adventure {

namespace {

constexpr CompiledFormat gameFormat{{'S', 'C', 'G', 'M'}, compiledGameFormatMajor, compiledGameFormatMinor,
                                    maxCompiledGameBytes, "compiled game"};
constexpr CompiledFormat itemFormat{{'S', 'C', 'I', 'T'}, compiledItemFormatMajor, compiledItemFormatMinor,
                                    maxCompiledGameBytes, "compiled item"};

constexpr std::size_t transitionEffectCount = 2;
constexpr double maxSpeechMargin = 10000.0;

template <class Io, class C>
Status cursorFields(Io& io, C& cursor)
{
    SCHUIMM_RECORD_TRY(io.identifier("id", cursor.id));
    SCHUIMM_RECORD_TRY(io.optional("image", cursor.image));
    SCHUIMM_RECORD_TRY(io.point("hotspot", cursor.hotspot));
    SCHUIMM_RECORD_TRY(io.optional("animation", cursor.animation));
    return io.text("clip", cursor.clip);
}

template <class Io, class S>
Status speechSettingsFields(Io& io, S& speech)
{
    SCHUIMM_RECORD_TRY(io.optional("font", speech.font, [](auto& io2, auto& font) -> Status { return io2.identifier({}, font); }));
    SCHUIMM_RECORD_TRY(io.integer("color", speech.color));
    SCHUIMM_RECORD_TRY(io.integer("outline_color", speech.outlineColor));
    SCHUIMM_RECORD_TRY(io.integer("outline_width", speech.outlineWidth, 0, room::maxTextOutlineWidth));
    SCHUIMM_RECORD_TRY(io.number("max_width", speech.maxWidth, 1.0, static_cast<double>(room::maxTextWidth)));
    SCHUIMM_RECORD_TRY(io.number("margin", speech.margin, 0.0, maxSpeechMargin));
    SCHUIMM_RECORD_TRY(io.number("speed", speech.speed, static_cast<double>(minSpeechSpeed), static_cast<double>(maxSpeechSpeed)));
    return io.boolean("auto_advance", speech.autoAdvance);
}

template <class Io, class G>
Status gameFields(Io& io, G& game)
{
    SCHUIMM_RECORD_TRY(io.identifier("id", game.id));
    SCHUIMM_RECORD_TRY(io.path("program", game.program));
    SCHUIMM_RECORD_TRY(io.list("global_scripts", game.globalScripts, maxGameEntries));
    SCHUIMM_RECORD_TRY(io.list("rooms", game.rooms, maxGameEntries));
    SCHUIMM_RECORD_TRY(io.list("cursors", game.cursors, maxGameEntries, [](auto& io2, auto& c) -> Status { return cursorFields(io2, c); }));
    std::optional<std::uint32_t> defaultCursor;
    if constexpr (!Io::reading) {
        if (game.defaultCursor) defaultCursor = static_cast<std::uint32_t>(*game.defaultCursor);
    }
    SCHUIMM_RECORD_TRY(io.optional("default_cursor", defaultCursor, [](auto& io2, auto& index) -> Status { return io2.integer({}, index); }));
    if constexpr (Io::reading) {
        if (defaultCursor) game.defaultCursor = std::size_t{*defaultCursor};
    }
    SCHUIMM_RECORD_TRY(io.boolean("pixel_perfect", game.pixelPerfect));
    SCHUIMM_RECORD_TRY(io.list("items", game.items, maxGameEntries));
    SCHUIMM_RECORD_TRY(io.list("interfaces", game.interfaces, maxGameEntries));
    SCHUIMM_RECORD_TRY(io.list("fonts", game.fonts, maxGameEntries, [](auto& io2, auto& font) -> Status {
        SCHUIMM_RECORD_TRY(io2.identifier("id", font.id));
        SCHUIMM_RECORD_TRY(io2.path("file", font.file));
        return io2.integer("size", font.size, 1, maxFontSize);
    }));
    SCHUIMM_RECORD_TRY(io.group("speech", [&](auto& io2) -> Status { return speechSettingsFields(io2, game.speech); }));
    SCHUIMM_RECORD_TRY(io.group("transition", [&](auto& io2) -> Status {
        SCHUIMM_RECORD_TRY(io2.enumeration("effect", game.transition.effect, transitionEffectCount));
        SCHUIMM_RECORD_TRY(io2.number("duration", game.transition.duration, 0.0, maxFadeSeconds));
        return io2.integer("color", game.transition.color);
    }));
    SCHUIMM_RECORD_TRY(io.list("audio", game.audio, maxGameEntries, [](auto& io2, auto& audio) -> Status {
        SCHUIMM_RECORD_TRY(io2.identifier("id", audio.id));
        return io2.path("file", audio.file);
    }));
    SCHUIMM_RECORD_TRY(io.group("thumbnail", [&](auto& io2) -> Status {
        SCHUIMM_RECORD_TRY(io2.integer("width", game.thumbnail.width, 1, maxThumbnailSize));
        return io2.integer("height", game.thumbnail.height, 1, maxThumbnailSize);
    }));
    SCHUIMM_RECORD_TRY(io.group("resolution", [&](auto& io2) -> Status {
        SCHUIMM_RECORD_TRY(io2.integer("width", game.resolution.width, minGameResolution, maxGameResolution));
        return io2.integer("height", game.resolution.height, minGameResolution, maxGameResolution);
    }));
    return io.optional("export", game.exportSettings, [](auto& io2, auto& settings) -> Status {
        SCHUIMM_RECORD_TRY(io2.text("name", settings.name));
        SCHUIMM_RECORD_TRY(io2.text("identifier", settings.identifier));
        SCHUIMM_RECORD_TRY(io2.path("icon", settings.icon));
        return io2.text("file", settings.file);
    });
}

template <class Io, class I>
Status itemFields(Io& io, I& item)
{
    SCHUIMM_RECORD_TRY(io.identifier("id", item.id));
    SCHUIMM_RECORD_TRY(io.text("name", item.name));
    SCHUIMM_RECORD_TRY(io.optional("sprite", item.sprite));
    SCHUIMM_RECORD_TRY(io.optional("hotspot", item.hotspot));
    SCHUIMM_RECORD_TRY(io.optional("animation", item.animation,
                                   [](auto& io2, auto& config) -> Status { return room::codec::animationFields(io2, config); }));
    SCHUIMM_RECORD_TRY(io.optional("script", item.script));
    SCHUIMM_RECORD_TRY(io.group("speech", [&](auto& io2) -> Status { return room::codec::speechFields(io2, item.speech); }));
    SCHUIMM_RECORD_TRY(io.boolean("pauseable", item.pauseable));
    return io.point("scale", item.scale);
}

// Each path ends in `extension` (and is longer than it) and is listed once.
Status checkPaths(const RecordReader& reader, std::span<const AssetPath> paths, std::string_view field,
                  std::string_view extension, std::string_view what)
{
    std::set<AssetPath> seen;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const std::string at = concat(field, "[", i, "]");
        const auto name = paths[i].fileName();
        if (name.size() <= extension.size() || !name.ends_with(extension)) {
            return reader.fail(at, concat("must name ", what, " (", extension, ")"));
        }
        if (!seen.insert(paths[i]).second) return reader.fail(at, concat("'", paths[i].view(), "' is listed twice"));
    }
    return {};
}

template <class T>
Status checkUniqueIds(const RecordReader& reader, std::span<const T> entries, std::string_view field)
{
    std::set<std::string, std::less<>> ids;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (!ids.insert(entries[i].id).second) {
            return reader.fail(concat(field, "[", i, "].id"), concat("duplicate id '", entries[i].id, "'"));
        }
    }
    return {};
}

Status checkGame(const RecordReader& reader, const GameResource& game)
{
    if (game.program.extension() != ".schb") return reader.fail("program", "must name a compiled program (.schb)");
    SCHUIMM_RECORD_TRY(checkPaths(reader, game.globalScripts, "global_scripts", ".sch", "a script source"));
    if (game.rooms.empty()) return reader.fail("rooms", "a game has at least one room");
    SCHUIMM_RECORD_TRY(checkPaths(reader, game.rooms, "rooms", ".room.json", "a room resource"));
    SCHUIMM_RECORD_TRY(checkPaths(reader, game.items, "items", ".item.json", "an item resource"));
    SCHUIMM_RECORD_TRY(checkPaths(reader, game.interfaces, "interfaces", ".interface.json", "an interface resource"));
    SCHUIMM_RECORD_TRY(checkUniqueIds<CursorDefinition>(reader, game.cursors, "cursors"));
    for (std::size_t i = 0; i < game.cursors.size(); ++i) {
        const CursorDefinition& cursor = game.cursors[i];
        const std::string at = concat("cursors[", i, "]");
        if (cursor.isAnimated()) {
            if (cursor.image) return reader.fail(concat(at, ".image"), "a cursor has either an image or an animation, not both");
            if (!hasResourceSuffix(cursor.animation->view(), ".anim.json"))
                return reader.fail(concat(at, ".animation"), "expected a file ending in .anim.json");
            if (cursor.hotspot != Vec2{}) {
                return reader.fail(concat(at, ".hotspot"), "an animated cursor takes its hotspot from the pivot of each frame");
            }
            if (!isValidIdentifier(cursor.clip)) return reader.fail(concat(at, ".clip"), "expected a clip name");
            continue;
        }
        if (!cursor.image) return reader.fail(concat(at, ".image"), "a cursor needs an image or an animation");
        if (!cursor.clip.empty()) return reader.fail(concat(at, ".clip"), "a clip needs an \"animation\"");
        for (const float c : {cursor.hotspot.x, cursor.hotspot.y}) {
            if (c < 0.0f || c > static_cast<float>(Image::maxDimension - 1) || std::floor(c) != c) {
                return reader.fail(concat(at, ".hotspot"), "expected two pixel coordinates inside an image");
            }
        }
    }
    if (game.defaultCursor && *game.defaultCursor >= game.cursors.size()) {
        return reader.fail("default_cursor", concat("no cursor ", *game.defaultCursor, " (the game has ", game.cursors.size(), ")"));
    }
    SCHUIMM_RECORD_TRY(checkUniqueIds<FontDefinition>(reader, game.fonts, "fonts"));
    if (game.speech.font && game.findFont(*game.speech.font) == nullptr) {
        return reader.fail("speech.font", concat("unknown font '", *game.speech.font, "'"));
    }
    if (!isOpaqueColor(game.transition.color)) return reader.fail("transition.color", "a transition colour must be opaque");
    if (game.exportSettings) {
        const ExportSettings& settings = *game.exportSettings;
        if (auto reason = checkExportName(settings.name)) return reader.fail("export.name", *reason);
        if (auto reason = checkExportIdentifier(settings.identifier)) return reader.fail("export.identifier", *reason);
        if (auto reason = checkExportIcon(settings.icon)) return reader.fail("export.icon", *reason);
        if (auto reason = checkExportFile(settings.file)) return reader.fail("export.file", *reason);
    }
    SCHUIMM_RECORD_TRY(checkUniqueIds<AudioDefinition>(reader, game.audio, "audio"));
    for (std::size_t i = 0; i < game.audio.size(); ++i) {
        const auto extension = game.audio[i].file.extension();
        if (extension != ".wav" && extension != ".ogg") {
            return reader.fail(concat("audio[", i, "].file"), "expected a WAV (.wav) or Ogg Vorbis (.ogg) file");
        }
    }
    return {};
}

Status checkItem(const RecordReader& reader, const ItemDefinition& item)
{
    if (item.sprite.has_value() == item.animation.has_value()) {
        return reader.fail("sprite", "an item has either a static sprite or animations");
    }
    if (item.animation) {
        if (item.hotspot) return reader.fail("hotspot", "an animated item takes its hotspot from the pivot of each animation frame");
        SCHUIMM_RECORD_TRY(room::checkObjectAnimationRecord(reader, *item.animation, ""));
    }
    if (item.script && item.script->extension() != ".sch") return reader.fail("script", "must name a script source (.sch)");
    if (item.speech.animation || item.speech.channel) {
        return reader.fail("speech", "only actors have a speech animation and channel");
    }
    if (auto status = room::checkScale(item.scale); !status) return reader.fail("scale", status.error().message);
    return {};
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

} // namespace

std::vector<std::byte> encodeGameRecord(const GameResource& game)
{
    return encode(gameFormat, game, [](RecordWriter& io, const GameResource& g) { return gameFields(io, g); });
}

std::vector<std::byte> encodeItemRecord(const ItemDefinition& item)
{
    return encode(itemFormat, item, [](RecordWriter& io, const ItemDefinition& i) { return itemFields(io, i); });
}

Result<GameResource> decodeGameRecord(std::span<const std::byte> data, std::string_view sourceName)
{
    auto body = openCompiledResource(data, gameFormat, sourceName);
    if (!body) return std::unexpected(body.error());
    RecordReader reader(*body, compiledResourceHeaderSize, sourceName, gameFormat.what);
    GameResource game{{}, RecordBlank<AssetPath>::make(), {}, {}, {}, {}};
    SCHUIMM_RECORD_TRY(gameFields(reader, game));
    SCHUIMM_RECORD_TRY(reader.finish());
    SCHUIMM_RECORD_TRY(checkGame(reader, game));
    return game;
}

Result<ItemDefinition> decodeItemRecord(std::span<const std::byte> data, std::string_view sourceName)
{
    auto body = openCompiledResource(data, itemFormat, sourceName);
    if (!body) return std::unexpected(body.error());
    RecordReader reader(*body, compiledResourceHeaderSize, sourceName, itemFormat.what);
    ItemDefinition item;
    SCHUIMM_RECORD_TRY(itemFields(reader, item));
    SCHUIMM_RECORD_TRY(reader.finish());
    SCHUIMM_RECORD_TRY(checkItem(reader, item));
    return item;
}

Result<AssetPath> compiledGamePath(const AssetPath& game)
{
    return compiledResourcePath(game, ".game.json", ".gameb", "a game resource");
}

Result<AssetPath> compiledItemPath(const AssetPath& item)
{
    return compiledResourcePath(item, ".item.json", ".itemb", "an item resource");
}

} // namespace schuimm::adventure

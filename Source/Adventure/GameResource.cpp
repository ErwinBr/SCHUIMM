#include "Adventure/GameResource.h"

#include "Resource/ResourceName.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Text/Utf8.h"
#include "Resource/Font/FontFace.h"
#include "Room/ActorLibrary.h"
#include "Room/SpeechStyleLoader.h"
#include "Room/TextAppearance.h"
#include "Resource/Image/ImageLoader.h"
#include "Resource/Json/JsonDecoder.h"
#include "Resource/ResourceCache.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>

namespace schuimm::adventure {

namespace {

using json::Json;
using json::element;


class Decoder : public json::Decoder {
public:
    using json::Decoder::Decoder;

    Result<GameResource> decodeRoot(const Json& root) const
    {
        int version = 0;
        SCHUIMM_JSON_TRY(readVersion(root, "game resource", gameResourceVersion, gameResourceVersion, version));
        SCHUIMM_JSON_TRY(onlyKnown(root, "", {"version", "id", "program", "global_scripts", "rooms", "cursors",
                                               "default_cursor", "pixel_perfect", "items", "interfaces", "fonts",
                                               "speech", "audio", "transition", "thumbnail", "export",
                                               "resolution"}));
        std::string id;
        std::optional<AssetPath> program;
        std::vector<AssetPath> globalScripts;
        std::vector<AssetPath> rooms;
        const Json* value = nullptr;
        SCHUIMM_JSON_TRY(required(root, "", "id", value));
        SCHUIMM_JSON_TRY(readIdentifier(*value, "id", id));
        SCHUIMM_JSON_TRY(required(root, "", "program", value));
        SCHUIMM_JSON_TRY(readAssetPath(*value, "program", program));
        if (!program) return fail("program", "a game needs its compiled program");
        if (program->extension() != ".schb") {
            return fail("program", concat("must name a compiled program (.schb), found '", program->view(), "'"));
        }
        if (const Json* scripts = optional(root, "global_scripts")) {
            SCHUIMM_JSON_TRY(readPaths(*scripts, "global_scripts", ".sch", "a script source", globalScripts));
        }
        SCHUIMM_JSON_TRY(required(root, "", "rooms", value));
        SCHUIMM_JSON_TRY(readPaths(*value, "rooms", ".room.json", "a room resource", rooms));
        if (rooms.empty()) return fail("rooms", "a game has at least one room");
        GameResource game{std::move(id), std::move(*program), std::move(globalScripts), std::move(rooms), {}, {}};
        if (const Json* items = optional(root, "items")) {
            SCHUIMM_JSON_TRY(readPaths(*items, "items", ".item.json", "an item resource", game.items));
        }
        if (const Json* interfaces = optional(root, "interfaces")) {
            SCHUIMM_JSON_TRY(readPaths(*interfaces, "interfaces", ".interface.json", "an interface resource",
                                      game.interfaces));
        }
        if (const Json* cursors = optional(root, "cursors")) {
            SCHUIMM_JSON_TRY(readCursors(*cursors, game.cursors));
        }
        if (const Json* fonts = optional(root, "fonts")) {
            SCHUIMM_JSON_TRY(readFonts(*fonts, game.fonts));
        }
        if (const Json* speech = optional(root, "speech")) {
            SCHUIMM_JSON_TRY(readSpeech(*speech, game));
        }
        if (const Json* transition = optional(root, "transition")) {
            SCHUIMM_JSON_TRY(readTransition(*transition, game));
        }
        if (const Json* thumbnail = optional(root, "thumbnail")) {
            SCHUIMM_JSON_TRY(readThumbnail(*thumbnail, game.thumbnail));
        }
        if (const Json* audio = optional(root, "audio")) {
            SCHUIMM_JSON_TRY(readAudio(*audio, game.audio));
        }
        if (const Json* resolution = optional(root, "resolution")) {
            SCHUIMM_JSON_TRY(readJsonObject(*resolution, "resolution"));
            SCHUIMM_JSON_TRY(onlyKnown(*resolution, "resolution", {"width", "height"}));
            SCHUIMM_JSON_TRY(required(*resolution, "resolution", "width", value));
            SCHUIMM_JSON_TRY(readInteger(*value, "resolution.width", minGameResolution, maxGameResolution, game.resolution.width));
            SCHUIMM_JSON_TRY(required(*resolution, "resolution", "height", value));
            SCHUIMM_JSON_TRY(readInteger(*value, "resolution.height", minGameResolution, maxGameResolution, game.resolution.height));
        }
        if (const Json* settings = optional(root, "export")) {
            SCHUIMM_JSON_TRY(readExport(*settings, game.exportSettings));
        }
        if (const Json* selection = optional(root, "default_cursor")) {
            std::string cursorId;
            SCHUIMM_JSON_TRY(readIdentifier(*selection, "default_cursor", cursorId));
            game.defaultCursor = game.findCursor(cursorId);
            if (!game.defaultCursor) return fail("default_cursor", concat("unknown cursor '", cursorId, "'"));
        }
        if (const Json* pixelPerfect = optional(root, "pixel_perfect")) {
            SCHUIMM_JSON_TRY(readBool(*pixelPerfect, "pixel_perfect", game.pixelPerfect));
        }
        return game;
    }

private:
    Status readFonts(const Json& value, std::vector<FontDefinition>& fonts) const
    {
        SCHUIMM_JSON_TRY(readArray(value, "fonts"));
        SCHUIMM_JSON_TRY(readCount(value, "fonts", maxGameEntries, "fonts"));
        IdMap ids;
        for (std::size_t i = 0; i < value.size(); ++i) {
            const auto& font = value[i];
            const auto at = element("fonts", i);
            SCHUIMM_JSON_TRY(onlyKnown(font, at, {"id", "file", "size"}));
            std::string id;
            SCHUIMM_JSON_TRY(readUniqueIdentifier(font, at, ids, id));
            const Json* field = nullptr;
            std::optional<AssetPath> file;
            SCHUIMM_JSON_TRY(required(font, at, "file", field));
            SCHUIMM_JSON_TRY(readAssetPath(*field, concat(at, ".file"), file));
            if (!file) return fail(concat(at, ".file"), "expected a font file path");
            int size = 0;
            SCHUIMM_JSON_TRY(required(font, at, "size", field));
            SCHUIMM_JSON_TRY(readInteger(*field, concat(at, ".size"), 1, maxFontSize, size));
            fonts.push_back({std::move(id), std::move(*file), size});
        }
        return {};
    }

    Status readAudio(const Json& value, std::vector<AudioDefinition>& audio) const
    {
        SCHUIMM_JSON_TRY(readArray(value, "audio"));
        SCHUIMM_JSON_TRY(readCount(value, "audio", maxGameEntries, "audio"));
        IdMap ids;
        for (std::size_t i = 0; i < value.size(); ++i) {
            const auto& entry = value[i];
            const auto at = element("audio", i);
            SCHUIMM_JSON_TRY(onlyKnown(entry, at, {"id", "file"}));
            std::string id;
            SCHUIMM_JSON_TRY(readUniqueIdentifier(entry, at, ids, id));
            const Json* field = nullptr;
            std::optional<AssetPath> file;
            SCHUIMM_JSON_TRY(required(entry, at, "file", field));
            SCHUIMM_JSON_TRY(readAssetPath(*field, concat(at, ".file"), file));
            if (!file || (file->extension() != ".wav" && file->extension() != ".ogg")) {
                return fail(concat(at, ".file"), "expected a WAV (.wav) or Ogg Vorbis (.ogg) file");
            }
            audio.push_back({std::move(id), std::move(*file)});
        }
        return {};
    }

    Status readSpeech(const Json& value, GameResource& game) const
    {
        SpeechSettings& speech = game.speech;
        SCHUIMM_JSON_TRY(readJsonObject(value, "speech"));
        SCHUIMM_JSON_TRY(onlyKnown(value, "speech", {"font", "color", "outline_color", "outline_width", "max_width",
                                                    "margin", "speed", "auto_advance"}));
        if (const Json* font = optional(value, "font")) {
            SCHUIMM_JSON_TRY(readIdentifier(*font, "speech.font", speech.font.emplace()));
            if (game.findFont(*speech.font) == nullptr) {
                return fail("speech.font", concat("unknown font '", *speech.font, "' (declare it in \"fonts\")"));
            }
        }
        if (const Json* color = optional(value, "color")) SCHUIMM_JSON_TRY(room::readColorCode(*this, *color, "speech.color", speech.color));
        if (const Json* color = optional(value, "outline_color")) {
            SCHUIMM_JSON_TRY(room::readColorCode(*this, *color, "speech.outline_color", speech.outlineColor));
        }
        if (const Json* width = optional(value, "outline_width")) {
            SCHUIMM_JSON_TRY(readInteger(*width, "speech.outline_width", 0, room::maxTextOutlineWidth, speech.outlineWidth));
        }
        if (const Json* width = optional(value, "max_width")) {
            SCHUIMM_JSON_TRY(readFloatInRange(*width, "speech.max_width", 1.0, static_cast<double>(room::maxTextWidth), speech.maxWidth));
        }
        if (const Json* margin = optional(value, "margin")) {
            double number = 0;
            SCHUIMM_JSON_TRY(readNumber(*margin, "speech.margin", number));
            if (number < 0.0 || number > 10000.0) return fail("speech.margin", "must be between 0 and 10000 pixels");
            speech.margin = static_cast<float>(number);
        }
        if (const Json* speed = optional(value, "speed")) {
            SCHUIMM_JSON_TRY(readFloatInRange(*speed, "speech.speed", static_cast<double>(minSpeechSpeed),
                                              static_cast<double>(maxSpeechSpeed), speech.speed));
        }
        if (const Json* advance = optional(value, "auto_advance")) SCHUIMM_JSON_TRY(readBool(*advance, "speech.auto_advance", speech.autoAdvance));
        return {};
    }

    Status readExport(const Json& value, std::optional<ExportSettings>& out) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, "export"));
        SCHUIMM_JSON_TRY(onlyKnown(value, "export", {"name", "identifier", "icon", "file"}));
        const Json* field = nullptr;
        std::string name;
        std::string identifier;
        std::string file;
        std::optional<AssetPath> icon;
        SCHUIMM_JSON_TRY(required(value, "export", "name", field));
        SCHUIMM_JSON_TRY(readString(*field, "export.name", name));
        if (auto reason = checkExportName(name)) return fail("export.name", *reason);
        SCHUIMM_JSON_TRY(required(value, "export", "identifier", field));
        SCHUIMM_JSON_TRY(readString(*field, "export.identifier", identifier));
        if (auto reason = checkExportIdentifier(identifier)) return fail("export.identifier", *reason);
        SCHUIMM_JSON_TRY(required(value, "export", "icon", field));
        SCHUIMM_JSON_TRY(readAssetPath(*field, "export.icon", icon));
        if (!icon) return fail("export.icon", "expected the path of a PNG image");
        if (auto reason = checkExportIcon(*icon)) return fail("export.icon", *reason);
        SCHUIMM_JSON_TRY(required(value, "export", "file", field));
        SCHUIMM_JSON_TRY(readString(*field, "export.file", file));
        if (auto reason = checkExportFile(file)) return fail("export.file", *reason);
        out = ExportSettings{std::move(name), std::move(identifier), std::move(*icon), std::move(file)};
        return {};
    }

    Status readThumbnail(const Json& value, Extent2D& bounds) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, "thumbnail"));
        SCHUIMM_JSON_TRY(onlyKnown(value, "thumbnail", {"width", "height"}));
        if (const Json* width = optional(value, "width")) {
            SCHUIMM_JSON_TRY(readInteger(*width, "thumbnail.width", 1, maxThumbnailSize, bounds.width));
        }
        if (const Json* height = optional(value, "height")) {
            SCHUIMM_JSON_TRY(readInteger(*height, "thumbnail.height", 1, maxThumbnailSize, bounds.height));
        }
        return {};
    }

    Status readTransition(const Json& value, GameResource& game) const
    {
        TransitionSettings& transition = game.transition;
        SCHUIMM_JSON_TRY(readJsonObject(value, "transition"));
        SCHUIMM_JSON_TRY(onlyKnown(value, "transition", {"effect", "duration", "color"}));
        if (const Json* effect = optional(value, "effect")) {
            std::string name;
            SCHUIMM_JSON_TRY(readString(*effect, "transition.effect", name));
            if (name == "immediate") {
                transition.effect = TransitionEffect::Immediate;
            } else if (name == "fade") {
                transition.effect = TransitionEffect::Fade;
            } else {
                return fail("transition.effect", concat("unknown effect '", name, "' (\"immediate\" or \"fade\")"));
            }
        }
        if (const Json* duration = optional(value, "duration")) {
            SCHUIMM_JSON_TRY(readFloatInRange(*duration, "transition.duration", 0.0, maxFadeSeconds, transition.duration));
        }
        if (const Json* color = optional(value, "color")) {
            SCHUIMM_JSON_TRY(room::readColorCode(*this, *color, "transition.color", transition.color));
            if (!isOpaqueColor(transition.color)) {
                return fail("transition.color", "a transition colour must be opaque (\"#RRGGBB\" or \"#RRGGBBFF\")");
            }
        }
        return {};
    }

    Status readCursors(const Json& value, std::vector<CursorDefinition>& cursors) const
    {
        SCHUIMM_JSON_TRY(readArray(value, "cursors"));
        SCHUIMM_JSON_TRY(readCount(value, "cursors", maxGameEntries, "cursors"));
        IdMap ids;
        for (std::size_t i = 0; i < value.size(); ++i) {
            const auto& cursor = value[i];
            const auto at = element("cursors", i);
            SCHUIMM_JSON_TRY(onlyKnown(cursor, at, {"id", "image", "hotspot", "animation", "clip"}));
            std::string id;
            SCHUIMM_JSON_TRY(readUniqueIdentifier(cursor, at, ids, id));
            const Json* field = nullptr;
            if (const Json* animation = optional(cursor, "animation")) {
                // An animated cursor: its frames' pivots are the hotspot.
                if (optional(cursor, "image") != nullptr) {
                    return fail(concat(at, ".image"), "a cursor has either an image or an animation, not both");
                }
                if (optional(cursor, "hotspot") != nullptr) {
                    return fail(concat(at, ".hotspot"), "an animated cursor takes its hotspot from the pivot of each frame");
                }
                CursorDefinition definition;
                definition.id = std::move(id);
                SCHUIMM_JSON_TRY(readAssetPath(*animation, concat(at, ".animation"), definition.animation));
                if (!definition.animation) return fail(concat(at, ".animation"), "expected an animation asset path");
                if (!hasResourceSuffix(definition.animation->view(), ".anim.json"))
                    return fail(concat(at, ".animation"), "expected a file ending in .anim.json");
                SCHUIMM_JSON_TRY(required(cursor, at, "clip", field));
                SCHUIMM_JSON_TRY(readIdentifier(*field, concat(at, ".clip"), definition.clip));
                cursors.push_back(std::move(definition));
                continue;
            }
            if (optional(cursor, "clip") != nullptr) return fail(concat(at, ".clip"), "a clip needs an \"animation\"");
            std::optional<AssetPath> image;
            SCHUIMM_JSON_TRY(required(cursor, at, "image", field));
            SCHUIMM_JSON_TRY(readAssetPath(*field, concat(at, ".image"), image));
            if (!image) return fail(concat(at, ".image"), "expected an image asset path");
            SCHUIMM_JSON_TRY(required(cursor, at, "hotspot", field));
            const auto hotspotPath = concat(at, ".hotspot");
            SCHUIMM_JSON_TRY(readArray(*field, hotspotPath));
            if (field->size() != 2) return fail(hotspotPath, "expected two pixel coordinates");
            int x = 0;
            int y = 0;
            SCHUIMM_JSON_TRY(readInteger((*field)[0], element(hotspotPath, 0), 0, Image::maxDimension - 1, x));
            SCHUIMM_JSON_TRY(readInteger((*field)[1], element(hotspotPath, 1), 0, Image::maxDimension - 1, y));
            CursorDefinition definition;
            definition.id = std::move(id);
            definition.image = std::move(*image);
            definition.hotspot = {static_cast<float>(x), static_cast<float>(y)};
            cursors.push_back(std::move(definition));
        }
        return {};
    }

    Status readPaths(const Json& value, std::string_view path, std::string_view extension, std::string_view what,
                     std::vector<AssetPath>& out) const
    {
        SCHUIMM_JSON_TRY(readArray(value, path));
        SCHUIMM_JSON_TRY(readCount(value, path, maxGameEntries, "entries"));
        std::set<std::string> seen;
        for (std::size_t i = 0; i < value.size(); ++i) {
            const std::string at = element(path, i);
            std::optional<AssetPath> asset;
            SCHUIMM_JSON_TRY(readAssetPath(value[i], at, asset));
            if (!asset) return fail(at, "expected an asset path, found null");
            const auto filename = asset->fileName();
            if (filename.size() <= extension.size() || !filename.ends_with(extension)) {
                return fail(at, concat("must name ", what, " (", extension, "), found '", asset->view(), "'"));
            }
            if (!seen.insert(std::string(asset->view())).second) {
                return fail(at, concat("'", asset->view(), "' is listed twice"));
            }
            out.push_back(std::move(*asset));
        }
        return {};
    }
};

} // namespace

Extent2D thumbnailSize(Extent2D virtualSize, Extent2D bounds) noexcept
{
    if (virtualSize.isEmpty() || bounds.isEmpty()) return {1, 1};
    const double vw = virtualSize.width;
    const double vh = virtualSize.height;
    const double scale = std::min({static_cast<double>(bounds.width) / vw, static_cast<double>(bounds.height) / vh, 1.0});
    const auto side = [scale](double length, int limit) {
        const double scaled = std::round(length * scale);
        return static_cast<int>(std::clamp(scaled, 1.0, static_cast<double>(limit)));
    };
    return {side(vw, std::min(bounds.width, virtualSize.width)), side(vh, std::min(bounds.height, virtualSize.height))};
}

bool GameResource::hasRoom(const AssetPath& room) const noexcept
{
    return std::find(rooms.begin(), rooms.end(), room) != rooms.end();
}

const AudioDefinition* GameResource::findAudio(std::string_view audioId) const noexcept
{
    const auto found = std::find_if(audio.begin(), audio.end(), [audioId](const auto& entry) { return entry.id == audioId; });
    return found != audio.end() ? &*found : nullptr;
}

const FontDefinition* GameResource::findFont(std::string_view fontId) const noexcept
{
    const auto found = std::find_if(fonts.begin(), fonts.end(), [fontId](const auto& font) { return font.id == fontId; });
    return found != fonts.end() ? &*found : nullptr;
}

std::optional<std::size_t> GameResource::findCursor(std::string_view cursorId) const noexcept
{
    const auto found = std::find_if(cursors.begin(), cursors.end(), [cursorId](const auto& cursor) { return cursor.id == cursorId; });
    if (found == cursors.end()) return std::nullopt;
    return static_cast<std::size_t>(found - cursors.begin());
}

Result<GameResource> decodeGameResource(std::span<const std::byte> data, std::string_view sourceName)
{
    if (!hasResourceSuffix(sourceName, ".game.json"))
        return makeError(ErrorCode::InvalidData, std::string(sourceName) + ": expected a .game.json filename");
    const Decoder decoder(sourceName);
    return json::decodeDocument<GameResource>(decoder, data, [&decoder](const Json& root) { return decoder.decodeRoot(root); });
}

Result<GameResource> loadGameResource(const AssetLocator& locator, const AssetPath& asset, ResourceCache<Image>* images,
                                      room::ActorLibrarySources librarySources, const GameDefinitionSource& source)
{
    auto game = [&]() -> Result<GameResource> {
        if (source) return source(asset);
        auto bytes = locator.readBytes(asset, maxGameDefinitionBytes);
        if (!bytes) return std::unexpected(bytes.error());
        return decodeGameResource(*bytes, asset.view());
    }();
    if (!game) return game;
    for (std::size_t i = 0; i < game->fonts.size(); ++i) {
        const auto& font = game->fonts[i];
        auto face = loadFontFace(locator, font.file);
        if (!face) {
            return makeError(face.error().code, concat(asset.view(), ": ", element("fonts", i), ".file: ", face.error().message));
        }
        if (auto metrics = face->metrics(font.size); !metrics) {
            return makeError(metrics.error().code, concat(asset.view(), ": ", element("fonts", i), ".size: ", metrics.error().message));
        }
    }
    if (game->cursors.empty()) return game;
    ResourceCache<Image> localImages(locator, loadImage);
    auto& cache = images != nullptr ? *images : localImages;
    std::optional<room::ActorLibrary> animations;
    for (std::size_t i = 0; i < game->cursors.size(); ++i) {
        auto& cursor = game->cursors[i];
        const auto at = element("cursors", i);
        if (cursor.isAnimated()) {
            if (!animations) animations.emplace(locator, librarySources);
            auto resource = animations->loadAnimation(*cursor.animation);
            if (!resource) {
                return makeError(resource.error().code, concat(asset.view(), ": ", at, ".animation: ", resource.error().message));
            }
            auto clip = animation::AnimationClipRef::find(*resource, cursor.clip);
            if (!clip) {
                return makeError(ErrorCode::InvalidData, concat(asset.view(), ": ", at, ".clip: no clip '", cursor.clip, "' in '",
                                                                cursor.animation->view(), "'"));
            }
            cursor.resolved = std::move(*clip);
            continue;
        }
        auto image = cache.load(ResourceId<Image>(*cursor.image));
        if (!image) {
            return makeError(image.error().code, concat(asset.view(), ": ", at, ".image: ", image.error().message));
        }
        const auto size = (*image)->size();
        if (cursor.hotspot.x >= static_cast<float>(size.width) || cursor.hotspot.y >= static_cast<float>(size.height)) {
            return makeError(ErrorCode::InvalidData, concat(asset.view(), ": ", at, ".hotspot: must lie inside its ",
                                                            size.width, "x", size.height, " image"));
        }
    }
    return game;
}

namespace {

bool isAsciiLetter(char c) noexcept { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool isAsciiDigit(char c) noexcept { return c >= '0' && c <= '9'; }

} // namespace

std::optional<std::string> checkExportName(std::string_view name)
{
    if (name.empty()) return "an application name is not empty";
    if (name.size() > maxExportNameLength) return concat("at most ", maxExportNameLength, " bytes, found ", name.size());
    for (const char c : name) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20 || byte == 0x7F) return "an application name has no control characters";
    }
    if (name.front() == ' ' || name.back() == ' ') return "an application name does not start or end with a space";
    if (!utf8::isValid(name)) return "an application name is UTF-8";
    return std::nullopt;
}

std::optional<std::string> checkExportIdentifier(std::string_view identifier)
{
    const std::string expected = concat("expected a reverse-DNS identifier such as \"org.example.mygame\", found '",
                                        identifier, "'");
    if (identifier.empty() || identifier.size() > maxExportIdentifierLength) return expected;
    std::size_t labels = 0;
    std::size_t start = 0;
    while (true) {
        const std::size_t end = std::min(identifier.find('.', start), identifier.size());
        const std::string_view label = identifier.substr(start, end - start);
        if (label.empty() || !isAsciiLetter(label.front())) return expected;
        for (const char c : label) {
            if (!isAsciiLetter(c) && !isAsciiDigit(c) && c != '-') return expected;
        }
        ++labels;
        if (end == identifier.size()) break;
        start = end + 1;
    }
    if (labels < 2) return expected;
    return std::nullopt;
}

std::optional<std::string> checkExportFile(std::string_view file)
{
    const std::string expected = concat("expected a file name of letters, digits, '-' and '_' such as \"MyGame\", found '",
                                        file, "'");
    if (file.empty() || file.size() > maxExportFileLength) return expected;
    if (!isAsciiLetter(file.front()) && !isAsciiDigit(file.front())) return expected;
    for (const char c : file) {
        if (!isAsciiLetter(c) && !isAsciiDigit(c) && c != '-' && c != '_') return expected;
    }
    return std::nullopt;
}

std::optional<std::string> checkExportIcon(const AssetPath& icon)
{
    if (icon.extension() != ".png") return concat("an icon is a PNG image (.png), found '", icon.view(), "'");
    return std::nullopt;
}

} // namespace schuimm::adventure

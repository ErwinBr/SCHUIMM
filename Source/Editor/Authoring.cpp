#include "Editor/Resources.h"
#include "Resource/ResourceName.h"
#include "Resource/Json/JsonDecoder.h"

#include <algorithm>
#include <array>

namespace schuimm::editor {
namespace {
using json::Json;
constexpr std::array endings{".game.json", ".room.json", ".actor.json", ".item.json", ".interface.json",
                             ".sprites.json", ".anim.json", ".rig.json", ".clip.json", ".sch", ".png",
                             ".wav", ".ttf", "", ""};
constexpr std::array groups{"Game Settings", "Rooms", "Actors", "Inventory Items", "Interfaces", "Spritesheets",
                            "Sprite Animations", "Rigs", "Animation Clips", "Scripts", "Images", "Audio", "Fonts",
                            "Other Files", "Folders"};

std::string escape(std::string_view key)
{
    std::string result;
    for (char c : key) {
        if (c == '~') result += "~0";
        else if (c == '/') result += "~1";
        else result += c;
    }
    return result;
}

// Only these structural positions denote files. In particular a sprite
// animation's clip and sheet aliases are names, even if they look like paths.
Kind reference(Kind kind, const std::string& p, bool rigged)
{
    using enum Kind;
    if (kind == Game) {
        if (p == "/rooms/*") return Room;
        if (p == "/items/*") return Item;
        if (p == "/interfaces/*") return Interface;
        if (p == "/global_scripts/*") return Script;
        if (p == "/audio/*/file") return Audio;
        if (p == "/fonts/*/file") return Font;
        if (p == "/export/icon" || p == "/cursors/*/image") return Image;
        if (p == "/cursors/*/animation") return Animation;
    }
    if (kind >= Room && kind <= Interface && p == "/script") return Script;
    if (kind == Room) {
        if (p == "/actors/*/actor") return Actor;
        if (p == "/light_maps/*" || p == "/scale_map/image") return Image;
    }
    if (kind == Room || kind == Interface) {
        if (p == "/objects/*/sprite" || p == "/layers/*/sprite") return Image;
        if (p == "/objects/*/animation_resources/*" || p == "/layers/*/animation_resources/*") return Animation;
    }
    if (kind == Item && p == "/sprite") return Image;
    if ((kind == Actor || kind == Item) && p == "/animation_resources/*") return Animation;
    if (kind == Actor && p == "/rig") return Rig;
    if (kind == Actor && rigged && p == "/animations/*/*/clip") return Clip;
    if (kind == Sheet && p == "/pages/*") return Image;
    if (kind >= Animation && kind <= Clip && p == "/spritesheets/*") return Sheet;
    if (kind == Animation && p == "/clips/*/frames/*/image") return Image;
    if (kind == Rig && p == "/nodes/*/sprite/image") return Image;
    if (kind == Clip && p == "/tracks/*/keyframes/*/value/image") return Image;
    return Other;
}

// The engine decoder has already accepted the complete input. Walk that DOM
// in source order to locate editable tokens, without serialising its maps.
struct Locations {
    const std::string& input;
    Kind kind;
    bool rigged;
    Analysis& result;
    std::size_t pos = 0;

    void spaces() { pos = std::min(input.size(), input.find_first_not_of(" \n\r\t", pos)); }
    void stringEnd()
    {
        ++pos;
        while (pos < input.size()) {
            const char c = input[pos++];
            if (c == '"') break;
            if (c == '\\') ++pos;
        }
    }

    bool visit(const Json& value, std::size_t parent, const std::string& name, const std::string& pointer,
               const std::string& pattern, std::size_t start, int depth)
    {
        if (depth > 128 || result.fields.size() >= 200000) return false;
        spaces();
        const auto index = result.fields.size();
        const auto type = value.is_object() ? Value::Object : value.is_array() ? Value::Array :
                          value.is_string() ? Value::String : value.is_boolean() ? Value::Boolean :
                          value.is_number() ? Value::Number : Value::Null;
        const Kind picker = reference(kind, pattern, rigged);
        result.fields.push_back({pointer, name, type, parent, start, pos, 0, picker});
        if (value.is_structured()) {
            ++pos;
            spaces();
            for (std::size_t n = 0; n < value.size(); ++n) {
                if (n) { ++pos; spaces(); }
                const auto at = pos;
                std::string key = std::to_string(n);
                if (value.is_object()) {
                    stringEnd();
                    key = Json::parse(input.begin() + at, input.begin() + pos).get<std::string>();
                    spaces();
                    ++pos;
                }
                const bool map = value.is_array() || pattern.ends_with("/animation_resources") ||
                    pattern == "/light_maps" || pattern == "/pages" || pattern == "/spritesheets" ||
                    pattern == "/clips" || pattern == "/animations" || pattern == "/animations/*";
                const auto& child = value.is_array() ? value.at(n) : value.at(key);
                if (!visit(child, index, key, pointer + "/" + escape(key), pattern + "/" + (map ? "*" : escape(key)),
                           at, depth + 1)) return false;
                spaces();
            }
            ++pos;
        } else if (value.is_string()) {
            stringEnd();
            const auto& str = value.get_ref<const std::string&>();
            if (picker != Kind::Other) {
                auto path = AssetPath::parse(str);
                result.references.push_back({pointer, path ? path->string() : str, picker});
            }
            if (pointer == "/id") result.id = str;
            if (kind == Kind::Game && (pattern == "/fonts/*/id" || pattern == "/audio/*/id" ||
                                       pattern == "/cursors/*/id"))
                result.declarations.emplace_back(pointer, str);
        } else pos = std::min(input.size(), input.find_first_of(",]} \t\n\r", pos));
        result.fields[index].end = pos;
        return true;
    }
};
} // namespace

std::string suffix(Kind kind) { return endings[static_cast<std::size_t>(kind)]; }
std::string category(Kind kind) { return groups[static_cast<std::size_t>(kind)]; }
std::string fold(std::string_view path)
{
    std::string lower(path);
    for (char& c : lower) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return lower;
}

Kind classify(std::string_view path)
{
    const auto lower = fold(path);
    if (lower.ends_with(".ogg")) return Kind::Audio;
    if (lower.ends_with(".otf") || lower.ends_with(".ttc")) return Kind::Font;
    for (std::size_t i = 0; i < static_cast<std::size_t>(Kind::Other); ++i) {
        const auto kind = static_cast<Kind>(i);
        if (hasResourceSuffix(kind <= Kind::Script ? path : std::string_view(lower), endings[i])) return kind;
    }
    return Kind::Other;
}

std::string registration(Kind kind)
{
    switch (kind) {
        case Kind::Room: return "rooms";
        case Kind::Item: return "items";
        case Kind::Interface: return "interfaces";
        case Kind::Script: return "global_scripts";
        default: return {};
    }
}

std::string quote(const std::string& value) { return Json(value).dump(); }

std::string initialSource(Kind kind, const std::string& id)
{
    Json root{{"version", 1}};
    if (kind <= Kind::Interface) root["id"] = id;
    switch (kind) {
        case Kind::Game: root["rooms"] = Json::array(); root["program"] = "Scripts/Game.schb"; break;
        case Kind::Room: root["size"] = {{"width", 640}, {"height", 360}}; break;
        case Kind::Item: root["sprite"] = ""; break;
        case Kind::Actor: root["animation_resources"] = Json::object(); root["animations"] = Json::object(); break;
        case Kind::Sheet: root["pages"] = Json::object(); root["sprites"] = Json::object(); break;
        case Kind::Animation: root["clips"] = Json::object(); break;
        case Kind::Rig: root["nodes"] = Json::array(); break;
        case Kind::Clip:
            root["fps"] = 24;
            root["length"] = 1;
            root["loop"] = false;
            root["tracks"] = Json::array();
            break;
        case Kind::Script: return {};
        default: break;
    }
    return root.dump(2) + "\n";
}

bool within(std::string_view path, std::string_view folder)
{
    return path == folder || (path.starts_with(folder) && path.size() > folder.size() && path[folder.size()] == '/');
}

Status portablePath(std::string_view relative)
{
    auto asset = AssetPath::parse(relative);
    if (!asset || asset->view() != relative) return makeError(ErrorCode::InvalidArgument, "Use a normalised asset path.");
    for (;;) {
        const auto end = relative.find('/');
        if (auto s = validatePortableFilename(relative.substr(0, end)); !s) return s;
        if (end == relative.npos) return {};
        relative.remove_prefix(end + 1);
    }
}

Analysis analyse(const std::string& path, const std::string& source, Kind kind)
{
    Analysis result;
    if (classify(path) == Kind::Script) { result.supported = true; return result; }
    auto parsed = json::Decoder(path).parse(std::as_bytes(std::span(source)));
    if (!parsed) {
        result.syntax = parsed.error().message;
        return result;
    }
    if (kind == Kind::Other) kind = classify(path);
    result.supported = kind > Kind::Clip || !parsed->contains("version") || parsed->at("version") == 1;
    if (!result.supported) return result;
    Locations scan{source, kind, parsed->contains("rig") && !parsed->at("rig").is_null(), result};
    if (source.starts_with("\xef\xbb\xbf")) scan.pos = 3;
    if (!scan.visit(*parsed, 0, "", "", "", scan.pos, 0)) {
        result = {};
        result.syntax = "Too many properties or nesting levels for structured editing.";
    }
    return result;
}

std::string fieldValue(const Field& field, const std::string& source)
{
    const auto raw = source.substr(field.begin, field.end - field.begin);
    return field.type == Value::String ? Json::parse(raw).get<std::string>() : raw;
}

Result<std::string> changeField(const std::string& source, const Analysis& tree, std::size_t index,
                                Change action, const std::string& jsonText, const std::string& key)
{
    if (!tree.supported || index >= tree.fields.size())
        return makeError(ErrorCode::InvalidState, "Correct JSON or the resource version first.");
    const auto& field = tree.fields[index];
    std::string out(source);
    if (action == Change::Set || action == Change::Append) {
        auto check = json::Decoder("Value").parse(std::as_bytes(std::span(jsonText)));
        if (!check) return std::unexpected(check.error());
        if (action == Change::Set) out.replace(field.begin, field.end - field.begin, jsonText);
        else {
            if (field.type != Value::Array && field.type != Value::Object)
                return makeError(ErrorCode::InvalidArgument, "Select a collection.");
            const bool empty = index + 1 == tree.fields.size() || tree.fields[index + 1].begin >= field.end;
            const auto prefix = field.type == Value::Object ? quote(key) + ": " : std::string{};
            out.insert(field.end - 1, (empty ? "" : ", ") + prefix + jsonText);
        }
    } else {
        if (!index) return makeError(ErrorCode::InvalidArgument, "Select a collection entry.");
        const Field* prev = nullptr;
        const Field* next = nullptr;
        for (std::size_t i = 1; i < tree.fields.size(); ++i) {
            const auto& f = tree.fields[i];
            if (f.parent != field.parent) continue;
            if (i < index) prev = &f;
            if (i > index) { next = &f; break; }
        }
        if (action == Change::Remove) {
            const auto first = prev ? prev->end : field.start;
            out.erase(first, (!prev && next ? next->start : field.end) - first);
        } else {
            const auto* a = action == Change::Up ? prev : &field;
            const auto* b = action == Change::Up ? &field : next;
            if (!a || !b) return makeError(ErrorCode::InvalidArgument, "Already at the collection boundary.");
            out.replace(b->start, b->end - b->start, source, a->start, a->end - a->start);
            out.replace(a->start, a->end - a->start, source, b->start, b->end - b->start);
        }
    }
    if (auto parsed = json::Decoder("Edit").parse(std::as_bytes(std::span(out))); !parsed)
        return std::unexpected(parsed.error());
    return out;
}
} // namespace schuimm::editor

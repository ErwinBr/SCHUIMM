#include "Editor/Composition.h"
#include "Editor/Artwork.h"
#include "Editor/Inventory.h"
#include "Room/ObjectAnimation.h"
#include <algorithm>

namespace schuimm::editor::visual {
namespace {
using json::Json;
constexpr const char* groups[] = {"/layers","/objects","/actors"};
bool supported(const std::string& group) { return std::ranges::contains(groups,group); }

Keys identifiers(const Json& root, const std::string& collection)
{
    Keys used;
    for (std::string group : groups) {
        if ((group == "/actors") != (collection == "/actors")) continue;
        auto list = root.find(group.substr(1));
        if (list == root.end() || !list->is_array()) continue;
        for (const auto& e : *list)
            if (e.contains("id") && e.at("id").is_string()) used.insert(e.at("id").get<std::string>());
    }
    return used;
}
void reserveIdentifiers(const Session& owner,Keys& reserved)
{
    // The compiler exposes all scene entities in a single script namespace.
    for (const auto& [file,entry] : owner.index()) {
        if (!entry.reachable || (!visualDocument(entry.kind) && entry.kind!=Kind::Item)) continue;
        const auto& model=owner.model(file);
        reserved.insert(model.id);
        for (const auto& f : model.fields)
            if (f.name=="id" && (f.pointer.starts_with("/objects/") || f.pointer.starts_with("/actors/") ||
                f.pointer.starts_with("/layers/"))) reserved.insert(fieldValue(f,owner.source(file)));
    }
}
std::string unused(const Keys& used, const std::string& base)
{
    if (!used.contains(base)) return base;
    for (unsigned i = 2;; ++i) {
        auto id = base + "_" + std::to_string(i);
        if (!used.contains(id)) return id;
    }
}

// Work in original source spans. Preserve untouched members (including
// nested geometry and speech definitions) byte for byte.
std::string editMembers(const Document& doc, std::size_t parent, const Json& before, const Json& after)
{
    const auto& fields = doc.model.fields;
    const auto& object = fields.at(parent);
    std::string output;
    bool any = false;
    auto cursor = object.begin;
    for (auto i = parent+1; i < fields.size() && fields[i].begin < object.end; ++i) {
        const auto& f = fields[i];
        if (f.parent != parent) continue;
        if (after.contains(f.name)) {
            output.append(doc.text,cursor,f.begin-cursor);
            if (before.at(f.name) == after.at(f.name)) output.append(doc.text,f.begin,f.end-f.begin);
            else output += after.at(f.name).dump();
            cursor = f.end;
            any = true;
        } else {
            // Skip this member and its preceding separator (or preserve
            // the opening brace if removing the first member).
            if (!any) output = "{";
            cursor = f.end;
            if (!any) {
                auto next = doc.text.find_first_not_of(" \n\r\t",cursor);
                if (next != std::string::npos && doc.text[next] == ',') cursor = next+1;
            }
        }
    }
    if (cursor == object.begin) { output = "{"; ++cursor; }
    for (const auto& [key,value] : after.items()) if (!before.contains(key)) {
        if (any) output += ", ";
        output += quote(key) + ": " + value.dump();
        any = true;
    }
    output.append(doc.text,cursor,object.end-cursor);
    return output;
}

Status check(PreviewResources& resources, const Session& owner, const std::string& group, const Json& value)
{
    Element e;
    e.collection = group;
    e.id = value.at("id").get<std::string>();
    if (group == "/actors") e.form = Form::Actor;
    else if (value.contains("text")) e.form = Form::Text;
    else if (value.contains("animation_resources")) e.form = Form::Animated;
    else {
        auto data = resources.decode(group,value);
        if (!data) return std::unexpected(data.error());
        if (value.contains("sprite")) {
            auto i = owner.index().find(value.at("sprite").get<std::string>());
            if (i == owner.index().end() || i->second.kind != Kind::Image || !i->second.issue.empty() || i->second.dimensions.isEmpty())
                return makeError(ErrorCode::InvalidData,"Select an existing, readable image.");
        }
        return {};
    }
    return resources.resolve(e,value);
}

// Reuse the matching scene decoder for the fields being written. The other fields in
// this probe are valid stand-ins only and never enter the document.
Status checkUpdate(PreviewResources& resources, const Session& owner, const std::string& group,
                   const Json& before, const Json& after, const Json& changes)
{
    Json probe = {{"id","preview"},{"position",{0,0}}};
    const bool editsAnimation = changes.contains("animation_resources") || changes.contains("animations") ||
                           changes.contains("default_animation") || changes.contains("channels");
    if (group == "/layers" && !editsAnimation) probe["sprite"] = "Preview.png";
    if (group == "/actors") probe["actor"] = "Preview.actor.json";
    for (const auto& [key,value] : changes.items())
        if (!value.is_null()) probe[key] = value;

    if (editsAnimation) {
        if (!before.contains("animation_resources") || after.contains("sprite") || after.contains("text"))
            return makeError(ErrorCode::InvalidArgument,"Select an animated object or layer.");
        for (auto key : {"animation_resources","animations","default_animation","channels"})
            if (after.contains(key)) probe[key] = after.at(key);
        auto decoded = resources.decode(group,probe);
        if (!decoded) return std::unexpected(decoded.error());
        if (!resources.library) return std::unexpected(resources.locator.error());
        const auto& config = group == "/layers" ? decoded->layers.front().animation : decoded->objects.front().animation;
        if (!config) return makeError(ErrorCode::InvalidArgument,"Missing animation configuration.");
        // All mappings using a replaced resource need valid clips. Other
        // missing files can be repaired in subsequent transactions.
        auto changed = [&](const char* field, const std::string& name) {
            return !before.contains(field) || !before.at(field).contains(name) ||
                   before.at(field).at(name) != after.at(field).at(name);
        };
        for (const auto& [name,path] : config->resources) {
            if (!changed("animation_resources",name)) continue;
            auto loaded = resources.library->loadAnimation(path);
            if (!loaded) return std::unexpected(loaded.error());
        }
        for (const auto& [name,mapping] : config->animations) {
            if (!changed("animation_resources",mapping.resource) && !changed("animations",name) &&
                !(changes.contains("default_animation") && name == config->defaultAnimation)) continue;
            auto loaded = resources.library->loadAnimation(config->resources.at(mapping.resource));
            if (!loaded) return std::unexpected(loaded.error());
            if (!animation::AnimationClipRef::find(*loaded,mapping.clip))
                return makeError(ErrorCode::InvalidData,"Invalid clip for animation " + name);
        }
        return {};
    }
    if (group == "/actors" && (changes.contains("actor") || changes.contains("animation") || changes.contains("facing"))) {
        for (auto key : {"actor","animation","facing"})
            if (after.contains(key)) probe[key] = after.at(key);
        return check(resources,owner,group,probe);
    }
    if (changes.contains("sprite")) return check(resources,owner,group,probe);
    if (changes.contains("text")) {
        const auto& old = before.at("text");
        const auto& next = after.at("text");
        if (!next.is_object() || !next.contains("font"))
            return makeError(ErrorCode::InvalidArgument,"Text needs a font.");
        const bool newFont = !old.contains("font") || old.at("font") != next.at("font");
        Json text = {{"font","preview"}};
        for (const auto& [key,value] : next.items())
            if (!old.contains(key) || old.at(key) != value) text[key] = value;
        probe["text"] = std::move(text);
        if (newFont) return check(resources,owner,group,probe);
    }
    auto decoded = resources.decode(group,probe);
    if (!decoded) return std::unexpected(decoded.error());
    return {};
}
} // namespace

Composition::Composition(const Session& owner, const std::shared_ptr<Document>& doc, const Selection& state)
    : document(doc), path(doc->path), inputs(previewInputs(owner,path)), selection(state)
{
    if (!doc->model.supported || !visualDocument(classify(path))) return;
    auto parsed = json::Decoder(path).parse(std::as_bytes(std::span(doc->text)));
    if (!parsed || !parsed->is_object()) return;
    root = std::move(*parsed);
    for (const auto& field : doc->model.fields) {
        if (!selection.selected.contains(field.pointer)) continue;
        auto group = field.pointer.substr(0,field.pointer.rfind('/'));
        if (supported(group) && root.at(group.substr(1)).is_array())
            entries.push_back({group,root.at(Json::json_pointer(field.pointer))});
    }
}
std::string Composition::suggest(const Session& owner, const std::string& collection, Form form, const std::string& source) const
{
    Keys used;
    reserveIdentifiers(owner,used);
    // The document itself may not be registered with the game yet.
    used.merge(identifiers(root,"/objects"));
    used.merge(identifiers(root,"/actors"));
    used.insert(owner.model(path).id);
    // A script that declares the same name at its top level does not compile either.
    for (const auto& [file,entry] : owner.index()) {
        if (!entry.reachable || entry.kind!=Kind::Script) continue;
        for (const auto& symbol : inspectScript(file,owner.source(file)).outline)
            if (symbol.parent<0 && (symbol.kind=="func" || symbol.kind=="var" || symbol.kind=="enum")) used.insert(symbol.name);
    }
    const auto base = !source.empty() ? aliasFrom(source) : form==Form::Text ? "text" :
                      collection=="/layers" ? "new_layer" : "new_object";
    return freeName(base,[&](const auto& name){return used.contains(name) || !entityNameProblem(name).empty();});
}

Result<Keys> Composition::apply(Session& owner, Operation op, Clipboard additions, const Json& changes) const
{
    auto doc = document.lock();
    if (!doc || !root.is_object() || doc->conflict || doc->missing || doc->path != path ||
        !owner.documents().contains(path) || owner.documents().at(path) != doc || previewInputs(owner,path) != inputs)
        return makeError(ErrorCode::InvalidState,"Scene or project changed. Refresh and retry.");
    const bool modifying = op == Operation::Update || op == Operation::Erase;
    if (modifying) {
        if (entries.empty() || entries.size() != selection.selected.size())
            return makeError(ErrorCode::InvalidArgument,"Select scene elements first.");
        for (const auto& key : selection.selected) if (selection.locked.contains(key))
            return makeError(ErrorCode::InvalidState,"Unlock selected elements first.");
    } else if (additions.empty()) return makeError(ErrorCode::InvalidArgument,"Nothing to insert.");
    if (op == Operation::Update && (!changes.is_object() || (changes.contains("id") && entries.size() != 1)))
        return makeError(ErrorCode::InvalidArgument,"Invalid property selection.");
    for (const auto& entry : additions) if (!supported(entry.collection))
        return makeError(ErrorCode::InvalidArgument,"Unsupported scene collection.");

    const bool ui=classify(path)==Kind::Interface;
    if (ui) {
        if (std::ranges::any_of(additions,[](const auto& item){return item.collection=="/actors";}) ||
            std::ranges::any_of(entries,[](const auto& item){return item.collection=="/actors";}))
            return makeError(ErrorCode::InvalidArgument,"Interfaces cannot contain actors.");
        for (auto key : {"depth","light_map_enabled","perspective_scale","zoom_factor","parallax"})
            if (changes.contains(key)) return makeError(ErrorCode::InvalidArgument,"Unsupported interface property.");
    }
    PreviewResources resources(owner,ui);
    Keys result;
    std::map<std::size_t,std::pair<std::size_t,std::string>> patches;
    std::string missing;
    auto sceneIds = identifiers(root,"/objects");
    if (ui && op==Operation::Paste) reserveIdentifiers(owner,sceneIds);
    auto actorIds = identifiers(root,"/actors");
    for (const auto& group : roomCollections().first(ui ? 2 : 3)) {
        const std::string key = group.pointer, name = key.substr(1);
        auto& used = key == "/actors" ? actorIds : sceneIds;
        auto list = root.find(name);
        const auto& fields = doc->model.fields;
        auto array = std::ranges::find(fields,key,&Field::pointer);
        const auto parent = static_cast<std::size_t>(array-fields.begin());
        const auto added = static_cast<std::size_t>(std::ranges::count(additions,key,&EntryData::collection));
        if (!modifying && added && added + (list == root.end() ? 0 : list->size()) > group.limit)
            return makeError(ErrorCode::InvalidArgument,"Collection limit reached: " + name);
        if (!modifying && !added) continue;
        std::string body;
        std::size_t count = 0;
        bool changed = false;
        auto append = [&](std::string_view item) {
            if (count++) body += ",\n    ";
            body += item;
        };
        auto store = [&](Json value, bool paste, const Json* original, std::size_t index) -> Status {
            const bool checkId = !original || changes.contains("id");
            if (checkId && (!value.contains("id") || !value.at("id").is_string()))
                return makeError(ErrorCode::InvalidArgument,"Enter a scene element identifier.");
            auto id = checkId ? value.at("id").get<std::string>() : std::string{};
            if (paste) {
                value["id"] = id = unused(used,id + "_copy");
                if (value.contains("position")) {
                    const json::Decoder decoder(id);
                    Vec2 position{};
                    if (auto valid=decoder.readPoint(value.at("position"),"position",position); !valid) return valid;
                    auto& axes=value.at("position");
                    for (auto& axis : axes) axis=axis.get<double>()+16;
                    if (value.contains("depth") && value.contains("depth_line")) {
                        float depth{};
                        if (auto valid=decoder.readCoordinate(value.at("depth"),"depth",depth); !valid) return valid;
                        if (auto moved=movedDepth(depth,true,position.y,axes.at(1).get<float>())) value["depth"]=*moved;
                    }
                }
            }
            if (checkId && (!original || !original->contains("id") || original->at("id") != id)) {
                if (auto problem = entityNameProblem(id); !problem.empty())
                    return makeError(ErrorCode::InvalidArgument,std::move(problem));
                if (!used.insert(id).second) return makeError(ErrorCode::InvalidArgument,"Identifier already used: " + id);
            }
            auto status = original ? checkUpdate(resources,owner,key,*original,value,changes)
                                   : check(resources,owner,key,value);
            if (!status) return status;
            result.insert(key + "/" + std::to_string(count));
            if (original) {
                const auto& f = fields[index];
                patches.emplace(f.begin,std::pair{f.end,editMembers(*doc,index,*original,value)});
                ++count;
            } else append(value.dump());
            changed = true;
            return {};
        };
        if (list != root.end() && list->is_array() && !modifying) count = list->size();
        if (modifying && list != root.end() && list->is_array() && array != fields.end()) {
            for (std::size_t i = parent+1; i < fields.size() && fields[i].begin < array->end; ++i) {
                const auto& f = fields[i];
                if (f.parent != parent) continue;
                if (!selection.selected.contains(f.pointer)) {
                    if (op == Operation::Update) { ++count; continue; }
                    append(std::string_view(doc->text).substr(f.begin,f.end-f.begin));
                    continue;
                }
                changed = true;
                if (op == Operation::Erase) continue;
                const auto& before = root.at(Json::json_pointer(f.pointer));
                if (!before.is_object()) return makeError(ErrorCode::InvalidArgument,"Repair malformed entry first.");
                auto value = before;
                for (const auto& [field,data] : changes.items()) {
                    static const Keys allowed{"id","name","sprite","actor","animation","facing","visible","interactive",
                        "depth","opacity","tint","blocks_picking","pauseable","light_map_enabled","perspective_scale",
                        "parallax","zoom_factor","walk_speed","text","default_animation","animation_resources","animations","channels"};
                    if ((data.is_null() && (field == "sprite" || field == "text" || field == "actor")) ||
                        !allowed.contains(field) || (field == "text" && !before.contains("text")) ||
                        (field == "sprite" && !before.contains("sprite")) ||
                        ((field == "animation_resources" || field == "animations") && !before.contains(field)))
                        return makeError(ErrorCode::InvalidArgument,"Unsupported property: " + field);
                    if (data.is_null()) value.erase(field);
                    else value[field] = data;
                }
                if (auto status = store(std::move(value),false,&before,i); !status) return std::unexpected(status.error());
            }
        }
        if (!modifying) for (const auto& entry : additions) if (entry.collection == key) {
            if (list != root.end() && !list->is_array()) return makeError(ErrorCode::InvalidData,"Repair " + name + " first.");
            if (auto status = store(entry.value,op == Operation::Paste,nullptr,0); !status) return std::unexpected(status.error());
        }
        if (!changed) continue;
        if (count > group.limit) return makeError(ErrorCode::InvalidArgument,"Collection limit reached: " + name);
        if (op == Operation::Update) continue;
        if (array == fields.end()) {
            if (!root.empty() || !missing.empty()) missing += ",";
            missing += "\n  " + quote(name) + ": [" + body + "]";
        } else {
            const auto begin = op == Operation::Erase ? array->begin+1 : array->end-1;
            patches.emplace(begin,std::pair{array->end-1,std::move(body)});
        }
    }
    auto output = doc->text;
    if (!missing.empty()) output.insert(doc->model.fields.front().end-1,missing);
    for (auto it = patches.rbegin(); it != patches.rend(); ++it)
        output.replace(it->first,it->second.first-it->first,it->second.second);
    if (output.size() > textLimit || !analyse(path,output).supported)
        return makeError(ErrorCode::InvalidArgument,"Edit exceeds document limits.");
    if (auto status = owner.edit(path,std::move(output)); !status) return std::unexpected(status.error());
    return result;
}
} // namespace schuimm::editor::visual

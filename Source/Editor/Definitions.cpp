#include "Editor/Definitions.h"
#include "Room/ActorResourceLoader.h"
#include "Room/SpeechStyleLoader.h"
#include "Room/AppearanceLoader.h"
#include "Room/Facing.h"
#include "Adventure/ItemResource.h"
#include "Adventure/GameResource.h"
#include "Script/Compiler/Lexer.h"
#include "Script/Compiler/Parser.h"
#include <algorithm>
#include <cmath>

namespace schuimm::editor::visual {
using json::Json;
using Ptr=Json::json_pointer;
namespace {
auto reject(std::string why) { return makeError(ErrorCode::InvalidArgument,std::move(why)); }
void replace(Json& node,const std::string& key,const std::string& old,const std::string& name,bool& used)
{
    if (node.contains(key) && node.at(key)==old) {
        used=true;
        if (!name.empty()) node[key]=name;
    }
}
}
bool definition(Kind k) { return k==Kind::Actor || k==Kind::Item || k==Kind::Game; }
std::string stringAt(const Json& j,const std::string& key)
{
    return j.contains(key) && j.at(key).is_string() ? j.at(key).get<std::string>() : "";
}
RoomTree definitionTree(const Json& root,Kind kind)
{
    RoomTree tree;
    auto add=[&](std::string key,std::string parent,std::string label) {
        tree.lookup[key]=tree.rows.size();
        tree.rows.push_back({parent.empty()?NodeKind::Collection:NodeKind::Element,key,parent,key,label});
    };
    if (kind==Kind::Actor || root.contains("animations")) {
        for (auto key : {"animation_resources","animations"}) {
            const bool aliases=key==std::string_view("animation_resources");
            if (aliases && root.contains("rig")) continue;
            const auto group="/"+std::string(key);
            add(group,"",aliases?"Animation Resources":"Animations");
            if (root.contains(key) && root.at(key).is_object())
                for (const auto& [id,data] : root.at(key).items())
                    if (isValidIdentifier(id)) add(group+"/"+id,group,id);
        }
    }
    if (kind==Kind::Actor) {
        add("/hit_area","","Hit Area");
        add("/interaction","","Interaction");
        add("/movement","","Movement");
    }
    add("/speech","","Speech");
    return tree;
}
Status checkDefinition(const Session& owner,const std::string& path,const Json& value)
{
    const auto text=value.dump();
    const auto bytes=std::as_bytes(std::span(text));
    const auto kind=classify(path);
    if (kind==Kind::Game) {
        auto result=adventure::decodeGameResource(bytes,path);
        if (!result) return std::unexpected(result.error());
        PreviewResources media(owner);
        for (const auto& cursor : result->cursors) {
            if (cursor.animation) {
                if (!media.library) return std::unexpected(media.locator.error());
                auto animation=media.library->loadAnimation(*cursor.animation);
                if (!animation) return std::unexpected(animation.error());
                if (!animation::AnimationClipRef::find(*animation,cursor.clip))
                    return reject(cursor.id+": select an existing cursor clip.");
            } else if (cursor.image) {
                auto i=owner.index().find(cursor.image->string());
                if (i!=owner.index().end() && !i->second.dimensions.isEmpty() &&
                    (cursor.hotspot.x>=float(i->second.dimensions.width) ||
                     cursor.hotspot.y>=float(i->second.dimensions.height)))
                    return reject(cursor.id+": place the hotspot inside the cursor image.");
            }
        }
        return {};
    }
    PreviewResources preview(owner);
    if (!preview.library) return std::unexpected(preview.locator.error());
    auto& lib=*preview.library;
    const auto load=[&](const AssetPath& p){return lib.loadAnimation(p);};
    if (kind==Kind::Actor) {
        auto result=room::decodeActorResource(bytes,path,load,
            {[&](const AssetPath& p){return lib.loadRig(p);},[&](const AssetPath& p){return lib.loadKeyframeClip(p);}});
        if (!result) return std::unexpected(result.error());
    } else if (kind==Kind::Item) {
        auto result=adventure::decodeItemDefinition(bytes,path);
        if (!result) return std::unexpected(result.error());
        if (result->animation) {
            auto set=room::resolveObjectAnimations(*result->animation,load);
            if (!set) return std::unexpected(set.error());
        } else if (result->sprite && result->hotspot) {
            const auto i=owner.index().find(result->sprite->string());
            auto h=*result->hotspot;
            if (h.x<0 || h.y<0 || (i!=owner.index().end() && !i->second.dimensions.isEmpty() &&
                (h.x>=float(i->second.dimensions.width) || h.y>=float(i->second.dimensions.height))))
                return reject("Place the hotspot inside the sprite.");
        }
    } else return reject("Unsupported definition.");
    return {};
}
namespace {
Json gameFragment()
{
    return {{"version",adventure::gameResourceVersion},{"id","preview"},
            {"program","Game.schb"},{"rooms",{"Room.room.json"}}};
}
bool changed(const Json& before,const Json& after,const std::string& key)
{
    return before.contains(key)!=after.contains(key) ||
        (after.contains(key) && before.at(key)!=after.at(key));
}

// A rig or an alias may be assigned before the first mapping exists.
// Check all consumers of a replacement, even when another alias is broken.
bool validArtwork(const Session& owner,const Json& after,const Json& oldAliases,
                  const Json& mappings,bool actor,bool rig)
{
    PreviewResources preview(owner);
    if (!preview.library) return false;
    if (rig) {
        auto file=AssetPath::parse(stringAt(after,"rig"));
        if (!file || classify(file->string())!=Kind::Rig || !preview.library->loadRig(*file)) return false;
        return true;
    }
    const auto& aliases=after.at("animation_resources");
    for (const auto& entry : aliases.items()) {
        const auto& alias=entry.key();
        if (!changed(oldAliases,aliases,alias)) continue;
        auto file=AssetPath::parse(stringAt(aliases,alias));
        if (!isValidIdentifier(alias) || !file || classify(file->string())!=Kind::Animation) return false;
        auto animation=preview.library->loadAnimation(*file);
        if (!animation) return false;
        auto compatible=[&](const Json& mapping) {
            return stringAt(mapping,"resource")!=alias ||
                (*animation)->findClip(stringAt(mapping,"clip")).has_value();
        };
        for (const auto& logical : mappings) {
            if (!actor && !compatible(logical)) return false;
            if (actor && logical.is_object()) for (const auto& mapping : logical) if (!compatible(mapping)) return false;
        }
    }
    return true;
}

// Remove only fields that can be validated independently. Everything
// remaining must pass the full decoder with its dependencies below.
bool independentFields(const std::string& path,Json& part,bool actor,bool noMappings)
{
    json::Decoder decoder(path);
    std::string id,name;
    int version=0;
    if (!decoder.readVersion(part,"definition",1,1,version) || !part.contains("id") ||
        !decoder.readIdentifier(part.at("id"),"id",id)) return false;
    part.erase("version");
    part.erase("id");
    if (part.contains("name")) {
        if (!decoder.readString(part.at("name"),"name",name)) return false;
        part.erase("name");
    }
    const auto scale=actor?"default_scale":"scale";
    if (part.contains(scale)) {
        Vec2 value;
        if (!room::readManualScale(decoder,part.at(scale),scale,value)) return false;
        part.erase(scale);
    }
    if (part.contains("script")) {
        std::optional<AssetPath> script;
        if (!decoder.readAssetPath(part.at("script"),"script",script) || script->extension()!=".sch") return false;
        part.erase("script");
    }
    for (auto key : {"pauseable","interactive","light_map_enabled","perspective_scale"}) {
        if (!part.contains(key) || (!actor && std::string_view(key)!="pauseable")) continue;
        if (!part.at(key).is_boolean()) return false;
        part.erase(key);
    }
    if (actor && noMappings && part.contains("default_facing")) {
        if (!room::parseFacing(stringAt(part,"default_facing"))) return false;
        part.erase("default_facing");
    }
    return true;
}

// Validate an edit independently of unchanged, broken sections. These
// projections are decoder inputs only, never the source of a document edit.
bool validRepair(const Session& owner,const std::string& path,const Json& before,const Json& after)
{
    const auto kind=classify(path);
    const bool actor=kind==Kind::Actor;
    auto edited=[&](const std::string& key){return changed(before,after,key);};
    Json part=kind==Kind::Game ? gameFragment() : Json{{"version",1},{"id","preview"}};
    for (const auto& [key,value] : after.items()) if (edited(key)) part[key]=value;
    for (const auto& [key,value] : before.items()) if (!after.contains(key)) part.erase(key);
    auto include=[&](const std::string& key){if (after.contains(key)) part[key]=after.at(key);};
    if (kind==Kind::Game) {
        if (edited("fonts") || edited("speech")) { include("fonts"); include("speech"); }
        if (edited("cursors") || edited("default_cursor")) { include("cursors"); include("default_cursor"); }
        return checkDefinition(owner,path,part).has_value();
    }
    if (!actor && kind!=Kind::Item) return false;
    constexpr auto refs="animation_resources";
    constexpr auto clips="animations";
    if (after.contains("sprite")) {
        if (actor || after.contains(refs) || after.contains(clips) || after.contains("default_animation") ||
            after.contains("channels")) return false;
        include("sprite");
        include("hotspot");
        return checkDefinition(owner,path,part).has_value();
    }
    if (before.contains("sprite") || (after.contains("rig") && (!actor || after.contains(refs))) ||
        (edited("rig") && !after.contains("rig")) || (edited(refs) && !after.contains(refs)) ||
        (edited(clips) && !after.contains(clips)) ||
        (edited("default_animation") && !after.contains("default_animation")) ||
        (edited("default_facing") && !after.contains("default_facing"))) return false;

    const Json empty=Json::object();
    const auto& mappings=after.contains(clips)?after.at(clips):empty;
    const auto& aliases=after.contains(refs)?after.at(refs):empty;
    const auto& oldAliases=before.contains(refs)?before.at(refs):empty;
    const auto limit=actor?room::maxActorEntries:room::maxAnimationEntries;
    if (edited(refs) && (!aliases.is_object() || aliases.empty() || aliases.size()>limit)) return false;
    if (edited(clips) && (!mappings.is_object() || mappings.empty() || mappings.size()>limit)) return false;
    if (edited(refs) && oldAliases.is_object())
        for (const auto& entry : oldAliases.items()) if (!aliases.contains(entry.key())) return false;

    if (edited(refs) || (edited("rig") && mappings.empty())) {
        if (!validArtwork(owner,after,oldAliases,mappings,actor,edited("rig"))) return false;
        part.erase(refs);
        part.erase("rig");
    }
    if (!independentFields(path,part,actor,mappings.empty())) return false;
    if (part.empty()) return true;
    part["version"]=1;
    part["id"]="preview";
    // Keep mappings and their dependencies together, but leave unrelated
    // unused aliases out of the decoder's input.
    include(clips);
    include("default_animation");
    // Validate a first clip even when the default is a subsequent edit.
    if (!after.contains("default_animation") && mappings.is_object() && !mappings.empty())
        part["default_animation"]=mappings.begin().key();
    if (actor) include("default_facing");
    if (after.contains("rig")) include("rig");
    else {
        part[refs]=Json::object();
        auto use=[&](const Json& mapping) {
            auto alias=stringAt(mapping,"resource");
            if (aliases.contains(alias)) part[refs][alias]=aliases.at(alias);
        };
        for (const auto& logical : mappings) {
            if (actor) { for (const auto& mapping : logical) use(mapping); }
            else use(logical);
        }
    }
    if (edited("channels") || edited("speech")) { include("channels"); include("speech"); }
    if (edited(clips) && before.contains(clips) && before.at(clips).is_object()) {
        for (const auto& entry : before.at(clips).items()) if (!mappings.contains(entry.key())) {
            include("movement"); include("speech"); include("channels");
            break;
        }
    }
    return checkDefinition(owner,path,part).has_value();
}
}
DefinitionEdit::DefinitionEdit(const Session& s,std::shared_ptr<Document> d)
    : doc(std::move(d)),path(doc->path),revision(s.revision()),root(roomSource(doc->text)) {}
Status DefinitionEdit::commit(Session& owner,const std::map<std::string,Json>& related) const
{
    if (revision!=owner.revision() || doc->path!=path || !owner.documents().contains(path) ||
        owner.documents().at(path)!=doc || !doc->model.supported || doc->missing || doc->conflict || !root.is_object())
        return reject("Resource changed. Refresh and retry.");
    const auto previous=roomSource(doc->text);
    if (const auto id=stringAt(root,"id"); namesEntity(classify(path),"/id") && !id.empty() && id!=stringAt(previous,"id"))
        if (auto problem=entityNameProblem(id); !problem.empty()) return reject(problem);
    if (auto result=checkDefinition(owner,path,root); !result) {
        if (checkDefinition(owner,path,previous) || !validRepair(owner,path,previous,root)) return result;
    }
    auto edited=editedSource(*doc,root);
    if (!edited) return std::unexpected(edited.error());
    if (related.empty()) return owner.edit(path,std::move(*edited));
    std::map<std::string,std::string> changes{{path,*edited}};
    for (const auto& [file,value] : related) {
        Document snapshot;
        snapshot.path=file;
        snapshot.text=owner.source(file);
        snapshot.model=owner.model(file);
        auto result=editedSource(snapshot,value);
        if (!result) return std::unexpected(result.error());
        changes[file]=std::move(*result);
    }
    return owner.editTogether(changes);
}

Status DefinitionEdit::rename(Session& owner,const std::string& target,const std::string& name,bool duplicate)
{
    if (!target.starts_with("/") || !root.contains(Ptr(target)) || ((!name.empty() || duplicate) && !isValidIdentifier(name)))
        return reject("Choose an existing entry and a valid identifier.");
    const auto section=target.substr(1,target.find('/',1)-1);
    const bool alias=section=="animation_resources",logical=section=="animations";
    auto& list=root[section];
    std::string old;
    if (alias || logical) {
        old=target.substr(section.size()+2);
        if (!list.is_object() || !list.contains(old) || list.contains(name)) return reject("Invalid or duplicate mapping.");
        if (!name.empty()) list[name]=list.at(old);
        if (!duplicate) list.erase(old);
    } else {
        if ((section!="fonts" && section!="audio" && section!="cursors") || !list.is_array() ||
            !target.ends_with("/id") || !root.at(Ptr(target)).is_string()) return reject("Select a declaration.");
        old=root.at(Ptr(target)).get<std::string>();
        if (old.empty()) return reject("Repair the identifier first.");
        for (const auto& entry : list) if (stringAt(entry,"id")==name && !name.empty()) return reject("Duplicate identifier.");
        auto it=std::ranges::find_if(list,[&](const auto& e){return stringAt(e,"id")==old;});
        if (it==list.end() || std::ranges::count_if(list,[&](const auto& e){return stringAt(e,"id")==old;})!=1)
            return reject("Repair duplicate identifiers before editing this declaration.");
        if (name.empty()) list.erase(it);
        else if (duplicate) { auto copy=*it; copy["id"]=name; list.push_back(copy); }
        else (*it)["id"]=name;
    }
    if (duplicate) return commit(owner);
    bool used=false;
    if (alias && root.contains("animations")) for (auto& mapping : root["animations"]) {
        replace(mapping,"resource",old,name,used);
        if (mapping.is_object()) for (auto& part : mapping) replace(part,"resource",old,name,used);
    }
    if (logical) {
        replace(root,"default_animation",old,name,used);
        if (root.contains("movement")) for (auto key : {"walk_animation","idle_animation"})
            replace(root["movement"],key,old,name,used);
        if (root.contains("speech")) replace(root["speech"],"animation",old,name,used);
    }
    if (section=="cursors") replace(root,"default_cursor",old,name,used);
    if (section=="fonts" && root.contains("speech")) replace(root["speech"],"font",old,name,used);
    std::map<std::string,Json> changes;
    for (const auto& [file,entry] : owner.index()) {
        if (file==path || (!visualDocument(entry.kind) && entry.kind!=Kind::Actor && entry.kind!=Kind::Item)) continue;
        if (section!="fonts" && !(logical && classify(path)==Kind::Actor && entry.kind==Kind::Room)) continue;
        auto data=roomSource(owner.source(file));
        bool changed=false;
        if (logical && data.contains("actors")) for (auto& a : data["actors"])
            if (stringAt(a,"actor")==path) replace(a,"animation",old,name,changed);
        if (section=="fonts") {
            if (data.contains("speech")) replace(data["speech"],"font",old,name,changed);
            if (data.contains("objects")) for (auto& o : data["objects"])
                for (auto key : {"text","speech"}) if (o.contains(key)) replace(o[key],"font",old,name,changed);
        }
        if (changed) { used=true; changes.emplace(file,std::move(data)); }
    }
    if (used && name.empty()) return reject("Still referenced. Choose a replacement in the referring settings first.");
    return commit(owner,changes);
}
std::string behaviourName(Kind kind,const std::string& object)
{
    if (!object.empty()) return "object "+object;
    if (kind==Kind::Room) return "room";
    if (kind==Kind::Actor) return "actor";
    if (kind==Kind::Item) return "item";
    return kind==Kind::Interface ? "interface" : "";
}
std::optional<std::size_t> behaviourIndex(const ScriptInfo& info,Kind kind,const std::string& object)
{
    for (std::size_t i=0;i<info.outline.size();++i) {
        const auto& symbol=info.outline[i];
        if (symbol.parent<0 && symbol.kind==(object.empty() ? "behaviour" : "object") &&
            symbol.name==(object.empty() ? behaviourName(kind,object) : object)) return i;
    }
    return {};
}
Status DefinitionEdit::script(Session& owner,const std::string& file,const std::string& object,const std::string& handler) const
{
    const auto kind=classify(path);
    const auto label=behaviourName(kind,object);
    if (revision!=owner.revision() || doc->path!=path || !owner.documents().contains(path) || owner.documents().at(path)!=doc || doc->missing || doc->conflict || !doc->model.supported ||
        classify(file)!=Kind::Script || label.empty() || (!object.empty() && !isValidIdentifier(object)) ||
        !isValidIdentifier(handler)) return reject("Choose a valid script, resource and handler name.");
    auto next=root;
    auto existing=stringAt(root,"script");
    if (!existing.empty() && existing!=file) return reject("The script reference changed.");
    next["script"]=file;
    auto source=owner.source(file);
    if (behaviourIndex(inspectScript(file,source),kind,object)) return reject("This behaviour already exists.");
    const std::string line=source.contains("\r\n") ? "\r\n" : "\n";
    std::string indent="\t";
    auto space=source.find("\n ");
    if (space!=source.npos && source.find("\n\t")==source.npos) {
        auto end=source.find_first_not_of(' ',space+1);
        if (end!=source.npos && end-space<=17) indent=source.substr(space+1,end-space-1);
    }
    if (!source.empty()) source+=line+line;
    source+=label+":"+line+indent+"func "+handler+"():"+line+indent+indent+"return"+line;
    script::SourceFile input(file,source);
    script::Diagnostics log;
    auto tokens=script::tokenize(input,log);
    auto unit=script::parse(tokens,log);
    if (!unit || log.hasErrors()) return reject("Repair the script syntax and check the new handler name.");
    auto updated=editedSource(*doc,next);
    if (!updated) return std::unexpected(updated.error());
    if (owner.index().contains(file)) return owner.editTogether({{path,*updated},{file,source}});
    return owner.editTogether({{path,*updated}},{{file,source}});
}

Scene DefinitionView::read(const Session& owner,const std::string& path) const
{
    const auto kind=classify(path);
    auto root=roomSource(owner.source(path));
    Scene scene;
    scene.revision=sourceRevision(owner.source(path));
    auto env=environment(owner,Json::object());
    scene.size={float(env.screen.width),float(env.screen.height)};
    auto center=scene.size*.5f;
    PreviewResources resources(owner,true);
    auto& e=scene.elements.emplace_back();
    e.pointer="@definition";
    e.collection="/objects";
    e.id=stringAt(root,"id");
    e.placement.position=center;
    auto issue=[&](std::string message){e.placeholder=true;e.note=std::move(message);};
    auto image=[&](const std::string& file) {
        e.artwork=file;
        e.form=Form::Sprite;
        auto it=owner.index().find(file);
        if (it==owner.index().end() || it->second.dimensions.isEmpty() || !it->second.issue.empty()) {
            issue("Missing or unreadable image: "+file);
            return;
        }
        auto dims=it->second.dimensions;
        e.size={float(dims.width),float(dims.height)};
        e.placement.pivot=e.size*.5f;
    };
    auto play=[&](const Json& config) {
        e.form=Form::Animated;
        Json entry={{"id","preview"},{"position",{0,0}}};
        for (auto k : {"animation_resources","animations","channels","default_animation"})
            if (config.contains(k)) entry[k]=config.at(k);
        if (auto result=resources.resolve(e,entry); !result) issue(result.error().message);
    };
    auto text=[&](Element& target,const Json& style) {
        target.form=Form::Text;
        target.collection="/objects";
        Json entry={{"id","preview_text"},{"position",{0,0}},{"text",style}};
        if (auto result=resources.resolve(target,entry); !result) {
            target.placeholder=true;
            target.note=result.error().message;
        }
    };
    auto fontSample=[&](const std::string& id) {
        text(e,{{"value",sample},{"font",id},{"color",colour},{"outline_color",outline},
                {"outline_width",width},{"horizontal_alignment","center"},{"vertical_alignment","middle"},
                {"max_width",scene.size.x*.9f}});
    };
    if (kind==Kind::Actor) {
        e.form=Form::Actor;
        e.collection="/actors";
        readFeatures(e,root);
        PreviewResources actors(owner);
        Json placement={{"actor",path},{"id","preview"},{"position",{0,0}}};
        if (auto result=actors.resolve(e,placement); !result) issue(result.error().message);
        if (!facing.empty() && !e.placeholder) {
            if (auto result=channelAction(e,"","",facing,false); !result) issue(result.error().message);
        }
        e.features->hit.inherited=false;
        e.features->speech.inherited=false;
        e.features->approach.inherited=false;
    } else if (kind==Kind::Item) {
        auto body=owner.source(path);
        auto def=adventure::decodeItemDefinition(std::as_bytes(std::span(body)),path);
        if (!def) issue(def.error().message);
        else {
            e.placement.scale=def->scale;
            if (def->sprite) {
                image(def->sprite->string());
                if (def->hotspot) e.placement.pivot=*def->hotspot;
            } else play(root);
        }
        readFeatures(e,root);
    } else if (!raw.empty()) {
        if (classify(raw)==Kind::Image) {
            image(raw);
            scene.size=e.size;
            e.placement.position=e.placement.pivot;
        } else if (classify(raw)==Kind::Font) {
            // Bind an undeclared file only in this preview's font table.
            resources.fonts.insert_or_assign("preview_font",std::pair{raw,24});
            fontSample("preview_font");
        } else scene.elements.clear();
        return scene;
    } else if (!node.empty() && root.contains(Ptr(node))) {
        const auto& record=root.at(Ptr(node).parent_pointer());
        e.id=stringAt(record,"id");
        if (node.starts_with("/fonts/")) {
            fontSample(e.id);
        } else if (node.starts_with("/cursors/")) {
            if (record.contains("animation")) {
                play({{"animation_resources",{{"main",stringAt(record,"animation")}}},
                      {"animations",{{"preview",{{"resource","main"},{"clip",stringAt(record,"clip")}}}}},
                      {"default_animation","preview"}});
            } else {
                image(stringAt(record,"image"));
                if (record.contains("hotspot")) {
                    json::Decoder d(path);
                    if (!d.readPoint(record.at("hotspot"),"hotspot",e.placement.pivot)) issue("Repair the cursor hotspot.");
                }
            }
        } else { scene.elements.clear(); return scene; }
    } else { scene.elements.clear(); return scene; }
    if (native) e.placement.scale={1,1};
    if (cursor) e.placement.position=env.snap ? Vec2{std::round(pointer.x),std::round(pointer.y)} : pointer;
    if (speaking && (kind==Kind::Actor || kind==Kind::Item)) {
        // Decode just the game's speech dependencies. An unfinished room or
        // cursor declaration must not disable the speaker preview.
        const auto game=roomSource(owner.source(owner.project().game));
        auto input=gameFragment();
        for (auto key : {"fonts","speech"}) if (game.contains(key)) input[key]=game.at(key);
        const auto source=input.dump();
        auto settings=adventure::decodeGameResource(std::as_bytes(std::span(source)),owner.project().game);
        if (!settings) {
            scene.previewWarnings.push_back(settings.error().message);
            return scene;
        }
        const auto& defaults=settings->speech;
        room::SpeechStyle style;
        if (root.contains("speech") && !root.at("speech").is_null()) {
            const auto& speech=root.at("speech");
            if (auto result=room::readSpeechStyle(json::Decoder(path),speech,"speech",kind==Kind::Actor,style); !result) {
                scene.previewWarnings.push_back(result.error().message);
                return scene;
            }
            if (style.animation) {
                if (auto s=channelAction(e,style.channel.value_or("base"),*style.animation,"",false); !s)
                    scene.previewWarnings.push_back(s.error().message);
            }
        }
        const auto at=speechAnchor(e);
        auto& caption=scene.elements.emplace_back();
        caption.pointer="@speech";
        caption.placement.position=at;
        auto font=style.font.value_or(defaults.font.value_or(settings->fonts.empty()?"":settings->fonts.front().id));
        text(caption,{{"value",sample},{"font",font},{"horizontal_alignment","center"},{"vertical_alignment","bottom"}});
        if (caption.appearance && caption.appearance->text) {
            auto& line=*caption.appearance->text;
            line.color=style.color.value_or(defaults.color);
            line.outlineColor=style.outlineColor.value_or(defaults.outlineColor);
            line.outlineWidth=style.outlineWidth.value_or(defaults.outlineWidth);
            line.maxWidth=std::min(defaults.maxWidth,std::max(scene.size.x-2.f*defaults.margin,1.f));
        }
    }
    return scene;
}
}

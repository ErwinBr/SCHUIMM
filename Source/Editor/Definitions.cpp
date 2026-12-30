#include "Editor/Definitions.h"
#include "Room/ActorResourceLoader.h"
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
// The decoder returns its first error. Repairing a broken alias can expose
// another unrelated error. Check the replacement and every clip using it.
bool repairedReferences(const Session& owner,const Json& before,const Json& after)
{
    constexpr auto refs="animation_resources";
    if (!after.contains(refs) || !after.at(refs).is_object() || !before.contains(refs) ||
        !before.at(refs).is_object() || after.at(refs)==before.at(refs)) return false;
    auto restored=after;
    restored[refs]=before.at(refs);
    if (restored!=before) return false;
    for (const auto& member : before.at(refs).items())
        if (!after.at(refs).contains(member.key())) return false;
    PreviewResources preview(owner);
    if (!preview.library) return false;
    for (const auto& [alias,value] : after.at(refs).items()) {
        if (before.at(refs).contains(alias) && before.at(refs).at(alias)==value) continue;
        if (!isValidIdentifier(alias) || !value.is_string()) return false;
        auto file=AssetPath::parse(value.get<std::string>());
        if (!file) return false;
        auto animation=preview.library->loadAnimation(*file);
        if (!animation) return false;
        auto compatible=[&](const Json& mapping) {
            return stringAt(mapping,"resource")!=alias || (*animation)->findClip(stringAt(mapping,"clip")).has_value();
        };
        if (after.contains("animations")) for (const auto& logical : after.at("animations")) {
            if (!compatible(logical)) return false;
            if (logical.is_object()) for (const auto& mapping : logical) if (!compatible(mapping)) return false;
        }
    }
    return true;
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
    if (auto result=checkDefinition(owner,path,root); !result) {
        auto before=checkDefinition(owner,path,previous);
        if (before) return result;
        const bool changedAlias=previous.contains("animation_resources") && root.contains("animation_resources") &&
            root.at("animation_resources")!=previous.at("animation_resources") &&
            previous.contains("animations") && root.contains("animations") && root.at("animations")==previous.at("animations");
        if ((changedAlias || before.error().message!=result.error().message) &&
            !repairedReferences(owner,previous,root)) return result;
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
    return owner.editTogether({{path,*updated}},file,source);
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
            e.form=Form::Text;
            e.appearance=std::make_shared<Appearance>();
            e.appearance->font=raw;
            e.appearance->pixels=24;
            auto& t=e.appearance->text.emplace();
            t.value=sample;
        } else scene.elements.clear();
        return scene;
    } else if (!node.empty() && root.contains(Ptr(node))) {
        const auto& record=root.at(Ptr(node).parent_pointer());
        e.id=stringAt(record,"id");
        if (node.starts_with("/fonts/")) {
            text(e,{{"value",sample},{"font",e.id},{"color",colour},{"outline_color",outline},
                {"outline_width",width},{"horizontal_alignment","center"},{"vertical_alignment","middle"},
                {"max_width",scene.size.x*.9f}});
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
        auto game=roomSource(owner.source(owner.project().game));
        Json style={{"value",sample},{"horizontal_alignment","center"},{"vertical_alignment","bottom"}};
        if (game.contains("speech")) for (auto key : {"font","color","outline_color","outline_width","max_width"})
            if (game.at("speech").contains(key)) style[key]=game.at("speech").at(key);
        if (root.contains("speech")) {
            const auto& speech=root.at("speech");
            for (auto key : {"font","color","outline_color","outline_width"})
                if (speech.contains(key)) style[key]=speech.at(key);
            if (kind==Kind::Actor && !stringAt(speech,"animation").empty()) {
                auto channel=stringAt(speech,"channel");
                if (auto s=channelAction(e,channel.empty()?"base":channel,stringAt(speech,"animation"),"",false); !s)
                    scene.previewWarnings.push_back(s.error().message);
            }
        }
        const auto at=speechAnchor(e);
        auto& caption=scene.elements.emplace_back();
        caption.pointer="@speech";
        caption.placement.position=at;
        text(caption,style);
    }
    return scene;
}
}

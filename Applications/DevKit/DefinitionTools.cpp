#include "VisualPanel.h"
#include "Properties.h"
#include "Room/Facing.h"
#include <wx/choicdlg.h>
#include <wx/colordlg.h>
#include <wx/numdlg.h>
#include <algorithm>
#include <cmath>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
using json::Json;
using Ptr=Json::json_pointer;
namespace {
using Options=std::vector<std::string>;
Options keys(const Json& root,const std::string& field)
{
    Options out;
    if (root.contains(field) && root.at(field).is_object())
        for (auto it=root.at(field).begin();it!=root.at(field).end();++it) out.push_back(it.key());
    return out;
}
Options facings()
{
    Options result;
    for (auto f : room::allFacings) result.emplace_back(room::facingName(f));
    return result;
}
void warn(wxWindow* w,const std::string& message)
{
    wxMessageBox(text(message),"Resource settings",wxOK|wxICON_WARNING,w);
}
bool agree(wxWindow* w,const wxString& message)
{
    return wxMessageBox(message,"Resource settings",wxYES_NO|wxNO_DEFAULT,w)==wxYES;
}
std::string pick(wxWindow* w,const wxString& label,Options options)
{
    if (options.empty()) { warn(w,"No compatible choices for "+utf8(label)+"."); return {}; }
    return pickResource(w,options,label).value_or("");
}
std::string ask(wxWindow* w,const wxString& label,const std::string& initial={})
{
    return utf8(wxGetTextFromUser(label,"Resource settings",text(initial),w));
}
std::string sampleText(wxWindow* w,const std::string& current)
{
    wxTextEntryDialog dialog(w,"Temporary preview text","Sample text",text(current),wxOK|wxCANCEL|wxTE_MULTILINE);
    return dialog.ShowModal()==wxID_OK ? utf8(dialog.GetValue()) : current;
}
std::string clipFor(wxWindow* w,const Session& owner,const std::string& file)
{
    return pick(w,"Animation clip",keys(roomSource(owner.source(file)),"clips"));
}
}
std::optional<std::string> createDefinition(wxWindow* w,const Session& owner,Kind kind,const std::string& file,const std::string& id)
{
    auto root=roomSource(initialSource(kind,id));
    if (kind==Kind::Room) {
        auto width=wxGetNumberFromUser("Room width","Pixels","New Room",640,1,room::maxRoomSize,w);
        if (width<1) return {};
        auto height=wxGetNumberFromUser("Room height","Pixels","New Room",360,1,room::maxRoomSize,w);
        if (height<1) return {};
        root["size"]={{"width",width},{"height",height}};
    } else if (kind==Kind::Actor || kind==Kind::Item) {
        bool actor=kind==Kind::Actor;
        auto type=pick(w,"Initial appearance",actor ? Options{"Animation","Rig"} : Options{"Image","Animation"});
        if (type.empty()) return {};
        const bool rig=type=="Rig";
        auto options=owner.choices(rig ? Kind::Rig : type=="Image" ? Kind::Image : Kind::Animation);
        if (options.empty() || (rig && owner.choices(Kind::Clip).empty())) {
            if (!agree(w,"Required artwork is missing. Create an unfinished resource to repair later?")) return {};
            if (rig) { root.erase("animation_resources"); root["rig"]=""; }
            if (type=="Animation") {root.erase("sprite");root["animation_resources"]=Json::object();root["animations"]=Json::object();}
            if (actor) root["default_facing"]="south";
            return root.dump(2)+"\n";
        }
        auto asset=pick(w,"Initial artwork",options);
        if (asset.empty()) return {};
        if (type=="Image") root["sprite"]=asset;
        else {
            root.erase("sprite");
            auto clip=rig ? pick(w,"Keyframe clip",owner.choices(Kind::Clip)) : clipFor(w,owner,asset);
            if (clip.empty()) return {};
            auto logical=ask(w,"Logical animation name",rig ? "" : clip);
            if (!isValidIdentifier(logical)) { warn(w,"Enter a valid animation name."); return {}; }
            Json mapping={{"clip",clip}};
            if (rig) {root.erase("animation_resources");root["rig"]=asset;}
            else {root["animation_resources"]={{"main",asset}};mapping["resource"]="main";}
            root["animations"][logical]=actor ? Json{{"any",mapping}} : mapping;
            root["default_animation"]=logical;
            if (actor) root["default_facing"]="south";
        }
        if (auto result=checkDefinition(owner,file,root); !result) { warn(w,result.error().message);return {}; }
    }
    if (!owner.choices(Kind::Script).empty() && agree(w,"Associate an existing script?")) {
        auto script=pick(w,"Script",owner.choices(Kind::Script));
        if (script.empty()) return {};
        root["script"]=script;
    }
    return root.dump(2)+"\n";
}
void VisualPanel::saveDefinition(Status result)
{
    if (!result) { warn(this,result.error().message); return; }
    owner_.validate();
    sync(readOnly_);
    ++generation_;
    changed_();
    picked_();
}
void VisualPanel::inspectMedia(const std::string& path)
{
    if (classify(doc_->path)!=Kind::Game) return;
    cancel();
    subject_={};
    subject_.raw=path;
    declarationID_.clear();
    pixelInfo_.clear();
    audio_.reset();
    reloadContext();
}
void VisualPanel::audioSync()
{
    if (!specialised() || suspended_) return;
    std::string file;
    if (classify(subject_.raw)==Kind::Audio) file=subject_.raw;
    if (subject_.node.starts_with("/audio/")) {
        auto root=roomSource(doc_->text);
        auto p=Ptr(subject_.node).parent_pointer();
        if (root.contains(p)) file=stringAt(root.at(p),"file");
    }
    auto found=owner_.index().find(file);
    auto stamp=found!=owner_.index().end() ? found->second.fingerprint : 0;
    if (audio_ && file==audioFile_ && stamp==audioStamp_) return;
    audio_.reset();
    audioFile_=file;
    audioStamp_=stamp;
    if (file.empty()) return;
    if (found==owner_.index().end() || found->second.kind!=Kind::Audio) {
        scene_.previewWarnings.push_back("Missing recording: "+file);
        return;
    }
    audio_=std::make_unique<RecordingPreview>(owner_.project(),file,stamp);
    poll_.Start(60);
}
void VisualPanel::hotspot(Vec2 point)
{
    DefinitionEdit edit(owner_,doc_);
    if (classify(doc_->path)==Kind::Item && edit.root.contains("sprite")) edit.root["hotspot"]={point.x,point.y};
    else if (subject_.node.starts_with("/cursors/") && edit.root.contains(Ptr(subject_.node))) {
        auto& cursor=edit.root.at(Ptr(subject_.node).parent_pointer());
        if (!cursor.contains("image")) return;
        cursor["hotspot"]={int(point.x),int(point.y)};
    } else return;
    saveDefinition(edit.commit(owner_));
}
Status VisualPanel::saveLocalShape(const Shape& shape)
{
    DefinitionEdit edit(owner_,doc_);
    auto& root=edit.root;
    if (shape.malformed || readOnly_) return makeError(ErrorCode::InvalidState,"Repair this shape first.");
    if (shape.kind==ShapeKind::Hit) root["hit_area"]=shape.encode();
    else if (shape.kind==ShapeKind::Approach) {
        auto f=subject_.facing.empty()?stringAt(root,"default_facing"):subject_.facing;
        if (root.contains("interaction") && !root.at("interaction").is_object()) return makeError(ErrorCode::InvalidData,"Repair interaction first.");
        root["interaction"][f]=shape.encode();
    } else if (shape.kind==ShapeKind::Speech) {
        if (root.contains("speech") && !root.at("speech").is_object()) return makeError(ErrorCode::InvalidData,"Repair speech first.");
        if (!shape.points.empty()) root["speech"]["offset"]=shape.encode().at("offset");
        else if (root.contains("speech")) root["speech"].erase("offset");
    } else return makeError(ErrorCode::InvalidArgument,"Unsupported geometry.");
    return edit.commit(owner_);
}

void VisualPanel::definitionCommands(Commands& out)
{
    const auto kind=classify(doc_->path);
    const auto node=subject_.node;
    const bool actor=kind==Kind::Actor,game=kind==Kind::Game;
    const bool cursor=node.starts_with("/cursors/"),font=node.starts_with("/fonts/") || classify(subject_.raw)==Kind::Font;
    const bool animation=node.starts_with("/animations/"),alias=node.starts_with("/animation_resources/");
    const bool declared=game && node.ends_with("/id");
    const auto key=node.substr(node.rfind('/')+1);
    const auto root=roomSource(doc_->text);
    auto add=[&](const wxString& label,std::function<void()> run,bool write=false) {
        out.push_back({label,std::move(run),!write || !readOnly_,write ? "Definition":"Preview",true});
    };
    auto open=[&](const std::string& file) {
        if (!file.empty()) add("Open Asset",[this,file]{if (openAsset) openAsset(file);});
    };
    if (declared && root.contains(Ptr(node))) {
        auto& entry=root.at(Ptr(node).parent_pointer());
        if (cursor) {
            open(stringAt(entry,entry.contains("animation")?"animation":"image"));
            add("Set as Default",[this,node] {
                DefinitionEdit edit(owner_,doc_);
                if (!edit.root.contains(Ptr(node))) return;
                edit.root["default_cursor"]=edit.root.at(Ptr(node));
                saveDefinition(edit.commit(owner_));
            },true);
        } else open(stringAt(entry,"file"));
    }
    if ((declared || animation || alias) && root.contains(Ptr(node))) {
        for (int action : {0,1,2}) add(action==0?"Rename...":action==1?"Duplicate...":"Remove...",[this,action,node,declared,key] {
            DefinitionEdit edit(owner_,doc_);
            if (!edit.root.contains(Ptr(node))) return;
            if (declared && !edit.root.at(Ptr(node)).is_string()) return;
            auto current=declared ? edit.root.at(Ptr(node)).get<std::string>() : key;
            auto name=action==2 ? "" : ask(this,"New identifier",current+(action==1?"_copy":""));
            if (action!=2 && (name.empty() || name==current)) return;
            if (action!=1 && !agree(this,text("Change "+current+"? Known structured references will be updated or protected. Check script references manually."))) return;
            auto result=edit.rename(owner_,node,name,action==1);
            if (result) {
                declarationID_.clear();
                if (action==2) subject_.node=declared ? "" : node.substr(0,node.rfind('/'));
                else if (!declared) subject_.node=node.substr(0,node.rfind('/')+1)+name;
                else if (action==1) {
                    auto group=node.substr(1,node.find('/',1)-1);
                    subject_.node="/"+group+"/"+std::to_string(edit.root.at(group).size()-1)+"/id";
                }
            }
            saveDefinition(result);
        },true);
    }
    if (audio_) {
        add("Play",[this]{if(audio_) audio_->request=RecordingPreview::Play;});
        add("Pause / Resume",[this]{if(audio_) audio_->request=audio_->request==RecordingPreview::Pause ? RecordingPreview::Play : RecordingPreview::Pause;});
        add("Stop",[this]{if(audio_) audio_->request=RecordingPreview::Stop;});
        add("Volume...",[this] {
            if (!audio_) return;
            auto level=wxGetNumberFromUser("Preview volume","Percent","Audio",audio_->volume,0,100,this);
            if (audio_ && level>=0) audio_->volume=int(level);
        });
        return;
    }
    if (font || (!game && node=="/speech")) {
        add("Sample Text...",[this] {
            subject_.sample=sampleText(this,subject_.sample);
            subject_.speaking=true;
            reloadContext();
            if (classify(doc_->path)==Kind::Actor && !playing_) playback();
        });
        if (font) {
            add("Background",[this]{subject_.contrast=!subject_.contrast;});
            add("Text Colour...",[this] {
                auto c=wxGetColourFromUser(this,wxColour(text(subject_.colour)));
                if (c.IsOk()) { subject_.colour=utf8(c.GetAsString(wxC2S_HTML_SYNTAX)); reloadContext(); }
            });
            add("Outline...",[this] {
                auto n=wxGetNumberFromUser("Sample outline","Pixels","Font",subject_.width,0,8,this);
                if (n>=0) {subject_.width=int(n);reloadContext();}
            });
        } else if (subject_.speaking) add("Clear Sample",[this]{subject_.speaking=false;reloadContext();});
    }
    if (game && !cursor) return;
    const bool rig=root.contains("rig");
    if (node.empty() && !game) {
        if (rig) open(stringAt(root,"rig"));
        if (root.contains("sprite")) open(stringAt(root,"sprite"));
        auto script=stringAt(root,"script");
        if (!script.empty()) add("Open Script",[this,script]{if (openAsset) openAsset(script);});
        add("Behaviour...",[this]{if (behaviour) behaviour("");});
        add(subject_.native?"Use Default Scale":"Native Scale",[this]{subject_.native=!subject_.native;reloadContext();});
    }
    if (cursor || (kind==Kind::Item && node.empty())) {
        add(subject_.cursor?"End Cursor Preview":"Preview as Cursor",[this] {
            subject_.cursor=!subject_.cursor;
            subject_.native=false;
            subject_.pointer=scene_.size*.5f;
            reloadContext();
        });
        if (root.contains("sprite")) add("Centre Hotspot",[this]{
            DefinitionEdit edit(owner_,doc_);
            edit.root.erase("hotspot");
            saveDefinition(edit.commit(owner_));
        },true);
    }
    if (alias && root.contains(Ptr(node)) && root.at(Ptr(node)).is_string()) open(root.at(Ptr(node)).get<std::string>());
    if (node=="/animation_resources" || alias) {
        add("Add Reference...",[this] {
            DefinitionEdit edit(owner_,doc_);
            auto id=ask(this,"Resource alias");
            if (id.empty()) return;
            auto& refs=edit.root["animation_resources"];
            if (!isValidIdentifier(id) || !refs.is_object() || refs.contains(id)) return warn(this,"Choose a unique alias.");
            auto file=pick(this,"Animation resource",owner_.choices(Kind::Animation));
            if (file.empty()) return;
            refs[id]=file;
            saveDefinition(edit.commit(owner_));
        },true);
    }
    if (node=="/animations" || animation) {
        add(animation?"Map Clip...":"Add Animation...",[this,actor,animation,node,key,rig] {
            DefinitionEdit edit(owner_,doc_);
            auto& body=edit.root;
            auto name=animation?key:ask(this,"Logical animation name");
            auto& list=body["animations"];
            if (name.empty()) return;
            if (!isValidIdentifier(name) || !list.is_object() || animation!=list.contains(name))
                return warn(this,"Choose a unique animation name.");
            auto& entry=list[name];
            if (entry.is_null()) entry=Json::object();
            if (!entry.is_object()) return warn(this,"Repair the mapping first.");
            std::string direction;
            if (actor) {
                auto options=facings();
                options.insert(options.begin(),"any");
                direction=pick(this,"Direction",options);
                if (direction.empty()) return;
                if (animation && (entry.contains("any")!=(direction=="any"))) {
                    if (!agree(this,"Replace existing direction mappings with this mapping?")) return;
                    for (auto& f : options) entry.erase(f);
                    entry.erase("fallback");
                }
            }
            Json mapping=Json::object();
            if (rig) {
                auto clip=pick(this,"Rig clip",owner_.choices(Kind::Clip));
                if (clip.empty()) return;
                mapping["clip"]=clip;
            } else {
                auto resource=pick(this,"Animation resource alias",keys(body,"animation_resources"));
                if (resource.empty()) return;
                auto clip=clipFor(this,owner_,stringAt(body.at("animation_resources"),resource));
                if (clip.empty()) return;
                mapping={{"resource",resource},{"clip",clip}};
            }
            if (actor && agree(this,"Mirror this mapping horizontally?")) mapping["flip_x"]=true;
            if (actor) entry[direction]=mapping;
            else entry.update(mapping);
            if (!body.contains("default_animation")) body["default_animation"]=name;
            auto result=edit.commit(owner_);
            if (result) subject_.node="/animations/"+name;
            saveDefinition(result);
        },true);
        if (actor && animation && root.contains(Ptr(node))) {
            const auto& entry=root.at(Ptr(node));
            if (!entry.contains("any")) add("Remove Direction...",[this,node] {
                DefinitionEdit edit(owner_,doc_);
                if (!edit.root.contains(Ptr(node))) return;
                auto& map=edit.root.at(Ptr(node));
                auto allowed=facings();
                std::erase_if(allowed,[&](const auto& f){return !map.contains(f);});
                auto dir=pick(this,"Remove direction",allowed);
                if (!dir.empty()) {map.erase(dir);saveDefinition(edit.commit(owner_));}
            },true);
            if (rig) add("Open Clip...",[this,node] {
                auto data=roomSource(doc_->text);
                if (!data.contains(Ptr(node))) return;
                Options clips;
                for (auto& part : data.at(Ptr(node))) if (!stringAt(part,"clip").empty()) clips.push_back(stringAt(part,"clip"));
                auto file=pick(this,"Referenced clip",clips);
                if (!file.empty() && openAsset) openAsset(file);
            });
        }
    }
    if (node=="/movement") {
        const bool present=root.contains("movement");
        add(present?"Remove Movement...":"Enable Movement...",[this,present] {
            DefinitionEdit edit(owner_,doc_);
            if (present) { if (!agree(this,"Remove movement settings?")) return; edit.root.erase("movement"); }
            else {
                auto options=keys(edit.root,"animations");
                auto walk=pick(this,"Walking animation",options);
                if (walk.empty()) return;
                auto idle=pick(this,"Animation on arrival",options);
                if (idle.empty()) return;
                edit.root["movement"]={{"speed",60},{"walk_animation",walk},{"idle_animation",idle}};
            }
            saveDefinition(edit.commit(owner_));
        },true);
        if (present) for (bool walk : {true,false}) add(walk?"Preview Walk":"Preview Arrival",[this,walk] {
            auto data=roomSource(doc_->text);
            if (!data.contains("movement") || scene_.elements.empty()) return;
            auto result=channelAction(scene_.elements.front(),"base",stringAt(data.at("movement"),walk?"walk_animation":"idle_animation"),"",false);
            if (!result) warn(this,result.error().message);
            else if (!playing_) playback();
        });
    }
    if (node=="/hit_area") {
        add("Draw Rectangle",[this]{beginShape(ShapeKind::Hit,true,true);},true);
        add("Draw Polygon",[this]{beginShape(ShapeKind::Hit,false,true);},true);
        if (root.contains("hit_area")) {
            add("Edit Hit Area",[this]{beginShape(ShapeKind::Hit,false,false);},true);
            add("Remove Hit Area...",[this] {
                if (!agree(this,"Remove the custom hit area?")) return;
                DefinitionEdit edit(owner_,doc_);
                edit.root.erase("hit_area");
                saveDefinition(edit.commit(owner_));
            },true);
        }
    }
    if (node=="/interaction" || node=="/speech") {
        add("Move Offset",[this,node]{beginShape(node=="/speech"?ShapeKind::Speech:ShapeKind::Approach,false,false);},true);
        add("Reset Override...",[this,node] {
            if (!agree(this,"Remove this override and use the runtime defaults?")) return;
            DefinitionEdit edit(owner_,doc_);
            if (node=="/speech") edit.root.erase("speech");
            else if (edit.root.contains("interaction") && edit.root.at("interaction").is_object())
                edit.root["interaction"].erase(subject_.facing.empty()?stringAt(edit.root,"default_facing"):subject_.facing);
            saveDefinition(edit.commit(owner_));
        },true);
    }
    if (scene_.elements.empty()) return;
    const auto& e=scene_.elements.front();
    if (!e.appearance || !e.appearance->player) return;
    if (actor) add("Face...",[this] {
        auto facing=pick(this,"Preview facing",facings());
        if (facing.empty() || scene_.elements.empty()) return;
        auto result=channelAction(scene_.elements.front(),"","",facing,false);
        if (!result) return warn(this,result.error().message);
        subject_.facing=facing;
        ++generation_;
        picked_();
    });
    add(playing_?"Pause":"Play",[this]{playback();});
    if (game) return;
    for (int op : {0,1,2}) add(op==0?"Start...":op==1?"Restart...":"Stop...",[this,op,animation,key] {
        auto data=roomSource(doc_->text);
        Options options{"base"};
        if (data.contains("channels")) for (auto& ch : data.at("channels")) if (ch.is_string()) options.push_back(ch.get<std::string>());
        auto channel=options.size()==1 ? options.front() : pick(this,"Playback channel",options);
        if (channel.empty()) return;
        std::string name;
        if (op==0) {
            name=animation ? key : pick(this,"Logical animation",keys(data,"animations"));
            if (name.empty()) return;
        }
        if (scene_.elements.empty()) return;
        auto result=channelAction(scene_.elements.front(),channel,name,"",op==2);
        if (!result) warn(this,result.error().message);
        else if (!playing_) playback();
    });
    add("Speed...",[this] {
        auto n=wxGetNumberFromUser("Playback rate","Percent","Preview",long(subject_.rate*100),1,800,this);
        if (n>0) subject_.rate=double(n)/100;
    });
}
} // namespace kit

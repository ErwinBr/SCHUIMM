#include "Editor/Animations.h"
#include "Animation/AnimationResourceLoader.h"
#include <algorithm>
#include <charconv>
#include <numeric>

namespace schuimm::editor::visual {
using json::Json;
using namespace values;
namespace {
constexpr int maxHold=int(animation::maxClipLength);
constexpr int maxExposures=int(animation::maxFramesPerClip);
std::string at(const std::string& parent,const std::string& name) { return parent+"/"+pointerToken(name); }
std::string at(const std::string& parent,std::size_t index) { return parent+"/"+std::to_string(index); }
std::string count(std::size_t n) { return std::to_string(n); }
std::vector<int> numbered(std::size_t size)
{
    std::vector<int> out(size);
    std::iota(out.begin(),out.end(),0);
    return out;
}

// Reads the document and checks every property on its own, with the readers of the runtime.
struct Projection { Animation out; }; // Exists before the base that fills it.
struct Projector : Projection, ArtworkProjector {
    Projector(const Session& session,SheetStore& sheets,Trace& log) : ArtworkProjector(session,sheets,log,out.aliases,out.issues,out.malformed) {}

    std::optional<int> whole(const std::string& key,const std::string& scope,const Json& entry,const char* field,int minimum,int maximum)
    {
        const Json* value=member(entry,field);
        int n=0;
        if (!value) add(key,scope,std::string(field)+"=",std::string(field)+": missing required property");
        else if (auto status=reader().readInteger(*value,field,minimum,maximum,n); !status) add(key,scope,field+("="+value->dump()),reason(status.error()));
        else return n;
        unusable(key+"/"+field,value);
        return {};
    }

    void exposure(const Json& entry,Exposure& e)
    {
        auto issue=[&](const std::string& id,std::string message) {
            if (e.defect.empty()) e.defect=message;
            add(e.key,e.key,id,std::move(message));
        };
        if (!entry.is_object()) { issue("frame="+entry.dump(),"An exposure must be an object."); return; }
        const auto before=out.issues.size();
        known(e.key,e.key,entry,{"sheet","sprite","image","source","pivot","hold"});
        if (out.issues.size()>before) e.defect=out.issues[before].message;
        const auto wrong=artwork(entry,e.key,e.key,e);
        if (e.defect.empty()) e.defect=wrong;
        if (const Json* hold=member(entry,"hold")) {
            int n=1;
            if (auto status=reader().readInteger(*hold,"hold",1,maxHold,n); !status) {
                issue("hold="+hold->dump(),reason(status.error()));
                unusable(e.key+"/hold",hold);
                n=1;
            }
            e.hold=std::uint32_t(n);
        }
    }
    // The scope of an event problem is its clip, because events move. Everything that decides whether an
    // event is wrong is in the id, so an event that was good never gets the id of a broken one.
    void events(const Json& clip,ClipView& view)
    {
        const Json* list=member(clip,"events");
        if (!list) return;
        if (!list->is_array()) { add(view.key,view.key,"events="+list->dump(),"events: expected an array."); return; }
        limit(view.key,"events-count",list->size(),animation::maxClipEvents,
              "A clip has at most "+count(animation::maxClipEvents)+" events, found "+count(list->size())+".");
        for (std::size_t i=0;i<list->size();++i) {
            const auto& entry=(*list)[i];
            ClipMark mark;
            mark.key=at(view.key+"/events",i);
            mark.index=int(i);
            const auto before=out.issues.size();
            if (!entry.is_object()) add(mark.key,view.key,"event="+entry.dump(),"An event must be an object.");
            else {
                known(mark.key,view.key,entry,{"frame","event"});
                const Json* name=member(entry,"event");
                std::string error;
                if (!name) error="event: missing required property";
                else if (auto status=reader().readString(*name,"event",mark.name); !status) error=reason(status.error());
                else if (!json::isValidIdentifier(mark.name)) error="Invalid event name '"+mark.name+"'. "+identifierHint;
                else if (mark.name.size()>animation::maxClipEventNameBytes)
                    error="An event name has at most "+count(animation::maxClipEventNameBytes)+" characters.";
                if (!error.empty()) {
                    add(mark.key,view.key,"event-name="+(name ? name->dump() : ""),error);
                    unusable(mark.key+"/event",name);
                }
                if (const auto frame=whole(mark.key,view.key,entry,"frame",0,maxHold)) {
                    mark.frame=std::uint32_t(*frame);
                    const auto where=std::to_string(*frame);
                    const auto id=where+(name ? name->dump() : "");
                    if (*mark.frame>view.length) add(mark.key,view.key,"event-range="+id,
                        "The event at frame "+where+" is past the end of the clip ("+std::to_string(view.length)+" frames).");
                    else if (view.loop==true && *mark.frame==view.length && view.length>0) add(mark.key,view.key,"event-end="+id,
                        "Frame "+where+" is the end of a looping clip, the same moment as frame 0. Mark frame 0 instead.");
                }
            }
            if (out.issues.size()>before) mark.defect=out.issues[before].message;
            view.events.push_back(std::move(mark));
        }
    }
    void clip(const std::string& name,const Json& value)
    {
        ClipView view;
        view.key=clipKey(name);
        view.name=name;
        const auto before=out.issues.size();
        if (!json::isValidIdentifier(name)) add(view.key,view.key,"name","Invalid clip name '"+name+"'. "+identifierHint);
        if (!value.is_object()) add(view.key,view.key,"clip="+value.dump(),"A clip must be an object.");
        else {
            known(view.key,view.key,value,{"fps","loop","frames","events"});
            view.fps=whole(view.key,view.key,value,"fps",animation::minClipFps,animation::maxClipFps);
            const Json* loop=member(value,"loop");
            bool looping=false;
            if (!loop) add(view.key,view.key,"loop=","loop: missing required property");
            else if (auto status=reader().readBool(*loop,"loop",looping); !status) add(view.key,view.key,"loop="+loop->dump(),reason(status.error()));
            else view.loop=looping;
            if (!view.loop) unusable(view.key+"/loop",loop);
            const Json* frames=member(value,"frames");
            if (frames && !frames->is_array()) add(view.key,view.key,"frames="+frames->dump(),"frames: expected an array.");
            if (out.issues.size()>before) view.defect=out.issues[before].message;
            if (frames && frames->is_array()) for (std::size_t i=0;i<frames->size();++i) {
                Exposure e;
                e.key=at(view.key+"/frames",i);
                e.index=int(i);
                e.start=view.length;
                exposure((*frames)[i],e);
                view.length+=e.hold;
                view.exposures.push_back(std::move(e));
            }
            if (view.exposures.empty() && out.incomplete.empty()) out.incomplete="Add an exposure to clip '"+name+"' to finish it.";
            limit(view.key,"frames-count",view.exposures.size(),animation::maxFramesPerClip,
                  "A clip has at most "+count(animation::maxFramesPerClip)+" exposures, found "+count(view.exposures.size())+".");
            limit(view.key,"length",view.length,animation::maxClipLength,
                  "The clip is longer than "+count(animation::maxClipLength)+" timeline frames.");
            events(value,view);
        }
        if (view.defect.empty() && out.issues.size()>before) {
            const auto own=std::find_if(out.issues.begin()+std::ptrdiff_t(before),out.issues.end(),[&](const auto& i){return i.key==view.key;});
            if (own!=out.issues.end()) view.defect=own->message;
        }
        out.clips.push_back(std::move(view));
    }
    Animation read(const Json& root)
    {
        if (!root.is_object()) return {};
        out.readable=true;
        int version=0;
        if (auto status=reader().readVersion(root,"animation resource",1,animation::animationResourceVersion,version); !status)
            add("","","version",reason(status.error()));
        known("","",root,{"version","spritesheets","clips"});
        readAliases(root);
        const Json* clips=member(root,"clips");
        if (!clips || (clips->is_object() && clips->empty())) out.incomplete="Add a clip to start this animation.";
        else if (!clips->is_object()) add("","","clips","clips: expected an object.");
        else {
            limit("","clips-count",clips->size(),animation::maxAnimationClips,
                  "An animation has at most "+count(animation::maxAnimationClips)+" clips.");
            for (const auto& [name,value] : clips->items()) clip(name,value);
        }
        return std::move(out);
    }
};
void readReferences(ReferenceReader& in)
{
    using enum ReferenceReader::Alias;
    auto mapping=[&](const Json& owner,const Json& entry,const std::string& pointer) {
        if (!entry.is_object()) { in.unchecked(pointer,entry); return; }
        const Json* clip=member(entry,"clip");
        if (!clip) return;
        const Json* resource=member(entry,"resource");
        const auto alias=resource ? in.alias(owner,"animation_resources",*resource) : Unknown;
        if (alias==Other) in.known(pointer);
        else if (alias==Unknown || !clip->is_string()) in.unchecked(pointer,entry);
        else in.use(pointer,clip->get<std::string>());
    };
    auto animations=[&](const Json& owner,const std::string& base,bool directions) {
        const Json* list=member(owner,"animations");
        if (!list) return;
        if (!list->is_object()) { in.unchecked(base+"/animations",*list); return; }
        for (const auto& [name,value] : list->items()) {
            const auto pointer=at(base+"/animations",name);
            if (!directions) mapping(owner,value,pointer);
            else if (!value.is_object()) in.unchecked(pointer,value);
            else for (const auto& [facing,entry] : value.items())
                if (facing!="on_finish" && facing!="preserve_phase" && facing!="fallback" && !entry.is_null()) mapping(owner,entry,at(pointer,facing));
        }
    };
    if (in.kind==Kind::Actor) {
        // The clips of a rigged actor are keyframe clips, by path.
        if (!member(in.root,"rig")) animations(in.root,"",true);
    } else if (in.kind==Kind::Item) animations(in.root,"",false);
    else if (in.kind==Kind::Game) {
        const Json* cursors=member(in.root,"cursors");
        if (cursors && !cursors->is_array()) in.unchecked("/cursors",*cursors);
        else if (cursors) for (std::size_t i=0;i<cursors->size();++i) {
            const auto& cursor=(*cursors)[i];
            const auto pointer=at("/cursors",i);
            if (!cursor.is_object()) { in.unchecked(pointer,cursor); continue; }
            const Json* clip=member(cursor,"clip");
            if (!clip) continue;
            const Json* asset=member(cursor,"animation");
            if (asset && asset->is_string() && !in.targets(*asset)) in.known(pointer);
            else if (!asset || !asset->is_string() || !clip->is_string()) in.unchecked(pointer,cursor);
            else in.use(pointer,clip->get<std::string>());
        }
    } else for (const char* group : {"objects","layers"}) {
        const Json* list=member(in.root,group);
        const auto base=std::string("/")+group;
        if (list && !list->is_array()) in.unchecked(base,*list);
        else if (list) for (std::size_t i=0;i<list->size();++i) {
            if (!(*list)[i].is_object()) in.unchecked(at(base,i),(*list)[i]);
            else animations((*list)[i],at(base,i),false);
        }
    }
    in.stray("clip");
}
void eachFrame(Json& root,const std::function<void(Json&)>& visit)
{
    if (!member(root,"clips") || !root["clips"].is_object()) return;
    for (auto& clip : root["clips"]) if (member(clip,"frames") && clip["frames"].is_array()) for (auto& frame : clip["frames"]) visit(frame);
}
} // namespace
std::string Exposure::title() const
{
    const auto shown=ArtworkView::title();
    return shown.empty() ? "Exposure "+std::to_string(index+1) : shown;
}

const Exposure* ClipView::at(std::uint64_t frame) const
{
    if (exposures.empty()) return nullptr;
    const auto next=std::ranges::upper_bound(exposures,frame,{},&Exposure::start);
    return &*std::prev(next); // The first one starts at 0.
}
std::vector<OnionSkin> onionSkins(const ClipView& clip,std::uint64_t frame,const OnionSettings& settings)
{
    std::vector<OnionSkin> out;
    const auto* now=clip.at(frame);
    if (!settings.on || !now) return out;
    const int before=std::clamp(settings.before,0,maxOnionSkins),after=std::clamp(settings.after,0,maxOnionSkins);
    const auto fade=[&](int away,int count) { return std::clamp(settings.opacity,0.f,1.f)*float(count-away+1)/float(count); };
    for (int away=maxOnionSkins;away>0;--away) {
        if (away<=before && now->index>=away) out.push_back({now->index-away,fade(away,before),false});
        if (away<=after && now->index+away<int(clip.exposures.size())) out.push_back({now->index+away,fade(away,after),true});
    }
    return out;
}
const ValuePart* Animation::part(const std::string& pointer,std::size_t i) const
{
    const auto it=malformed.find(pointer);
    return it==malformed.end() || i>=it->second.size() ? nullptr : &it->second[i];
}
const ClipView* Animation::clip(std::string_view name) const
{
    const auto it=std::ranges::lower_bound(clips,name,{},&ClipView::name);
    return it==clips.end() || it->name!=name ? nullptr : &*it;
}
const ClipView* Animation::owner(std::string_view key) const
{
    const auto start=std::string(animationClips)+"/";
    if (!key.starts_with(start)) return nullptr;
    key.remove_prefix(start.size());
    std::string name;
    for (std::size_t i=0;i<key.size() && key[i]!='/';++i) {
        if (key[i]=='~' && i+1<key.size()) name+=key[++i]=='1' ? '/' : '~';
        else name+=key[i];
    }
    return clip(name);
}
namespace {
template<class T> const T* entryOf(const ClipView* clip,const std::vector<T>* list,std::string_view key,std::string_view group)
{
    if (!clip || !key.substr(clip->key.size()).starts_with(group)) return nullptr;
    key.remove_prefix(clip->key.size()+group.size());
    std::size_t index=0;
    const auto parsed=std::from_chars(key.data(),key.data()+key.size(),index);
    return parsed.ec==std::errc{} && parsed.ptr==key.data()+key.size() && index<list->size() ? &(*list)[index] : nullptr;
}
} // namespace
const Exposure* Animation::exposure(std::string_view key) const
{
    const auto* c=owner(key);
    return entryOf(c,c ? &c->exposures : nullptr,key,"/frames/");
}
const ClipMark* Animation::event(std::string_view key) const
{
    const auto* c=owner(key);
    return entryOf(c,c ? &c->events : nullptr,key,"/events/");
}
std::vector<std::string> eventNames(const Animation& view)
{
    std::map<std::string,int> uses;
    for (const auto& clip : view.clips) for (const auto& event : clip.events) if (json::isValidIdentifier(event.name)) ++uses[event.name];
    std::vector<std::string> out;
    for (const auto& entry : uses) out.push_back(entry.first);
    std::ranges::stable_sort(out,std::greater{},[&](const auto& name) { return uses.at(name); });
    return out;
}
std::vector<animation::ClipEvent> playedEvents(const ClipView& clip)
{
    std::vector<animation::ClipEvent> out;
    for (const auto& event : clip.events) if (event.frame && event.defect.empty()) out.push_back({*event.frame,event.name});
    std::ranges::stable_sort(out,{},&animation::ClipEvent::frame);
    return out;
}
std::string clipKey(const std::string& name) { return at(animationClips,name); }
RoomTree animationTree(const Animation& view)
{
    RoomTree tree;
    auto add=[&](NodeKind kind,const std::string& key,const std::string& parent,const std::string& label,bool bad) {
        tree.lookup.emplace(key,tree.rows.size());
        RoomNode node{kind,key,parent,key,label};
        node.malformed=bad;
        tree.rows.push_back(std::move(node));
    };
    for (const auto& clip : view.clips) {
        const bool bad=!clip.defect.empty() || std::ranges::any_of(clip.exposures,[](const auto& e){return !e.defect.empty();}) ||
            std::ranges::any_of(clip.events,[](const auto& e){return !e.defect.empty();});
        add(NodeKind::AnimationClip,clip.key,"",clip.name,bad);
    }
    if (view.aliases.empty()) return tree;
    add(NodeKind::Collection,animationAliases,"","Spritesheets",false);
    for (const auto& alias : view.aliases) add(NodeKind::AnimationAlias,alias.key,animationAliases,alias.name,!alias.defect.empty());
    return tree;
}
std::string freeAlias(const Animation& view,const std::string& sheet)
{
    return freeName(aliasFrom(sheet),[&](const auto& name){return std::ranges::contains(view.aliases,name,&ArtworkAlias::name);});
}

Animation readAnimation(const Session& owner,const std::string& path,SheetStore& store)
{
    Trace trace;
    return Projector(owner,store,trace).read(roomSource(owner.source(path)));
}
Result<animation::AnimationResource> decodeAnimation(const Session& owner,const std::string& path,std::string_view text)
{
    return animation::decodeAnimationResource(std::as_bytes(std::span(text)),path,imageSource(owner),sheetSource(owner));
}
NameUses clipUses(const Session& owner,const std::string& path,const Names& names)
{
    return {findReferences(owner,path,names,{Kind::Actor,Kind::Room,Kind::Interface,Kind::Item,Kind::Game},readReferences),
            spelledInScripts(owner,names)};
}

// --- Editing --------------------------------------------------------------------------------
AnimationEdit::AnimationEdit(const Session& s,std::shared_ptr<Document> d,std::shared_ptr<SheetStore> sheets)
    : ArtworkEdit(s,std::move(d),std::move(sheets),"Exposures") {}
void AnimationEdit::eachArtwork(Json& value,const std::function<void(Json&)>& visit) const { eachFrame(value,visit); }
std::string AnimationEdit::hiddenUse(const std::string& name) const
{
    const Json* clips=member(root,"clips");
    if (!clips) return {};
    if (!clips->is_object()) return mayUseSheet(*clips,name) ? animationClips : std::string{};
    for (const auto& [clip,value] : clips->items()) {
        const auto key=at(animationClips,clip);
        if (!value.is_object()) { if (mayUseSheet(value,name)) return key; continue; }
        for (const auto& [field,part] : value.items()) {
            if (field!="frames" || !part.is_array()) { if (mayUseSheet(part,name)) return at(key,field); continue; }
            for (std::size_t i=0;i<part.size();++i)
                if (!usesSheet(part[i],name) && mayUseSheet(part[i],name)) return at(at(key,"frames"),i);
        }
    }
    return {};
}
Result<Json*> AnimationEdit::clipAt(const std::string& name)
{
    if (!member(root,"clips") || !root["clips"].is_object() || !root["clips"].contains(name)) return reject("Select a clip.");
    Json& clip=root["clips"][name];
    if (!clip.is_object()) return reject("Repair clip '"+name+"' in JSON first.");
    return &clip;
}
Result<Json*> AnimationEdit::exposures(const std::string& name,const Indices& wanted)
{
    auto clip=clipAt(name);
    if (!clip) return clip;
    if (!member(**clip,"frames")) (**clip)["frames"]=Json::array();
    Json& list=(**clip)["frames"];
    if (!list.is_array()) return reject("Repair the exposures of clip '"+name+"' in JSON first.");
    if (!wanted.empty() && (*wanted.begin()<0 || std::size_t(*wanted.rbegin())>=list.size())) return reject("Select exposures of this clip.");
    return &list;
}
Result<Json*> AnimationEdit::standalone(const std::string& clip,int index)
{
    auto list=exposures(clip,{index});
    if (!list) return list;
    Json& entry=(**list)[std::size_t(index)];
    if (!entry.is_object() || entry.contains("sheet") || entry.contains("sprite"))
        return reject("The rectangle and pivot belong to the spritesheet. Edit the sprite there.");
    return &entry;
}
std::vector<int>& AnimationEdit::originsOf(const std::string& clip)
{
    const auto [it,added]=origins.try_emplace(clip);
    if (added) it->second=numbered(root["clips"][clip]["frames"].size());
    return it->second;
}
void AnimationEdit::copyOrigins(const std::string& clip,const std::string& next)
{
    if (const auto it=origins.find(clip); it!=origins.end()) origins[next]=std::vector(it->second);
    else origins.erase(next);
}
Status AnimationEdit::addClip(const std::string& name,int fps,bool loop)
{
    if (!root.is_object()) return reject("Repair the JSON first.");
    if (member(root,"clips") && !root["clips"].is_object()) return reject("Repair the clips in JSON first.");
    if (!json::isValidIdentifier(name)) return reject(std::string("Choose a clip name. ")+identifierHint);
    if (!member(root,"clips")) root["clips"]=Json::object();
    if (root["clips"].contains(name)) return reject("This animation already has a clip named '"+name+"'.");
    root["clips"][name]={{"fps",fps},{"loop",loop},{"frames",Json::array()}};
    return setFps(name,fps);
}
Status AnimationEdit::renameClip(const std::string& name,const std::string& next)
{
    if (!member(root,"clips") || !root["clips"].is_object() || !root["clips"].contains(name)) return reject("Select a clip.");
    if (name==next) return {};
    if (!json::isValidIdentifier(next)) return reject(std::string("Choose a clip name. ")+identifierHint);
    if (root["clips"].contains(next)) return reject("This animation already has a clip named '"+next+"'.");
    for (Json* value : {&root,&expected}) {
        if (!member(*value,"clips") || !(*value)["clips"].is_object() || !(*value)["clips"].contains(name)) continue;
        auto clip=(*value)["clips"][name];
        (*value)["clips"].erase(name);
        (*value)["clips"][next]=std::move(clip);
    }
    copyOrigins(name,next);
    origins.erase(name);
    for (auto& [old,now] : moved) if (now==name) { now=next; return {}; }
    if (before["clips"].contains(name)) moved.emplace(name,next); // A new clip under an old name has no references.
    return {};
}
Status AnimationEdit::duplicateClip(const std::string& name,const std::string& next)
{
    if (auto clip=clipAt(name); !clip) return std::unexpected(clip.error());
    if (!json::isValidIdentifier(next)) return reject(std::string("Choose a clip name. ")+identifierHint);
    if (root["clips"].contains(next)) return reject("This animation already has a clip named '"+next+"'.");
    for (Json* value : {&root,&expected}) {
        // The copy may have the problems of the original.
        if (!member(*value,"clips") || !(*value)["clips"].is_object() || !(*value)["clips"].contains(name)) continue;
        auto copy=(*value)["clips"][name];
        (*value)["clips"][next]=std::move(copy);
    }
    copyOrigins(name,next);
    return {};
}
Status AnimationEdit::removeClip(const std::string& name)
{
    if (!member(root,"clips") || !root["clips"].is_object() || !root["clips"].contains(name)) return reject("Select a clip.");
    root["clips"].erase(name);
    origins.erase(name);
    std::erase_if(moved,[&](const auto& entry) { return entry.second==name; }); // Its old name is what disappears.
    return {};
}
Status AnimationEdit::setFps(const std::string& name,int fps)
{
    auto clip=clipAt(name);
    if (!clip) return std::unexpected(clip.error());
    if (fps<animation::minClipFps || fps>animation::maxClipFps)
        return reject("Enter "+std::to_string(animation::minClipFps)+" to "+std::to_string(animation::maxClipFps)+" frames per second.");
    (**clip)["fps"]=fps;
    return {};
}
Status AnimationEdit::setLoop(const std::string& name,bool loop)
{
    auto clip=clipAt(name);
    if (!clip) return std::unexpected(clip.error());
    const auto old=rules(name);
    if (!old) return std::unexpected(old.error());
    (**clip)["loop"]=loop;
    const EventRules now{old->length,loop};
    events::each(**clip,[&](int i,std::uint32_t frame,const std::string& event) {
        if (old->allows(frame) && !now.allows(frame))
            displaced_.push_back({name,event,i,frame,std::uint32_t(now.last()),false,false,"is on the end of the clip. The end of a clip that loops is the same moment as frame 0"});
    });
    return {};
}
namespace {
std::vector<std::uint64_t> holdsOf(const Json& list)
{
    std::vector<std::uint64_t> out;
    for (const auto& entry : list) out.push_back(std::uint64_t(entry.is_object() ? integer(member(entry,"hold"),1,maxHold).value_or(1) : 1));
    return out;
}
std::vector<int> without(std::vector<int> order,const Indices& chosen)
{
    std::erase_if(order,[&](int i) { return chosen.contains(i); });
    return order;
}
} // namespace
Result<EventRules> AnimationEdit::rules(const std::string& name)
{
    auto clip=clipAt(name);
    if (!clip) return std::unexpected(clip.error());
    const Json* list=member(**clip,"frames");
    const auto holds=list && list->is_array() ? holdsOf(*list) : std::vector<std::uint64_t>{};
    const Json* loop=member(**clip,"loop");
    return EventRules{std::accumulate(holds.begin(),holds.end(),std::uint64_t{0}),loop && loop->is_boolean() && loop->get<bool>()};
}
// The one place where events meet a changed exposure sequence. An exposure may have become two: the
// parts follow one another and divide its frames.
void AnimationEdit::rearranged(const std::string& name,const std::vector<std::uint64_t>& holds,const std::vector<int>& from)
{
    Json& clip=root["clips"][name];
    const auto now=*rules(name);
    EventRules old{0,now.loop};
    std::vector<std::uint64_t> starts;
    for (const auto hold : holds) { starts.push_back(old.length); old.length+=hold; }
    struct Part { std::uint64_t start=0,hold=0; };
    std::vector<std::vector<Part>> parts(holds.size());
    const auto after=holdsOf(clip["frames"]);
    std::uint64_t start=0;
    for (std::size_t i=0;i<after.size();++i) {
        if (from[i]>=0) parts[std::size_t(from[i])].push_back({start,after[i]});
        start+=after[i];
    }
    std::map<int,std::uint32_t> frames;
    events::each(clip,[&](int index,std::uint32_t frame,const std::string& event) {
        if (!old.allows(frame) || !old.length) return; // That was wrong already, or there was no exposure.
        auto lose=[&](std::uint64_t to,const char* reason,bool ahead=false) {
            displaced_.push_back({name,event,index,frame,std::uint32_t(to),ahead,to==now.length,reason});
        };
        if (!eventsFollow) {
            if (!now.allows(frame)) lose(now.last(),"would be past the end of the clip");
            return;
        }
        constexpr auto gone="loses its frame";
        if (frame==old.length) {
            if (!now.length) lose(0,gone);
            else if (now.length<=animation::maxClipLength) frames[index]=std::uint32_t(now.length);
            return;
        }
        const auto on=std::size_t(std::ranges::upper_bound(starts,std::uint64_t{frame})-starts.begin())-1;
        auto offset=frame-starts[on];
        for (const auto& part : parts[on]) {
            if (offset<part.hold) {
                if (const auto to=part.start+offset;to<=animation::maxClipLength) frames[index]=std::uint32_t(to);
                return;
            }
            offset-=part.hold;
        }
        // Shortened: its last frame. Removed: where the next exposure begins now, or the last frame.
        if (!parts[on].empty()) { lose(parts[on].back().start+parts[on].back().hold-1,gone); return; }
        for (auto i=on+1;i<parts.size();++i) if (!parts[i].empty()) { lose(parts[i].front().start,gone,true); return; }
        lose(now.length ? now.length-1 : 0,gone);
    });
    std::erase_if(frames,[&](const auto& entry) { return integer(&clip["events"][std::size_t(entry.first)]["frame"],0,maxHold)==int(entry.second); });
    // Lost events wait on their old frame until they are settled.
    for (const auto& [index,frame] : frames) clip["events"][std::size_t(index)]["frame"]=frame;
}
Result<Indices> AnimationEdit::addEvent(const std::string& name,std::uint64_t frame,const std::string& event)
{
    const auto known=rules(name);
    return known ? events::add(**clipAt(name),*known,frame,event) : std::unexpected(known.error());
}
Status AnimationEdit::renameEvents(const std::string& name,const Indices& chosen,const std::string& event)
{
    auto clip=clipAt(name);
    if (!clip) return std::unexpected(clip.error());
    if (auto done=events::rename(**clip,chosen,event); !done) return done;
    // A frame that is wrong may stay wrong under the new name.
    for (int i : chosen) {
        const Json::json_pointer place(at(clipKey(name)+"/events",std::size_t(i)));
        if (expected.contains(place) && expected[place].is_object()) expected[place]["event"]=event;
    }
    return {};
}
Result<Indices> AnimationEdit::setEventFrame(const std::string& name,const Indices& chosen,std::uint64_t frame)
{
    const auto known=rules(name);
    return known ? events::setFrame(**clipAt(name),*known,chosen,frame) : std::unexpected(known.error());
}
Result<Indices> AnimationEdit::moveEvents(const std::string& name,const Indices& chosen,std::int64_t by)
{
    const auto known=rules(name);
    return known ? events::move(**clipAt(name),*known,chosen,by) : std::unexpected(known.error());
}
Result<Indices> AnimationEdit::duplicateEvents(const std::string& name,const Indices& chosen,std::uint64_t frame)
{
    const auto known=rules(name);
    return known ? events::duplicate(**clipAt(name),*known,chosen,frame) : std::unexpected(known.error());
}
Result<Indices> AnimationEdit::orderEvent(const std::string& name,int event,int step)
{
    auto clip=clipAt(name);
    return clip ? events::order(**clip,event,step) : std::unexpected(clip.error());
}
Status AnimationEdit::removeEvents(const std::string& name,const Indices& chosen)
{
    auto clip=clipAt(name);
    return clip ? events::remove(**clip,chosen) : Status(std::unexpected(clip.error()));
}
Status AnimationEdit::settleEvents(EventFix fix)
{
    std::map<std::string,std::map<int,DisplacedEvent>> lost;
    for (const auto& event : displaced_) lost[event.clip][event.index]=event;
    for (auto& [name,entries] : lost) {
        auto clip=clipAt(name);
        if (!clip) return std::unexpected(clip.error());
        Indices chosen;
        for (const auto& entry : entries) chosen.insert(entry.first);
        if (fix==EventFix::Remove) {
            if (auto done=events::remove(**clip,chosen); !done) return done;
            continue;
        }
        std::map<int,events::Destination> places;
        for (const auto& [i,event] : entries) places[i]={event.to,event.before};
        if (auto done=events::place(**clip,places); !done) return std::unexpected(done.error());
    }
    displaced_.clear();
    return {};
}

namespace {
Result<Indices> insertAt(Json& list,int at,std::vector<Json> items)
{
    if (at<0 || std::size_t(at)>list.size()) return reject("Choose a place in this clip.");
    if (items.empty()) return reject("Choose artwork first.");
    Indices out;
    for (auto& item : items) {
        list.insert(list.begin()+at,std::move(item));
        out.insert(at++);
    }
    return out;
}
Status writeHold(Json& entry,int hold)
{
    if (!entry.is_object()) return reject("Give this exposure artwork first.");
    if (hold<1 || hold>maxHold) return reject("Enter a hold of 1 to "+std::to_string(maxHold)+" timeline frames.");
    if (hold==1 && !entry.contains("hold")) return {}; // The default.
    entry["hold"]=hold;
    return {};
}
} // namespace
Result<Indices> AnimationEdit::insertNew(const std::string& clip,int at,std::vector<Json> items,const std::vector<int>& copied)
{
    auto list=exposures(clip);
    if (!list) return std::unexpected(list.error());
    const auto holds=holdsOf(**list);
    auto known=originsOf(clip);
    std::vector<int> fresh;
    for (std::size_t i=0;i<items.size();++i) fresh.push_back(i<copied.size() && copied[i]>=0 ? known[std::size_t(copied[i])] : -1);
    auto placed=insertAt(**list,at,std::move(items));
    if (!placed) return placed;
    known.insert(known.begin()+at,fresh.begin(),fresh.end());
    origins[clip]=std::move(known);
    auto from=numbered(holds.size());
    from.insert(from.begin()+at,placed->size(),-1);
    rearranged(clip,holds,from);
    return placed;
}
Result<Indices> AnimationEdit::insert(const std::string& clip,int at,const std::vector<Artwork2D>& artwork,int hold)
{
    auto list=exposures(clip);
    if (!list) return std::unexpected(list.error());
    if (artwork.size()>std::size_t(maxExposures)) return reject("A clip has at most "+std::to_string(maxExposures)+" exposures.");
    std::vector<Json> items;
    for (const auto& art : artwork) {
        Json entry=Json::object();
        if (auto done=writeArtwork(entry,art); !done) return std::unexpected(done.error());
        if (auto done=writeHold(entry,hold); !done) return std::unexpected(done.error());
        items.push_back(std::move(entry));
    }
    return insertNew(clip,at,std::move(items));
}
Result<Indices> AnimationEdit::paste(const std::string& clip,int at,const ExposureClipboard& copied)
{
    const auto list=exposures(clip);
    if (!list) return std::unexpected(list.error());
    const Json& present=**list;
    std::vector<Json> items;
    std::vector<int> same;
    for (const auto& item : copied.items) {
        auto entry=item.entry;
        if (!item.sheet.empty()) {
            auto name=alias(item.sheet,item.alias);
            if (!name) return std::unexpected(name.error());
            entry["sheet"]=*name;
        }
        // The copy of an exposure of this clip may have the problems of the original.
        const auto original=std::ranges::find(present,entry);
        same.push_back(original==present.end() ? -1 : int(original-present.begin()));
        items.push_back(std::move(entry));
    }
    return insertNew(clip,at,std::move(items),same);
}
Status AnimationEdit::replaceArtwork(const std::string& clip,const Indices& chosen,const Artwork2D& art)
{
    auto list=exposures(clip,chosen);
    if (!list) return std::unexpected(list.error());
    if (chosen.empty()) return reject("Select exposures first.");
    for (int i : chosen) {
        if (auto done=writeArtwork((**list)[std::size_t(i)],art); !done) return done;
    }
    return {};
}
Result<Indices> AnimationEdit::move(const std::string& clip,const Indices& chosen,int to)
{
    auto list=exposures(clip,chosen);
    if (!list) return std::unexpected(list.error());
    if (chosen.empty() || to<0 || std::size_t(to)>(*list)->size()) return reject("Select exposures and a place in this clip.");
    std::vector<Json> items;
    for (int i : chosen) items.push_back((**list)[std::size_t(i)]);
    const auto holds=holdsOf(**list);
    const auto known=originsOf(clip);
    for (auto i=chosen.rbegin();i!=chosen.rend();++i) {
        (*list)->erase(std::size_t(*i));
        if (*i<to) --to;
    }
    auto placed=insertAt(**list,to,std::move(items));
    if (!placed) return placed;
    auto from=without(numbered(holds.size()),chosen);
    from.insert(from.begin()+to,chosen.begin(),chosen.end());
    auto& now=origins[clip];
    now.clear();
    for (int i : from) now.push_back(known[std::size_t(i)]);
    rearranged(clip,holds,from);
    return placed;
}
Result<Indices> AnimationEdit::duplicate(const std::string& clip,const Indices& chosen)
{
    auto list=exposures(clip,chosen);
    if (!list) return std::unexpected(list.error());
    if (chosen.empty()) return reject("Select exposures first.");
    std::vector<Json> items;
    for (int i : chosen) items.push_back((**list)[std::size_t(i)]);
    return insertNew(clip,*chosen.rbegin()+1,std::move(items),{chosen.begin(),chosen.end()});
}
Status AnimationEdit::remove(const std::string& clip,const Indices& chosen)
{
    auto list=exposures(clip,chosen);
    if (!list) return std::unexpected(list.error());
    if (chosen.empty()) return reject("Select exposures first.");
    const auto holds=holdsOf(**list);
    auto& known=originsOf(clip);
    for (auto i=chosen.rbegin();i!=chosen.rend();++i) { (*list)->erase(std::size_t(*i)); known.erase(known.begin()+*i); }
    rearranged(clip,holds,without(numbered(holds.size()),chosen));
    return {};
}
Status AnimationEdit::setHold(const std::string& clip,const Indices& chosen,int hold)
{
    auto list=exposures(clip,chosen);
    if (!list) return std::unexpected(list.error());
    if (chosen.empty()) return reject("Select exposures first.");
    const auto holds=holdsOf(**list);
    for (int i : chosen) if (auto done=writeHold((**list)[std::size_t(i)],hold); !done) return done;
    rearranged(clip,holds,numbered(holds.size()));
    return {};
}
Result<Indices> AnimationEdit::split(const std::string& clip,std::uint32_t frame)
{
    auto list=exposures(clip);
    if (!list) return std::unexpected(list.error());
    std::uint64_t start=0;
    for (std::size_t i=0;i<(*list)->size();++i) {
        auto& entry=(**list)[i];
        const Json* written=member(entry,"hold");
        const auto read=integer(written,1,maxHold);
        const int hold=read.value_or(1);
        if (frame>=start+std::uint64_t(hold)) { start+=std::uint64_t(hold); continue; }
        if (written && !read) return reject("Repair the hold of this exposure first.");
        const int first=int(frame-start);
        if (!first) break;
        auto rest=entry;
        if (auto done=writeHold(entry,first); !done) return std::unexpected(done.error());
        if (auto done=writeHold(rest,hold-first); !done) return std::unexpected(done.error());
        auto& known=originsOf(clip);
        known.insert(known.begin()+std::ptrdiff_t(i)+1,known[i]);
        (*list)->insert((*list)->begin()+std::ptrdiff_t(i)+1,std::move(rest));
        return Indices{int(i),int(i)+1};
    }
    return reject("Move the playhead inside an exposure that is held for more than one timeline frame.");
}

Status AnimationEdit::setImage(const std::string& clip,const Indices& chosen,const std::string& image)
{
    if (auto known=checkImage(image); !known) return known;
    if (chosen.empty()) return reject("Select exposures first.");
    for (int i : chosen) {
        auto entry=standalone(clip,i);
        if (!entry) return std::unexpected(entry.error());
        (**entry)["image"]=image;
        // A smaller image may leave the rectangle outside. It stays, to be repaired.
        const int from=originsOf(clip)[std::size_t(i)];
        if (from<0) continue;
        const Json::json_pointer place(at(clipKey(clip)+"/frames",std::size_t(from)));
        if (expected.contains(place) && expected[place].is_object()) expected[place]["image"]=image;
    }
    return {};
}
Status AnimationEdit::setSource(const std::string& clip,int index,std::optional<RectI> source)
{
    auto entry=standalone(clip,index);
    if (!entry) return std::unexpected(entry.error());
    if (source) (**entry)["source"]=rectOf(*source);
    else (**entry).erase("source");
    return {};
}
Status AnimationEdit::setComponent(const std::string& clip,int index,std::size_t i,int value)
{
    auto entry=standalone(clip,index);
    return entry ? writeComponent(**entry,i,value) : Status(std::unexpected(entry.error()));
}
Status AnimationEdit::setPivot(const std::string& clip,const Indices& chosen,std::optional<float> x,std::optional<float> y)
{
    if (chosen.empty()) return reject("Select exposures first.");
    for (int i : chosen) {
        auto entry=standalone(clip,i);
        if (!entry) return std::unexpected(entry.error());
        if (auto done=visual::setPivot(**entry,x,y); !done) return done;
    }
    return {};
}
Status AnimationEdit::presetPivot(const std::string& clip,const Indices& chosen,Vec2 fraction)
{
    if (chosen.empty()) return reject("Select exposures first.");
    for (int i : chosen) {
        auto entry=standalone(clip,i);
        if (!entry) return std::unexpected(entry.error());
        if (auto done=ArtworkEdit::presetPivot(**entry,fraction); !done) return done;
    }
    return {};
}
Result<ExposureClipboard> copyExposures(const Session& s,const std::string& path,const std::string& clip,const Indices& chosen)
{
    const auto root=roomSource(s.source(path));
    const Json* clips=member(root,"clips");
    const Json* owner=clips ? member(*clips,clip.c_str()) : nullptr;
    const Json* list=owner ? member(*owner,"frames") : nullptr;
    if (chosen.empty() || !list || !list->is_array() || *chosen.begin()<0 || std::size_t(*chosen.rbegin())>=list->size())
        return reject("Select exposures first.");
    ExposureClipboard out;
    const Json* table=member(root,"spritesheets");
    for (int i : chosen) {
        ExposureClipboard::Item item{{},{},(*list)[std::size_t(i)]};
        if (!item.entry.is_object()) return reject("Repair exposure "+std::to_string(i+1)+" before copying it.");
        if (item.entry.contains("sheet")) {
            item.alias=stringAt(item.entry,"sheet");
            const Json* sheet=table ? member(*table,item.alias.c_str()) : nullptr;
            if (!sheet || !sheet->is_string()) return reject("Repair the spritesheet of exposure "+std::to_string(i+1)+" before copying it.");
            item.sheet=assetPath(sheet->get<std::string>());
        }
        out.items.push_back(std::move(item));
    }
    return out;
}

std::vector<std::string> AnimationEdit::removed() const
{
    std::vector<std::string> out;
    const Json* old=member(before,"clips");
    const Json* now=member(root,"clips");
    if (old && old->is_object()) for (const auto& entry : old->items())
        if (!moved.contains(entry.key()) && !(now && now->contains(entry.key()))) out.push_back(entry.key());
    return out;
}
NameUses AnimationEdit::affected(const Session& s) const
{
    Names names;
    for (auto& name : removed()) names.insert(name);
    for (const auto& entry : moved) names.insert(entry.first);
    return clipUses(s,path,names);
}
Status AnimationEdit::commit(Session& s,const NameResolution& how) const
{
    if (!current(s)) return reject("The animation changed. Refresh and retry.");
    if (!displaced_.empty()) {
        const auto& event=displaced_.front();
        return reject("The event '"+event.name+"' at frame "+std::to_string(event.from)+" "+event.reason+". Move or remove it first.");
    }
    Trace was,is;
    (void)Projector(s,*store,was).read(expected);
    const auto view=Projector(s,*store,is).read(root);
    for (const auto& issue : is.issues) {
        auto old=issue;
        if (const auto* exposure=view.exposure(issue.key)) {
            const auto* clip=view.owner(issue.key);
            if (const auto it=origins.find(clip->name); it!=origins.end()) {
                const int from=it->second[std::size_t(exposure->index)];
                if (from<0) return reject(issue.message); // It is new.
                old=issue.under(at(clip->key+"/frames",std::size_t(from)));
            }
        }
        if (!tolerated(was,old,is,issue)) return reject(issue.message);
    }
    auto edited=editedSource(*doc,root);
    if (!edited) return std::unexpected(edited.error());
    // Nothing is known to be wrong, so the runtime has to agree once the resource is finished.
    if (view.issues.empty() && view.incomplete.empty())
        if (auto decoded=decodeAnimation(s,path,*edited); !decoded) return std::unexpected(decoded.error());

    const auto gone=removed();
    if (!gone.empty() && !how.remove) return reject("This removes "+joined(gone)+". Confirm the removal first.");
    auto next=moved;
    for (const auto& name : gone) if (const auto it=how.replace.find(name); it!=how.replace.end()) {
        if (!view.clip(it->second)) return reject("Choose a clip that stays in the animation instead of '"+it->second+"'.");
        next[name]=it->second;
    }
    std::erase_if(next,[](const auto& entry){return entry.first==entry.second;});
    Names names(gone.begin(),gone.end());
    for (const auto& entry : next) names.insert(entry.first);
    const auto uses=clipUses(s,path,names);
    if (auto safe=checkReferences(uses,how.ignoreUnreadable); !safe) return safe;
    return publishRenamed(s,path,std::move(*edited),uses,next,"clip");
}
} // namespace schuimm::editor::visual

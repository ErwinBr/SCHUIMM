#include "Editor/RigClips.h"
#include "Animation/AnimationResourceLoader.h"
#include "Animation/KeyframeClipLoader.h"
#include "Animation/Pose.h"
#include "Animation/RigLoader.h"
#include "Editor/Artwork.h"
#include "Room/ActorResourceLoader.h"
#include <algorithm>

namespace schuimm::editor::visual {
using json::Json;
using namespace values;
namespace {
std::string fileOf(const std::string& path) { return path.substr(path.rfind('/')+1); }
std::string at(const std::string& parent,const std::string& name) { return parent+"/"+pointerToken(name); }

void readTracks(ReferenceReader& clip,std::vector<ClipTrack>& out,const Names& nodes)
{
    if (const Json* tracks=member(clip.root,"tracks")) {
        if (!tracks->is_array()) clip.unchecked("/tracks",*tracks);
        else for (std::size_t i=0;i<tracks->size();++i) {
            const auto& track=(*tracks)[i];
            const auto key="/tracks/"+std::to_string(i);
            const Json* node=member(track,"node");
            if (!node || !node->is_string()) {
                // Its keyframes never name a node.
                if (!track.is_object()) clip.unchecked(key,track);
                else if (node) clip.unchecked(key+"/node",*node);
                continue;
            }
            const auto name=node->get<std::string>();
            clip.use(key,name);
            if (!nodes.contains(name)) continue;
            const Json* property=member(track,"property");
            out.push_back({int(i),name,!property ? "" : property->is_string() ? property->get<std::string>() : property->dump()});
        }
    }
    clip.stray("node");
}

struct ActorClips { std::string rig; std::map<std::string,std::vector<std::string>> plays; };
// A string anywhere else that is the path of one of the clips, or an empty pointer.
std::string strayClip(const Json& part,const std::string& pointer,const Names& clips,const std::set<std::string>& known)
{
    if (part.is_string()) return !known.contains(pointer) && clips.contains(assetPath(part.get<std::string>())) ? pointer : std::string{};
    if (part.is_object()) {
        for (const auto& [name,value] : part.items()) if (auto found=strayClip(value,at(pointer,name),clips,known); !found.empty()) return found;
    } else if (part.is_array()) for (std::size_t i=0;i<part.size();++i)
        if (auto found=strayClip(part[i],pointer+"/"+std::to_string(i),clips,known); !found.empty()) return found;
    return {};
}
ActorClips readActor(const ReferenceReader& actor,const Names& clips,ReferenceReport& out)
{
    ActorClips result;
    std::set<std::string> known;
    if (const Json* animations=member(actor.root,"animations"); animations && animations->is_object())
        for (const auto& [name,animation] : animations->items()) if (animation.is_object())
            for (const auto& [facing,mapping] : animation.items()) if (const Json* clip=member(mapping,"clip"); clip && clip->is_string()) {
                const auto pointer=at(at("/animations",name),facing)+"/clip";
                known.insert(pointer);
                if (const auto path=assetPath(clip->get<std::string>()); clips.contains(path)) result.plays[path].push_back(pointer);
            }
    if (const auto stray=strayClip(actor.root,"",clips,known); !stray.empty()) out.unreadable.push_back({actor.path,stray});
    else if (const Json* rig=member(actor.root,"rig")) {
        if (rig->is_string()) result.rig=assetPath(rig->get<std::string>());
        else if (!result.plays.empty()) out.unreadable.push_back({actor.path,"/rig"});
    }
    return result;
}

// The runtime's view of the project with these texts in place of the documents.
struct Runtime {
    const Session& owner;
    const std::map<std::string,std::string>& texts;
    std::span<const std::byte> bytes(const AssetPath& p) const
    {
        const auto it=texts.find(p.string());
        return std::as_bytes(std::span(it==texts.end() ? owner.source(p.string()) : it->second));
    }
    template<class T> static Result<std::shared_ptr<const T>> share(Result<T> value)
    {
        if (!value) return std::unexpected(value.error());
        return std::make_shared<const T>(std::move(*value));
    }
    auto rig(const AssetPath& p) const { return share(animation::decodeRig(bytes(p),p.view(),imageSource(owner),sheetSource(owner))); }
    auto clip(const AssetPath& p) const { return share(animation::decodeKeyframeClip(bytes(p),p.view(),imageSource(owner),sheetSource(owner))); }
    Status clipAlone(const std::string& path) const
    {
        const auto name=AssetPath::parse(path);
        if (!name) return std::unexpected(name.error());
        const auto read=clip(*name);
        return read ? Status{} : Status(std::unexpected(read.error()));
    }
    Status fits(const std::string& rigPath,const std::string& path) const
    {
        const auto rigName=AssetPath::parse(rigPath),name=AssetPath::parse(path);
        if (!rigName || !name) return reject("Choose a path in the project.");
        const auto frame=rig(*rigName);
        if (!frame) return std::unexpected(frame.error());
        auto moves=clip(*name);
        if (!moves) return std::unexpected(moves.error());
        const auto bound=animation::bindClip(**frame,std::move(*moves),rigPath,path);
        return bound ? Status{} : Status(std::unexpected(bound.error()));
    }
    Status actor(const std::string& path) const
    {
        const auto name=AssetPath::parse(path);
        if (!name) return std::unexpected(name.error());
        const auto read=room::decodeActorResource(bytes(*name),path,
            [&](const AssetPath& p) { return share(animation::decodeAnimationResource(bytes(p),p.view(),imageSource(owner),sheetSource(owner))); },
            {[&](const AssetPath& p) { return rig(p); },[&](const AssetPath& p) { return clip(p); }});
        return read ? Status{} : Status(std::unexpected(read.error()));
    }
};

// The clip with its tracks on other nodes. A name without a new one loses its tracks.
Result<Json> retarget(const Session& owner,const AffectedClip& clip,const std::map<std::string,std::string>& next)
{
    Json root=roomSource(owner.source(clip.path));
    Json& tracks=root["tracks"];
    const auto titled=[&](const std::string& text) { return reject(fileOf(clip.path)+" "+text); };
    std::set<int> changed;
    for (auto it=clip.tracks.rbegin();it!=clip.tracks.rend();++it) {
        const auto name=next.find(it->node);
        if (name!=next.end()) { tracks[std::size_t(it->index)]["node"]=name->second; continue; }
        tracks.erase(std::size_t(it->index));
    }
    for (const auto& track : clip.tracks) if (const auto name=next.find(track.node); name!=next.end() && name->second!=track.node) {
        const auto same=std::ranges::count_if(tracks,[&](const Json& other) {
            const Json *node=member(other,"node"),*property=member(other,"property");
            return node && *node==name->second && property && *property==track.property;
        });
        if (same>1) return titled("already has a track for the "+track.property+" of '"+name->second+"'. Choose another name or node.");
    }
    return root;
}
} // namespace

const AffectedClip* ClipReport::find(std::string_view path) const
{
    const auto it=std::ranges::find(clips,path,&AffectedClip::path);
    return it==clips.end() ? nullptr : &*it;
}
ClipReport affectedClips(const Session& owner,const std::string& rig,const Names& nodes)
{
    ClipReport out;
    if (nodes.empty()) return out;
    std::map<std::string,AffectedClip> found;
    static_cast<ReferenceReport&>(out)=inspectResources(owner,{nodes.begin(),nodes.end()},nodes,{Kind::Clip},[&](ReferenceReader& reader) {
        std::vector<ClipTrack> tracks;
        readTracks(reader,tracks,nodes);
        if (!tracks.empty()) found[reader.path]={AffectedClip::Unbound,reader.path,std::move(tracks),{},{}};
    });
    Names paths;
    std::vector<std::string> files;
    for (const auto& entry : found) { paths.insert(entry.first); files.push_back(fileOf(entry.first)); }
    std::vector<UncheckedResource> actors;
    auto report=inspectResources(owner,files,{},{Kind::Actor},[&](ReferenceReader& reader) {
        ReferenceReport gaps;
        const auto actor=readActor(reader,paths,gaps);
        actors.insert(actors.end(),gaps.unreadable.begin(),gaps.unreadable.end());
        for (const auto& [clip,mappings] : actor.plays)
            (actor.rig==rig ? found[clip].users : found[clip].others).push_back({reader.path,actor.rig,mappings});
    });
    for (const auto* list : {&report.unreadable,&actors}) out.unreadable.insert(out.unreadable.end(),list->begin(),list->end());
    out.conflicts.insert(out.conflicts.end(),report.conflicts.begin(),report.conflicts.end());
    for (auto& [path,clip] : found) {
        if (clip.users.empty() && !clip.others.empty()) continue;
        clip.standing=clip.users.empty() ? AffectedClip::Unbound : clip.others.empty() ? AffectedClip::Own : AffectedClip::Shared;
        out.clips.push_back(std::move(clip));
    }
    return out;
}
std::string copyOfClip(const Session& owner,const std::string& clip,const std::string& rig)
{
    const auto end=suffix(Kind::Clip);
    const auto stem=[](const std::string& path,const std::string& tail) { return path.ends_with(tail) ? path.substr(0,path.size()-tail.size()) : path; };
    const auto base=stem(clip,end)+"_"+stem(fileOf(rig),suffix(Kind::Rig));
    return freeName(base,[&](const std::string& name) {
        return std::ranges::any_of(owner.index(),[&](const auto& entry) { return fold(entry.first)==fold(name+end); }) || owner.documents().contains(name+end);
    })+end;
}

Status publishRig(Session& owner,const std::string& rig,std::string text,const Names& nodes,const std::map<std::string,std::string>& renamed,
                  const std::vector<std::string>& removed,const ClipResolution& how)
{
    Names names(removed.begin(),removed.end());
    for (const auto& entry : renamed) names.insert(entry.first);
    if (names.empty()) return owner.edit(rig,std::move(text));
    const auto report=affectedClips(owner,rig,names);
    if (auto known=checkReferences(report,how.ignoreUnreadable); !known) return known;

    auto next=renamed;
    for (const auto& name : removed) if (const auto it=how.replace.find(name); it!=how.replace.end()) {
        if (how.discard.contains(name)) return reject("Either move or delete the tracks of '"+name+"'.");
        if (!nodes.contains(it->second)) return reject("Choose a node that stays in the rig instead of '"+it->second+"'.");
        next[name]=it->second;
    }
    // A decision is only worth something for the situation that it was made in.
    const auto settled=[&](const std::string& path,AffectedClip::Standing standing) {
        const auto* clip=report.find(path);
        return clip && clip->standing==standing;
    };
    for (const auto& entry : how.copies) if (!settled(entry.first,AffectedClip::Shared)) return reject("The use of "+entry.first+" changed. Check the affected clips again.");
    for (const auto& entry : how.unbound) if (!settled(entry.first,AffectedClip::Unbound)) return reject("The use of "+entry.first+" changed. Check the affected clips again.");

    // All of them at once, because every one needs another answer.
    std::vector<std::string> emptied;
    for (const auto& clip : report.clips) {
        const auto choice=how.unbound.find(clip.path);
        if (clip.standing==AffectedClip::Unbound && (choice==how.unbound.end() || !choice->second)) continue;
        const auto root=roomSource(owner.source(clip.path));
        if (clip.tracks.size()==root["tracks"].size() && std::ranges::all_of(clip.tracks,[&](const ClipTrack& track) { return how.discard.contains(track.node); }))
            emptied.push_back(fileOf(clip.path));
    }
    if (!emptied.empty()) return reject(joined(emptied)+" would have no tracks left. Choose another node for the tracks, or delete "+
                                        (emptied.size()==1 ? "the clip" : "these clips")+" first.");

    std::map<std::string,std::string> changes{{rig,std::move(text)}},created;
    std::map<std::string,Json> actors;
    std::map<std::string,std::string> result; // Affected clip -> where its changed tracks are.
    for (const auto& clip : report.clips) {
        auto target=clip.path;
        if (clip.standing==AffectedClip::Unbound) {
            const auto choice=how.unbound.find(clip.path);
            if (choice==how.unbound.end()) return reject("No actor plays "+clip.path+", but it has tracks for '"+clip.tracks.front().node+"'. Decide whether it changes too.");
            if (!choice->second) continue;
        }
        for (const auto& track : clip.tracks) if (!next.contains(track.node) && !how.discard.contains(track.node))
            return reject("'"+track.node+"' is animated by "+clip.path+". Decide what happens to its tracks first.");
        if (clip.standing==AffectedClip::Shared) {
            const auto copy=how.copies.find(clip.path);
            if (copy==how.copies.end()) return reject(clip.path+" is also used by "+clip.others.front().actor+". Make a copy for this rig first.");
            target=copy->second;
        }
        auto value=retarget(owner,clip,next);
        if (!value) return std::unexpected(value.error());
        auto edited=editedResource(owner,clip.path,*value);
        if (!edited) return std::unexpected(edited.error());
        result[clip.path]=target;
        if (clip.standing!=AffectedClip::Shared) { changes[clip.path]=std::move(*edited); continue; }
        if (classify(target)!=Kind::Clip || !created.emplace(target,std::move(*edited)).second)
            return reject("Choose a new name that ends in "+suffix(Kind::Clip)+" for the copy of "+clip.path+".");
        for (const auto& user : clip.users) {
            auto actor=actors.find(user.actor);
            if (actor==actors.end()) actor=actors.emplace(user.actor,roomSource(owner.source(user.actor))).first;
            for (const auto& mapping : user.mappings) actor->second[Json::json_pointer(mapping)]=target;
        }
    }
    for (const auto& [path,value] : actors) {
        auto edited=editedResource(owner,path,value);
        if (!edited) return std::unexpected(edited.error());
        changes[path]=std::move(*edited);
    }

    auto all=changes;
    all.insert(created.begin(),created.end());
    const std::map<std::string,std::string> nothing;
    const Runtime was{owner,nothing},is{owner,all};
    std::set<std::string> players;
    for (const auto& [path,target] : result) {
        const auto& clip=*report.find(path);
        if (was.clipAlone(path)) if (auto good=is.clipAlone(target); !good) return good;
        if (clip.standing!=AffectedClip::Unbound && was.fits(rig,path)) if (auto good=is.fits(rig,target); !good) return good;
        for (const auto& user : clip.users) players.insert(user.actor);
    }
    for (const auto& actor : players) if (was.actor(actor)) if (auto good=is.actor(actor); !good) return good;
    return owner.editTogether(changes,created);
}
} // namespace schuimm::editor::visual

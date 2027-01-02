#include "Editor/Rigs.h"
#include "Animation/NodeValueDecoder.h" // The reader of the runtime itself, so that both accept the same values.
#include "Animation/RigLoader.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>
#include <numeric>
#include <ranges>

namespace schuimm::editor::visual {
using json::Json;
using namespace values;
using animation::NodeProperty;
namespace {
constexpr NodeProperty restProperties[]={NodeProperty::Position,NodeProperty::Rotation,NodeProperty::Scale,NodeProperty::Opacity,
    NodeProperty::Tint,NodeProperty::Visible,NodeProperty::FlipX,NodeProperty::FlipY,NodeProperty::DrawOrder};
bool vector(NodeProperty property) { return property==NodeProperty::Position || property==NodeProperty::Scale; }
// Whether the property decides where the node is.
bool places(NodeProperty p) { return vector(p) || p==NodeProperty::Rotation || p==NodeProperty::FlipX || p==NodeProperty::FlipY; }
Json defaultOf(NodeProperty property)
{
    switch (property) {
    case NodeProperty::Position: return Json::array({0,0});
    case NodeProperty::Scale: return Json::array({1,1});
    case NodeProperty::Opacity: return 1;
    case NodeProperty::Tint: return "#FFFFFF";
    case NodeProperty::Visible: return true;
    case NodeProperty::FlipX:
    case NodeProperty::FlipY: return false;
    default: return 0;
    }
}
std::string textAt(const Json& entry,const char* key)
{
    const Json* value=member(entry,key);
    return value && value->is_string() ? value->get<std::string>() : std::string{};
}
std::string nameOf(const Json& entry) { return textAt(entry,"name"); }

// How the nodes of a list are attached, whatever else is wrong with them. A name that is used twice means
// the first node that has it.
struct Links {
    std::map<std::string,int> byName;
    std::vector<int> parent;  // As written, -1 without one that exists.
    std::vector<bool> cyclic; // Part of a cycle, not only below one.
    std::vector<bool> rooted;
    std::vector<int> depth;   // Along `above`.
    int above(int i) const { return cyclic[std::size_t(i)] ? -1 : parent[std::size_t(i)]; }
    explicit Links(const Json& nodes)
    {
        const auto n=nodes.size();
        for (std::size_t i=0;i<n;++i) if (auto name=nameOf(nodes[i]); !name.empty()) byName.emplace(std::move(name),int(i));
        parent.assign(n,-1);
        cyclic.assign(n,false);
        rooted.assign(n,false);
        depth.assign(n,0);
        for (std::size_t i=0;i<n;++i) if (const auto it=byName.find(textAt(nodes[i],"parent")); it!=byName.end()) parent[i]=it->second;
        std::vector<int> walk(n,0); // The walk that came here first.
        for (std::size_t i=0;i<n;++i) {
            int at=int(i);
            while (at>=0 && !walk[std::size_t(at)]) { walk[std::size_t(at)]=int(i)+1; at=parent[std::size_t(at)]; }
            if (at>=0 && walk[std::size_t(at)]==int(i)+1 && !cyclic[std::size_t(at)])
                for (int c=at;!cyclic[std::size_t(c)];c=parent[std::size_t(c)]) cyclic[std::size_t(c)]=true;
        }
        for (std::size_t i=0;i<n;++i) {
            std::vector<int> chain;
            int at=int(i);
            while (at>=0 && !depth[std::size_t(at)]) { chain.push_back(at); at=above(at); }
            for (;!chain.empty();chain.pop_back()) {
                const int node=chain.back(),up=above(node);
                depth[std::size_t(node)]=up<0 ? 1 : depth[std::size_t(up)]+1;
                rooted[std::size_t(node)]=up<0 ? !cyclic[std::size_t(node)] && !member(nodes[std::size_t(node)],"parent") : bool(rooted[std::size_t(up)]);
            }
        }
    }
    // The nodes and everything below them, also through a cycle.
    Indices branch(const Indices& chosen) const
    {
        std::vector<std::vector<int>> below(parent.size());
        for (std::size_t i=0;i<parent.size();++i) if (parent[i]>=0) below[std::size_t(parent[i])].push_back(int(i));
        Indices out=chosen;
        std::vector<int> next(chosen.begin(),chosen.end());
        while (!next.empty()) {
            const int i=next.back();
            next.pop_back();
            for (int child : below[std::size_t(i)]) if (out.insert(child).second) next.push_back(child);
        }
        return out;
    }
    // Without the nodes that are below another one.
    Indices topmost(const Indices& chosen) const
    {
        Indices out;
        for (int i : chosen) {
            bool covered=false;
            for (int up=above(i);up>=0 && !covered;up=above(up)) covered=chosen.contains(up);
            if (!covered) out.insert(i);
        }
        return out;
    }
};

struct Projection { RigView out; }; // Exists before the base that fills it.
struct Projector : Projection, ArtworkProjector {
    Projector(const Session& session,SheetStore& sheets,Trace& log) : ArtworkProjector(session,sheets,log,out.aliases,out.issues,out.malformed) {}

    void problem(RigNodeView& node,const std::string& id,std::string message)
    {
        if (node.defect.empty()) node.defect=message;
        add(node.key,node.key,id,std::move(message));
    }
    void value(const Json& entry,NodeProperty property,RigNodeView& node)
    {
        const std::string name=animation::nodePropertyName(property);
        const Json* written=member(entry,name.c_str());
        if (!written) return;
        animation::KeyValue read;
        if (readNodeValue(reader(),property,*written,name,read)) { applyNodeValue(property,read,node.rest); return; }
        if (places(property)) node.placeable=false;
        auto failed=[&](const std::string& id,const Json& tried) {
            animation::KeyValue ignored;
            const auto status=readNodeValue(reader(),property,tried,name,ignored);
            if (!status) problem(node,id,reason(status.error()));
        };
        if (!vector(property)) {
            failed(name+"="+written->dump(),*written);
            unusable(node.key+"/"+name,written);
            return;
        }
        // Every component on its own.
        std::vector<ValuePart> parts(2);
        if (!written->is_array()) failed(name+"="+written->dump(),*written);
        else {
            for (std::size_t i=0;i<2;++i) {
                const char* axis=i ? "y" : "x";
                if (i>=written->size() || (*written)[i].is_null()) {
                    problem(node,json::element(name,i),name+": the "+axis+" is missing");
                    continue;
                }
                const auto& part=(*written)[i];
                Json alone=defaultOf(property);
                alone[i]=part;
                parts[i]={readNodeValue(reader(),property,alone,name,read) ? ValuePart::Valid : ValuePart::Invalid,part.is_string() ? part.get<std::string>() : part.dump()};
                if (parts[i].state==ValuePart::Invalid) failed(json::element(name,i)+"="+part.dump(),alone);
            }
            if (written->size()>2) problem(node,name+":extra",name+": expected 2 values, found "+std::to_string(written->size())+". Remove the others in JSON.");
        }
        malformed[node.key+"/"+name]=std::move(parts);
    }
    void node(const Json& entry,const Links& links,RigNodeView& node)
    {
        if (!entry.is_object()) {
            node.placeable=false;
            problem(node,"node="+entry.dump(),"A node must be an object.");
            return;
        }
        for (const auto& item : entry.items()) if (item.key()!="name" && item.key()!="parent" && item.key()!="sprite" && !animation::parseNodeProperty(item.key()))
            problem(node,"unknown-"+item.key(),item.key()+": unknown property");
        std::string read;
        const Json* name=member(entry,"name");
        node.name=nameOf(entry);
        if (!name) problem(node,"name=","name: missing required property");
        else if (auto status=reader().readIdentifier(*name,"name",read); !status) problem(node,"name="+name->dump(),reason(status.error()));
        else if (links.byName.at(node.name)!=node.index)
            problem(node,"duplicate="+node.name,"Another node is also named '"+node.name+"'. Its children belong to the first one.");
        if (const auto* part=member(entry,"name"); !part || !reader().readIdentifier(*part,"name",read)) unusable(node.key+"/name",part);
        if (const Json* parent=member(entry,"parent")) {
            node.parent=textAt(entry,"parent");
            const auto i=std::size_t(node.index);
            if (auto status=reader().readIdentifier(*parent,"parent",read); !status && links.parent[i]<0) problem(node,"parent="+parent->dump(),reason(status.error()));
            else if (links.parent[i]<0) problem(node,"parent="+parent->dump(),"Unknown parent '"+node.parent+"'.");
            else if (links.cyclic[i]) problem(node,"cycle",links.parent[i]==node.index ? "'"+node.name+"' cannot be its own parent." :
                "The parents of '"+node.name+"' lead back to itself. Choose another parent.");
            if (links.parent[i]<0) unusable(node.key+"/parent",parent);
        }
        if (const Json* sprite=member(entry,"sprite")) {
            node.artwork=true;
            if (!sprite->is_object()) problem(node,"sprite="+sprite->dump(),"The artwork must be an object.");
            else {
                for (const auto& item : sprite->items()) if (!std::ranges::contains(std::initializer_list<std::string_view>{"sheet","sprite","image","source","pivot"},std::string_view(item.key())))
                    problem(node,"sprite-unknown-"+item.key(),"sprite."+item.key()+": unknown property");
                const auto wrong=artwork(*sprite,node.key,node.key+"/sprite",node);
                if (node.defect.empty()) node.defect=wrong;
            }
        }
        for (const auto property : restProperties) value(entry,property,node);
    }
    RigView read(const Json& root)
    {
        if (!root.is_object()) return {};
        out.readable=true;
        int version=0;
        if (auto status=reader().readVersion(root,"rig",1,animation::rigVersion,version); !status) add("","","version",reason(status.error()));
        known("","",root,{"version","spritesheets","nodes"});
        readAliases(root);
        const Json* nodes=member(root,"nodes");
        if (!nodes || (nodes->is_array() && nodes->empty())) { out.incomplete="Add a node to start this rig."; return std::move(out); }
        if (!nodes->is_array()) { add("","","nodes","nodes: expected an array."); return std::move(out); }
        limit("","nodes-count",nodes->size(),animation::maxRigNodes,"A rig has at most "+std::to_string(animation::maxRigNodes)+" nodes, found "+std::to_string(nodes->size())+".");
        const Links links(*nodes);
        out.nodes.reserve(nodes->size());
        for (std::size_t i=0;i<nodes->size();++i) {
            RigNodeView view;
            view.index=int(i);
            view.key=nodeKey(int(i));
            view.depth=links.depth[i];
            view.rooted=links.rooted[i];
            if (const int up=links.above(int(i)); up>=0) view.above=up;
            node((*nodes)[i],links,view);
            const auto before=issues.size();
            limit(view.key,"depth",std::uint64_t(view.depth),animation::maxRigDepth,"'"+view.title()+"' is "+std::to_string(view.depth)+
                " levels deep. A rig has at most "+std::to_string(animation::maxRigDepth)+" levels.");
            if (issues.size()>before && view.defect.empty()) view.defect=issues.back().message;
            out.nodes.push_back(std::move(view));
        }
        return std::move(out);
    }
};
} // namespace

std::string RigNodeView::title() const { return name.empty() ? "Node "+std::to_string(index+1) : name; }
std::string nodeKey(int index) { return std::string(rigNodes)+"/"+std::to_string(index); }
const ValuePart* RigView::part(const std::string& pointer,std::size_t i) const
{
    const auto it=malformed.find(pointer);
    return it==malformed.end() || i>=it->second.size() ? nullptr : &it->second[i];
}
const RigNodeView* RigView::node(std::string_view key) const
{
    const auto start=std::string(rigNodes)+"/";
    if (!key.starts_with(start)) return nullptr;
    key.remove_prefix(start.size());
    std::size_t index=0;
    const auto parsed=std::from_chars(key.data(),key.data()+key.size(),index);
    return parsed.ec==std::errc{} && parsed.ptr==key.data()+key.size() && index<nodes.size() ? &nodes[index] : nullptr;
}
const RigNodeView* RigView::named(std::string_view name) const
{
    const auto it=std::ranges::find(nodes,name,&RigNodeView::name);
    return name.empty() || it==nodes.end() ? nullptr : &*it;
}
std::vector<int> RigView::children(std::optional<int> parent) const
{
    std::vector<int> out;
    for (const auto& node : nodes) if (node.above==parent) out.push_back(node.index);
    return out;
}
Indices branchOf(const RigView& view,const Indices& chosen)
{
    std::vector<std::vector<int>> below(view.nodes.size());
    for (const auto& node : view.nodes) if (node.above) below[std::size_t(*node.above)].push_back(node.index);
    Indices out;
    std::vector<int> next(chosen.begin(),chosen.end());
    while (!next.empty()) {
        const int i=next.back();
        next.pop_back();
        if (i<0 || std::size_t(i)>=below.size() || !out.insert(i).second) continue;
        next.insert(next.end(),below[std::size_t(i)].begin(),below[std::size_t(i)].end());
    }
    return out;
}
RoomTree rigTree(const RigView& view)
{
    RoomTree tree;
    auto add=[&](NodeKind kind,const std::string& key,const std::string& parent,const std::string& label,bool bad) {
        tree.lookup.emplace(key,tree.rows.size());
        RoomNode node{kind,key,parent,key,label};
        node.malformed=bad;
        tree.rows.push_back(std::move(node));
    };
    if (!view.aliases.empty()) {
        add(NodeKind::Collection,artworkAliases,"","Spritesheets",false);
        for (const auto& alias : view.aliases) add(NodeKind::RigAlias,alias.key,artworkAliases,alias.name,!alias.defect.empty());
    }
    add(NodeKind::Collection,rigNodes,"","Nodes",false);
    // Parents come first, whatever their place in the file. No recursion: a broken rig can be any depth.
    std::vector<std::vector<int>> below(view.nodes.size());
    std::vector<int> next;
    for (const auto& node : std::views::reverse(view.nodes)) (node.above ? below[std::size_t(*node.above)] : next).push_back(node.index);
    while (!next.empty()) {
        const auto& node=view.nodes[std::size_t(next.back())];
        next.pop_back();
        add(NodeKind::RigNode,node.key,node.above ? nodeKey(*node.above) : rigNodes,node.title(),!node.defect.empty());
        if (node.artwork && node.rest.drawOrder) tree.rows.back().note="("+std::to_string(node.rest.drawOrder)+")";
        const auto& children=below[std::size_t(node.index)];
        next.insert(next.end(),children.begin(),children.end());
    }
    return tree;
}
std::map<std::string,std::string> followRig(const RoomTree& before,const RoomTree& after)
{
    struct Rows {
        std::map<std::string,const RoomNode*> byKey;
        std::map<std::string,std::pair<int,const RoomNode*>> byName; // Only names that somebody gave.
        Rows(const RoomTree& tree,NodeKind kind)
        {
            for (const auto& row : tree.rows) if (row.kind==kind) {
                byKey.emplace(row.key,&row);
                if (!json::isValidIdentifier(row.label)) continue;
                auto& entry=byName[row.label];
                ++entry.first;
                entry.second=&row;
            }
        }
        const RoomNode* only(const std::string& name) const
        {
            const auto it=byName.find(name);
            return it==byName.end() || it->second.first!=1 ? nullptr : it->second.second;
        }
    };
    std::map<std::string,std::string> out;
    for (const auto& row : before.rows) if (row.kind==NodeKind::Collection && after.lookup.contains(row.key)) out.emplace(row.key,row.key);
    const Rows was(before,NodeKind::RigNode),is(after,NodeKind::RigNode);
    std::size_t differ=0;
    if (was.byKey.size()==is.byKey.size()) for (const auto& [key,row] : was.byKey) {
        const auto same=is.byKey.find(key);
        differ+=same==is.byKey.end() || same->second->label!=row->label;
    }
    for (const auto& [key,row] : was.byKey) {
        if (was.byKey.size()==is.byKey.size() && differ<=1) { out.emplace(key,key); continue; }
        const auto* now=was.only(row->label) ? is.only(row->label) : nullptr;
        if (now) out.emplace(key,now->key);
    }
    // The key of a spritesheet has its name.
    std::set<std::string> fresh;
    std::vector<std::string> gone;
    for (const auto& row : after.rows) if (row.kind==NodeKind::RigAlias) fresh.insert(row.key);
    for (const auto& row : before.rows) if (row.kind==NodeKind::RigAlias) {
        if (fresh.erase(row.key)) out.emplace(row.key,row.key);
        else gone.push_back(row.key);
    }
    if (gone.size()==1 && fresh.size()==1) out.emplace(gone.front(),*fresh.begin());
    return out;
}
RigView readRig(const Session& owner,const std::string& path,SheetStore& store)
{
    Trace trace;
    return Projector(owner,store,trace).read(roomSource(owner.source(path)));
}
Result<animation::Rig> decodeRigSource(const Session& owner,const std::string& path,std::string_view text)
{
    return animation::decodeRig(std::as_bytes(std::span(text)),path,imageSource(owner),sheetSource(owner));
}
RigPreview previewRig(const RigView& view)
{
    RigPreview out;
    std::vector<std::size_t> order(view.nodes.size());
    std::iota(order.begin(),order.end(),std::size_t{0});
    std::ranges::stable_sort(order,{},[&](std::size_t i) { return view.nodes[i].depth; });
    std::vector<bool> shown(view.nodes.size(),false);
    for (const auto i : order) {
        const auto& node=view.nodes[i];
        shown[i]=node.rooted && node.placeable && (!node.above || shown[std::size_t(*node.above)]);
    }
    std::vector<std::size_t> place(view.nodes.size());
    for (const auto& node : view.nodes) if (shown[std::size_t(node.index)]) {
        place[std::size_t(node.index)]=out.nodes.size();
        out.nodes.push_back(node.index);
    }
    for (const int i : out.nodes) {
        const auto& node=view.nodes[std::size_t(i)];
        animation::RigNode entry;
        entry.name=node.name;
        if (node.above) entry.parent=place[std::size_t(*node.above)];
        entry.depth=std::size_t(node.depth);
        entry.restSprite=node.drawing;
        entry.rest=node.rest;
        out.rig.nodes.push_back(std::move(entry));
    }
    for (const auto i : order) if (shown[i]) out.rig.evaluationOrder.push_back(place[i]);
    return out;
}

RigScene::RigScene(const RigView& view) : places(view.nodes.size(),-1)
{
    auto preview=previewRig(view);
    rig=std::move(preview.rig);
    nodes=std::move(preview.nodes);
    for (std::size_t i=0;i<nodes.size();++i) places[std::size_t(nodes[i])]=int(i);
    evaluate();
}
void RigScene::evaluate()
{
    pose.evaluate(rig,{});
    drawn.clear();
    for (const auto i : pose.drawOrder()) {
        const auto& node=pose.nodes()[i];
        drawn.push_back({nodes[i],node.local.sprite,pose.spriteTransform(i),node.opacity,node.tint});
    }
}
const animation::EvaluatedNode* RigScene::evaluated(int node) const
{
    if (node<0 || std::size_t(node)>=places.size() || places[std::size_t(node)]<0) return nullptr;
    return &pose.nodes()[std::size_t(places[std::size_t(node)])];
}
std::optional<Vec2> RigScene::origin(int node) const
{
    const auto* at=evaluated(node);
    if (!at || !at->valid) return {};
    return Vec2{at->world.tx,at->world.ty};
}
namespace {
std::array<Vec2,4> quadOf(const animation::SpriteDefinition& sprite,const Transform2D& place)
{
    const float w=float(sprite.source.width),h=float(sprite.source.height);
    return {place.apply({}),place.apply({w,0}),place.apply({w,h}),place.apply({0,h})};
}
} // namespace
std::optional<std::array<Vec2,4>> RigScene::outline(int node) const
{
    const auto* at=evaluated(node);
    if (!at || !at->valid || !at->local.sprite) return {};
    return quadOf(*at->local.sprite,pose.spriteTransform(std::size_t(places[std::size_t(node)])));
}
std::optional<Transform2D> RigScene::world(int node) const
{
    const auto* at=evaluated(node);
    return at && at->valid ? std::optional(at->world) : std::nullopt;
}
void RigScene::place(const std::map<int,animation::NodeValues>& values)
{
    for (const auto& [node,value] : values) if (evaluated(node)) rig.nodes[std::size_t(places[std::size_t(node)])].rest=value;
    evaluate();
}
std::string RigScene::absence(int node) const
{
    const auto* at=evaluated(node);
    if (!at) return "Not on the canvas until its place, or that of a node above it, is repaired.";
    if (!at->valid) return "Too large or too far away for the game.";
    if (!at->local.sprite) return {};
    if (!at->visible) {
        std::optional<std::size_t> i=std::size_t(places[std::size_t(node)]);
        while (i && pose.nodes()[*i].local.visible) i=rig.nodes[*i].parent;
        return !i || places[std::size_t(node)]==int(*i) ? "Not visible in the game." : "Not visible in the game, because of "+rig.nodes[*i].name+".";
    }
    if (at->opacity<=0) return "Fully transparent.";
    if (std::ranges::find(drawn,node,&Part::node)==drawn.end()) return "Too large or too far away for the game.";
    return at->world.determinant()==0 ? "Without a size, because of a scale of 0." : "";
}
RectF RigScene::bounds() const
{
    Vec2 low{},high{};
    auto include=[&](Vec2 p) {
        low={std::min(low.x,p.x),std::min(low.y,p.y)};
        high={std::max(high.x,p.x),std::max(high.y,p.y)};
    };
    for (const auto& node : pose.nodes()) if (node.valid) include({node.world.tx,node.world.ty});
    if (const auto art=pose.bounds()) { include({art->x,art->y}); include({art->x+art->width,art->y+art->height}); }
    return {low.x,low.y,high.x-low.x,high.y-low.y};
}
std::vector<int> RigScene::pick(Vec2 point,const Filter& filter) const
{
    struct Near { double distance; bool artwork; int depth, node; };
    std::vector<Near> close;
    if (filter.origins) for (const int node : nodes) if (const auto at=origin(node); at && !filter.skipped.contains(node))
        if (const double d=length(*at-point); d<=double(filter.reach)) {
            const auto i=std::size_t(places[std::size_t(node)]);
            close.push_back({d,rig.nodes[i].restSprite.has_value(),-int(rig.nodes[i].depth),node});
        }
    // Of nodes in one place, first the one that cannot be picked by its artwork, and a child before its parent.
    std::ranges::stable_sort(close,{},[](const Near& n) { return std::tuple(n.distance,n.artwork,n.depth); });
    std::vector<int> out;
    for (const auto& hit : close) out.push_back(hit.node);
    for (auto part=drawn.rbegin();part!=drawn.rend();++part) {
        if (filter.skipped.contains(part->node) || std::ranges::contains(out,part->node)) continue;
        const auto back=part->transform.inverse(); // None for artwork without a size.
        const auto p=back ? back->applyChecked(point) : std::nullopt;
        if (!p || p->x<0 || p->y<0 || p->x>=float(part->sprite->source.width) || p->y>=float(part->sprite->source.height)) continue;
        if (!filter.solid || filter.solid(*part->sprite,*p)) out.push_back(part->node);
    }
    return out;
}
Indices RigScene::within(Vec2 a,Vec2 b,const Filter& filter) const
{
    Indices out;
    const Vec2 low{std::min(a.x,b.x),std::min(a.y,b.y)},high{std::max(a.x,b.x),std::max(a.y,b.y)};
    for (const auto& part : drawn)
        if (!filter.skipped.contains(part.node) && part.transform.determinant()!=0 && quadIntersects(quadOf(*part.sprite,part.transform),low,high)) out.insert(part.node);
    if (filter.origins) for (const int node : nodes)
        if (const auto at=origin(node); at && !filter.skipped.contains(node) && at->x>=low.x && at->x<=high.x && at->y>=low.y && at->y<=high.y) out.insert(node);
    return out;
}
int markOf(const Indices& marked,const Indices& chosen)
{
    const auto count=std::ranges::count_if(chosen,[&](int i) { return marked.contains(i); });
    return !count ? 0 : std::size_t(count)==chosen.size() ? 1 : 2;
}
void toggleMark(Indices& marked,const Indices& chosen)
{
    const bool clear=markOf(marked,chosen)==1;
    for (int i : chosen) if (clear) marked.erase(i); else marked.insert(i);
}

std::optional<int> drawnNext(const RigView& view,int node,bool after)
{
    std::vector<int> drawn;
    for (const auto& entry : view.nodes) if (entry.artwork) drawn.push_back(entry.index);
    std::ranges::stable_sort(drawn,{},[&](int i) { return view.nodes[std::size_t(i)].rest.drawOrder; });
    const auto at=std::ranges::find(drawn,node)-drawn.begin(),other=after ? at+1 : at-1;
    if (at==std::ssize(drawn) || other<0 || other==std::ssize(drawn)) return std::nullopt;
    return drawn[std::size_t(other)];
}
Indices parentsFor(const RigView& view,const Indices& nodes)
{
    Indices out;
    const auto below=branchOf(view,nodes);
    for (const auto& node : view.nodes)
        if (!below.contains(node.index) && json::isValidIdentifier(node.name) && view.named(node.name)==&node) out.insert(node.index);
    return out;
}

// --- Dragging -------------------------------------------------------------------------------
namespace {
constexpr int scaleDigits=3, turnDigits=1;
constexpr double steadyTurn=15; // Degrees.
double rounded(double value,int digits)
{
    const double unit=std::pow(10.0,digits);
    return std::round(value*unit)/unit;
}
// A value that hardly differs from the written one stays as it is.
float settled(float before,double now,int digits)
{
    return std::abs(now-double(before))<std::pow(10.0,-digits)/2 ? before : float(rounded(now,digits));
}
Transform2D turnOf(const animation::NodeValues& values)
{
    animation::NodeValues only;
    only.rotation=values.rotation;
    return animation::nodeLocalTransform(only);
}
Vec2 mirrorOf(const animation::NodeValues& values) { return {values.flipX ? -1.f : 1.f,values.flipY ? -1.f : 1.f}; }
std::optional<Transform2D> parentWorld(const RigView& view,const RigScene& scene,int node)
{
    const auto above=view.nodes[std::size_t(node)].above;
    return above ? scene.world(*above) : std::optional(Transform2D{});
}
// From the rig into the parent. With a larger factor the pointer could not hit a value any more.
std::optional<Transform2D> usableInverse(const Transform2D& parent)
{
    constexpr float most=10000;
    const auto out=parent.inverse();
    if (!out || std::max({std::abs(out->a),std::abs(out->b),std::abs(out->c),std::abs(out->d)})>most) return std::nullopt;
    return *out;
}
} // namespace
std::optional<Vec2> positionUnder(const RigView& view,const RigScene& scene,std::optional<int> parent,Vec2 point)
{
    const auto world=parent ? scene.world(*parent) : std::optional(Transform2D{});
    const auto inverse=world ? usableInverse(*world) : std::nullopt;
    if (!inverse || (parent && std::size_t(*parent)>=view.nodes.size())) return std::nullopt;
    const auto at=inverse->apply(point);
    return Vec2{settled(0,double(at.x),2),settled(0,double(at.y),2)};
}
std::vector<RigHandle> scaleHandles(const RigView& view,const RigScene& scene,int node,float reach)
{
    std::vector<RigHandle> out;
    if (node<0 || std::size_t(node)>=view.nodes.size() || !scene.origin(node)) return out;
    const auto& entry=view.nodes[std::size_t(node)];
    const auto parent=parentWorld(view,scene,node);
    if (!parent || !usableInverse(*parent)) return out;
    const auto axes=*parent*animation::nodeLocalTransform({.position=entry.rest.position,.rotation=entry.rest.rotation});
    const auto scale=entry.rest.scale,mirror=mirrorOf(entry.rest);
    constexpr float least=.001f; // Of an arm that can be dragged.
    auto add=[&](Vec2 unit,Vec2 arm,int x,int y) {
        const bool useX=x && std::abs(unit.x)>least,useY=y && std::abs(unit.y)>least;
        if (!useX && !useY) return; // A corner works with one of them.
        out.push_back({axes.apply(arm),arm,unit,x!=0,y!=0});
    };
    if (const auto& art=entry.drawing) {
        const Vec2 size{float(art->source.width),float(art->source.height)};
        for (int y=-1;y<=1;++y) for (int x=-1;x<=1;++x) if (x || y) {
            const Vec2 corner{size.x*float(x+1)*.5f-art->pivot.x,size.y*float(y+1)*.5f-art->pivot.y};
            const Vec2 unit{corner.x*mirror.x,corner.y*mirror.y};
            add(unit,{unit.x*scale.x,unit.y*scale.y},x,y);
        }
        return out;
    }
    const auto along=[&](Vec2 direction) { const double n=length(axes.applyVector(direction)); return n>1e-6 ? float(double(reach)/n) : 0.f; };
    const Vec2 arm{along({1,0}),along({0,1})};
    const Vec2 unit{scale.x!=0 ? arm.x/scale.x : arm.x,scale.y!=0 ? arm.y/scale.y : arm.y};
    add(unit,{arm.x,0},1,0);
    add(unit,{0,arm.y},0,1);
    if (arm.x>0 && arm.y>0) add(unit,arm,1,1);
    return out;
}
Result<RigGesture> RigGesture::start(const RigView& view,const RigScene& scene,const Indices& nodes,Kind kind,Vec2 from,const RigHandle& handle)
{
    auto refuse=[](const std::string& why) { return makeError(ErrorCode::InvalidArgument,why); };
    if (nodes.empty()) return refuse("Select nodes first.");
    if (kind!=Kind::Move && nodes.size()!=1) return refuse("Select one node to rotate or scale it.");
    RigGesture out;
    out.what=kind;
    out.from=from;
    out.handle=handle;
    for (const int i : nodes) {
        if (i<0 || std::size_t(i)>=view.nodes.size()) return refuse("Select nodes first.");
        const auto& node=view.nodes[std::size_t(i)];
        bool carried=false;
        for (auto above=node.above;above && !carried;above=view.nodes[std::size_t(*above)].above) carried=nodes.contains(*above);
        if (carried) continue;
        const auto origin=scene.origin(i);
        const auto parent=parentWorld(view,scene,i);
        if (!origin || !parent) return refuse(node.title()+" has no usable place. Change it in Properties first.");
        const auto inverse=usableInverse(*parent);
        if (!inverse)
            return refuse(node.title()+" cannot be dragged, because the scale above it is 0 or almost 0. Use Properties.");
        // More decimals below a parent that enlarges.
        const double large=double(std::max({std::abs(parent->a),std::abs(parent->b),std::abs(parent->c),std::abs(parent->d),1.f}));
        if (out.subjects.empty()) out.anchor=*origin;
        out.subjects.push_back({i,node.rest,node.rest,*inverse,2+int(std::ceil(std::log10(large)))});
    }
    if (kind==Kind::Rotate) {
        const auto& s=out.subjects.front();
        const auto arm=s.toParent.apply(from)-s.before.position;
        out.angle=std::atan2(double(arm.y),double(arm.x));
    }
    return out;
}
void RigGesture::drag(Vec2 to,int spacing,bool steady)
{
    if (subjects.empty()) return;
    if (what==Kind::Move) {
        auto by=to-from;
        if (spacing>0 && by!=Vec2{}) by=Viewport::snap(anchor+by,spacing)-anchor;
        for (auto& s : subjects) {
            const auto local=s.toParent.applyVector(by);
            s.now.position={settled(s.before.position.x,double(s.before.position.x)+double(local.x),s.digits),
                            settled(s.before.position.y,double(s.before.position.y)+double(local.y),s.digits)};
        }
        return;
    }
    auto& s=subjects.front();
    if (what==Kind::Rotate) {
        const auto arm=s.toParent.apply(to)-s.before.position;
        if (length(arm)<1e-4) return; // No direction.
        const double next=std::atan2(double(arm.y),double(arm.x));
        // The short way from the last place, so that it can go round more than once.
        turned+=std::remainder(next-angle,2*std::numbers::pi)*180/std::numbers::pi;
        angle=next;
        double target=double(s.before.rotation)+turned;
        if (steady) target=std::round(target/steadyTurn)*steadyTurn;
        s.now.rotation=settled(s.before.rotation,std::clamp(target,-animation::maxNodeRotation,animation::maxNodeRotation),turnDigits);
        return;
    }
    // What the parent and the own rotation do is taken back, and only the scale is left.
    const auto back=turnOf(s.before).inverse();
    if (!back) return;
    const auto by=back->applyVector(s.toParent.applyVector(to-from));
    const auto before=s.before.scale;
    double x=double(before.x),y=double(before.y);
    const double squared=(handle.x ? double(handle.arm.x)*double(handle.arm.x) : 0)+(handle.y ? double(handle.arm.y)*double(handle.arm.y) : 0);
    if (((handle.x && handle.y) || steady) && squared>1e-6) {
        const double dot=(handle.x ? double(handle.arm.x)*double(by.x) : 0)+(handle.y ? double(handle.arm.y)*double(by.y) : 0);
        const double limit=animation::maxNodeScale/std::max({std::abs(x),std::abs(y),1e-9});
        const double factor=std::clamp(1+dot/squared,-limit,limit);
        x*=factor;
        y*=factor;
    } else {
        auto grow=[](double value,float unit,float by_) { return std::abs(unit)>.001f ? value+double(by_)/double(unit) : value; };
        if (handle.x) x=std::clamp(grow(x,handle.unit.x,by.x),-animation::maxNodeScale,animation::maxNodeScale);
        if (handle.y) y=std::clamp(grow(y,handle.unit.y,by.y),-animation::maxNodeScale,animation::maxNodeScale);
    }
    s.now.scale={settled(before.x,x,scaleDigits),settled(before.y,y,scaleDigits)};
}
bool RigGesture::changed() const { return std::ranges::any_of(subjects,[](const auto& s) { return s.now!=s.before; }); }
std::map<int,animation::NodeValues> RigGesture::values() const
{
    std::map<int,animation::NodeValues> out;
    for (const auto& s : subjects) out[s.node]=s.now;
    return out;
}
std::map<int,animation::NodeValues> RigGesture::original() const
{
    std::map<int,animation::NodeValues> out;
    for (const auto& s : subjects) out[s.node]=s.before;
    return out;
}
Status RigGesture::write(RigEdit& edit) const
{
    for (const auto& s : subjects) {
        auto set=[&](NodeProperty property,float before,float now,int digits,std::optional<std::size_t> part)->Status {
            if (before==now) return {};
            const double value=rounded(double(now),digits);
            return edit.set({s.node},property,value==std::floor(value) ? Json(std::int64_t(value)) : Json(value),part);
        };
        for (const auto& done : {set(NodeProperty::Position,s.before.position.x,s.now.position.x,s.digits,0),
                                 set(NodeProperty::Position,s.before.position.y,s.now.position.y,s.digits,1),
                                 set(NodeProperty::Rotation,s.before.rotation,s.now.rotation,turnDigits,{}),
                                 set(NodeProperty::Scale,s.before.scale.x,s.now.scale.x,scaleDigits,0),
                                 set(NodeProperty::Scale,s.before.scale.y,s.now.scale.y,scaleDigits,1)})
            if (!done) return done;
    }
    return {};
}

// --- Editing --------------------------------------------------------------------------------
RigEdit::RigEdit(const Session& s,std::shared_ptr<Document> d,std::shared_ptr<SheetStore> sheets)
    : ArtworkEdit(s,std::move(d),std::move(sheets),"Nodes")
{
    if (const Json* nodes=member(before,"nodes"); nodes && nodes->is_array())
        for (std::size_t i=0;i<nodes->size();++i) origins.push_back({int(i),false});
}
void RigEdit::eachArtwork(Json& value,const std::function<void(Json&)>& visit) const
{
    if (!member(value,"nodes") || !value["nodes"].is_array()) return;
    for (auto& node : value["nodes"]) if (member(node,"sprite") && node["sprite"].is_object()) visit(node["sprite"]);
}
std::string RigEdit::hiddenUse(const std::string& name) const
{
    const Json* nodes=member(root,"nodes");
    if (!nodes) return {};
    if (!nodes->is_array()) return mayUseSheet(*nodes,name) ? rigNodes : std::string{};
    for (std::size_t i=0;i<nodes->size();++i) {
        auto rest=(*nodes)[i];
        if (const Json* sprite=member(rest,"sprite"); sprite && usesSheet(*sprite,name)) rest.erase("sprite");
        if (mayUseSheet(rest,name)) return nodeKey(int(i));
    }
    return {};
}
Result<Json*> RigEdit::list(const Indices& wanted)
{
    if (!root.is_object()) return reject("Repair the JSON first.");
    if (!member(root,"nodes")) root["nodes"]=Json::array();
    Json& nodes=root["nodes"];
    if (!nodes.is_array()) return reject("Repair the nodes in JSON first.");
    if (!wanted.empty() && (*wanted.begin()<0 || std::size_t(*wanted.rbegin())>=nodes.size())) return reject("Select nodes of this rig.");
    for (int i : wanted) if (!nodes[std::size_t(i)].is_object()) return reject("Repair node "+std::to_string(i+1)+" in JSON first.");
    return &nodes;
}
Json* RigEdit::origin(int node)
{
    const int from=origins[std::size_t(node)].index;
    if (from<0) return nullptr;
    Json& entry=expected["nodes"][std::size_t(from)];
    return entry.is_object() ? &entry : nullptr;
}
namespace {
Result<std::string> parentName(const Json& nodes,const Links& links,int parent)
{
    const auto name=nameOf(nodes[std::size_t(parent)]);
    if (!json::isValidIdentifier(name)) return reject("Give the parent a valid name first.");
    if (links.byName.at(name)!=parent) return reject("Two nodes are named '"+name+"'. Rename one of them first.");
    return name;
}
bool hasNode(const Json& nodes,const std::string& name)
{
    return std::ranges::any_of(nodes,[&](const auto& entry) { return nameOf(entry)==name; });
}
// For names that the editor makes up. A node with the name of a missing parent would get its children.
bool spoken(const Json& nodes,const std::string& name)
{
    return std::ranges::any_of(nodes,[&](const auto& entry) { return nameOf(entry)==name || textAt(entry,"parent")==name; });
}
// arm_2 for a copy of arm, and arm_3 for a copy of arm_2.
std::string copyName(const Json& nodes,const std::string& original)
{
    auto base=json::isValidIdentifier(original) ? original : std::string("node");
    if (const auto end=base.find_last_not_of("0123456789"); end!=std::string::npos && end+1<base.size() && base[end]=='_' && end>0) base.resize(end);
    return freeName(base,[&](const auto& name) { return spoken(nodes,name); });
}
} // namespace
Result<int> RigEdit::add(std::optional<int> parent,const std::string& name,const std::optional<Artwork2D>& art)
{
    auto nodes=list(parent ? Indices{*parent} : Indices{});
    if (!nodes) return std::unexpected(nodes.error());
    if (!name.empty() && !json::isValidIdentifier(name)) return reject(std::string("Choose a node name. ")+identifierHint);
    if (!name.empty() && hasNode(**nodes,name)) return reject("This rig already has a node named '"+name+"'.");
    Json entry=Json::object();
    if (art) {
        Json sprite;
        if (auto done=writeArtwork(sprite,*art); !done) return std::unexpected(done.error());
        entry["sprite"]=std::move(sprite);
    }
    const auto base=!art ? std::string("node") : json::isValidIdentifier(art->sprite) ? art->sprite : aliasFrom(art->sprite.empty() ? art->image : art->sprite);
    entry["name"]=!name.empty() ? name : freeName(base,[&](const auto& n) { return spoken(**nodes,n); });
    if (parent) {
        const Links links(**nodes);
        auto above=parentName(**nodes,links,*parent);
        if (!above) return std::unexpected(above.error());
        if (std::size_t(links.depth[std::size_t(*parent)])>=animation::maxRigDepth)
            return reject("A rig has at most "+std::to_string(animation::maxRigDepth)+" levels.");
        entry["parent"]=*above;
    }
    (*nodes)->push_back(std::move(entry));
    origins.push_back({});
    return int((*nodes)->size())-1;
}
Status RigEdit::rename(int node,const std::string& next)
{
    auto nodes=list({node});
    if (!nodes) return std::unexpected(nodes.error());
    const auto old=nameOf((**nodes)[std::size_t(node)]);
    if (old==next) return {};
    if (!json::isValidIdentifier(next)) return reject(std::string("Choose a node name. ")+identifierHint);
    if (hasNode(**nodes,next)) return reject("This rig already has a node named '"+next+"'.");
    const Links links(**nodes);
    const bool first=!old.empty() && links.byName.at(old)==node;
    if (first) for (std::size_t i=0;i<links.parent.size();++i) if (links.parent[i]==node) (**nodes)[i]["parent"]=next;
    (**nodes)[std::size_t(node)]["name"]=next;
    return {};
}
Status RigEdit::reparent(const Indices& chosen,std::optional<int> parent)
{
    if (chosen.empty()) return reject("Select nodes first.");
    auto wanted=chosen;
    if (parent) wanted.insert(*parent);
    auto nodes=list(wanted);
    if (!nodes) return std::unexpected(nodes.error());
    const Links links(**nodes);
    std::string name;
    if (parent) {
        auto above=parentName(**nodes,links,*parent);
        if (!above) return std::unexpected(above.error());
        name=std::move(*above);
    }
    for (int i : links.topmost(chosen)) {
        Json& entry=(**nodes)[std::size_t(i)];
        if (!parent) { entry.erase("parent"); continue; }
        const auto below=links.branch({i});
        if (below.contains(*parent)) return reject("'"+nameOf(entry)+"' cannot be attached to "+(i==*parent ? "itself." : "'"+name+"', which is below it."));
        int deepest=0;
        for (int b : below) deepest=std::max(deepest,links.depth[std::size_t(b)]);
        const int levels=links.depth[std::size_t(*parent)]+deepest-links.depth[std::size_t(i)]+1;
        if (std::size_t(levels)>animation::maxRigDepth)
            return reject("The hierarchy would be "+std::to_string(levels)+" levels deep. A rig has at most "+std::to_string(animation::maxRigDepth)+".");
        entry["parent"]=name;
    }
    return {};
}
Result<Indices> RigEdit::duplicate(const Indices& chosen,bool branches)
{
    if (chosen.empty()) return reject("Select nodes first.");
    auto nodes=list(chosen);
    if (!nodes) return std::unexpected(nodes.error());
    const Links links(**nodes);
    const auto originals=branches ? links.branch(chosen) : chosen;
    if (auto whole=list(originals); !whole) return std::unexpected(whole.error());
    if ((*nodes)->size()+originals.size()>animation::maxRigNodes) return reject("A rig has at most "+std::to_string(animation::maxRigNodes)+" nodes.");
    std::map<int,std::string> names;
    Indices out;
    for (int i : originals) {
        auto copy=(**nodes)[std::size_t(i)];
        copy["name"]=names[i]=copyName(**nodes,nameOf(copy));
        out.insert(int((*nodes)->size()));
        (*nodes)->push_back(std::move(copy));
        origins.push_back({origins[std::size_t(i)].index,true});
    }
    auto at=out.begin();
    for (int i : originals) {
        if (const auto it=names.find(links.parent[std::size_t(i)]); it!=names.end()) (**nodes)[std::size_t(*at)]["parent"]=it->second;
        ++at;
    }
    return out;
}
Status RigEdit::remove(const Indices& chosen,Children rule)
{
    if (chosen.empty()) return reject("Select nodes first.");
    auto nodes=list();
    if (!nodes) return std::unexpected(nodes.error());
    if (*chosen.begin()<0 || std::size_t(*chosen.rbegin())>=(*nodes)->size()) return reject("Select nodes of this rig.");
    const Links links(**nodes);
    const auto gone=rule==Children::Delete ? links.branch(chosen) : chosen;
    for (std::size_t i=0;i<links.parent.size();++i) {
        int up=links.parent[i];
        if (gone.contains(int(i)) || up<0 || !gone.contains(up)) continue;
        if (rule==Children::Refuse) return reject("Other nodes are attached to '"+nameOf((**nodes)[std::size_t(up)])+"'. Decide what happens to them first.");
        // The end of a cycle has no parent to attach to.
        std::size_t steps=0;
        while (links.parent[std::size_t(up)]>=0 && gone.contains(links.parent[std::size_t(up)]) && ++steps<=links.parent.size()) up=links.parent[std::size_t(up)];
        const Json* above=steps>links.parent.size() ? nullptr : member((**nodes)[std::size_t(up)],"parent");
        Json& entry=(**nodes)[i];
        if (above) entry["parent"]=Json(*above);
        else entry.erase("parent");
    }
    for (auto i=gone.rbegin();i!=gone.rend();++i) {
        (*nodes)->erase(std::size_t(*i));
        origins.erase(origins.begin()+*i);
    }
    return {};
}
Status RigEdit::set(const Indices& chosen,NodeProperty property,const Json& value,std::optional<std::size_t> part)
{
    if (chosen.empty()) return reject("Select nodes first.");
    if (property==NodeProperty::Sprite || (part && (!vector(property) || *part>1))) return reject("Choose a property of a node.");
    auto nodes=list(chosen);
    if (!nodes) return std::unexpected(nodes.error());
    const char* name=animation::nodePropertyName(property);
    auto whole=value;
    if (part) { whole=defaultOf(property); whole[*part]=value; }
    auto infinite=[](const Json& n) { return n.is_number_float() && !std::isfinite(n.get<double>()); };
    animation::KeyValue read;
    if (infinite(value) || (value.is_array() && std::ranges::any_of(value,infinite))) return reject(std::string(name)+": enter a number.");
    if (auto good=readNodeValue(reader(),property,whole,name,read); !good) return reject(reason(good.error()));
    for (int i : chosen) {
        Json& entry=(**nodes)[std::size_t(i)];
        const Json* written=member(entry,name);
        if (!written && whole==defaultOf(property)) continue; // Already so, without writing it.
        if (!part) { entry[name]=value; continue; }
        if (!written) entry[name]=defaultOf(property);
        patch(entry[name],2,*part,value);
    }
    return {};
}
Status RigEdit::reset(const Indices& chosen,NodeProperty property,std::optional<std::size_t> part)
{
    if (chosen.empty()) return reject("Select nodes first.");
    if (property==NodeProperty::Sprite) return clearArtwork(chosen);
    auto nodes=list(chosen);
    if (!nodes) return std::unexpected(nodes.error());
    const char* name=animation::nodePropertyName(property);
    const auto normal=defaultOf(property);
    if (part && (!vector(property) || *part>1)) return reject("Choose a property of a node.");
    for (int i : chosen) {
        Json& entry=(**nodes)[std::size_t(i)];
        if (part && member(entry,name)) {
            patch(entry[name],2,*part,normal[*part]);
            if (entry[name]!=normal) continue;
        }
        entry.erase(name);
    }
    return {};
}
// The drawn sequence is by draw order, then by declaration. The node has to come directly past its
// neighbour. Either it moves and pushes what is in its way, or the neighbour moves to its other side.
Result<int> RigEdit::arrange(int node,bool forward,const Indices& locked)
{
    auto nodes=list({node});
    if (!nodes) return std::unexpected(nodes.error());
    if (!member((**nodes)[std::size_t(node)],"sprite")) return reject("This node has no artwork to draw.");
    struct Place { int index; std::int64_t order; bool good; };
    std::vector<Place> drawn;
    for (std::size_t i=0;i<(*nodes)->size();++i) if (member((**nodes)[i],"sprite")) {
        const Json* written=member((**nodes)[i],"draw_order");
        const auto order=integer(written,-animation::maxDrawOrder,animation::maxDrawOrder);
        drawn.push_back({int(i),order.value_or(0),!written || order});
    }
    std::ranges::stable_sort(drawn,{},&Place::order);
    const auto at=std::ranges::find(drawn,node,&Place::index)-drawn.begin();
    const auto other=forward ? at+1 : at-1;
    if (other<0 || other>=std::ssize(drawn)) return 0;
    std::swap(drawn[std::size_t(at)],drawn[std::size_t(other)]);
    // Keeps `start` where the sequence says and changes the ones behind it (step 1) or before it (step -1)
    // as long as they are in the way. `start` itself adapts to the one on its other side.
    auto pushed=[&](std::ptrdiff_t start,int step) {
        auto out=drawn;
        std::map<int,std::int64_t> changed;
        for (auto i=start;i>=0 && i<std::ssize(out);i+=step) {
            const auto& last=out[std::size_t(i-step)];
            auto& next=out[std::size_t(i)];
            const auto free=step>0 ? next.index>last.index : next.index<last.index;
            const auto nearest=last.order+(free ? 0 : step);
            if (step>0 ? next.order>=nearest : next.order<=nearest) break;
            next.order=nearest;
            changed[next.index]=nearest;
        }
        return changed;
    };
    const int step=forward ? 1 : -1;
    const auto own=pushed(other,step),neighbour=pushed(at,-step);
    auto free=[&](const auto& changes) { return std::ranges::none_of(changes,[&](const auto& entry) { return locked.contains(entry.first); }); };
    if (!free(own) && !free(neighbour)) {
        const auto held=std::ranges::find_if(own,[&](const auto& entry) { return locked.contains(entry.first); });
        return reject("'"+nameOf((**nodes)[std::size_t(held->first)])+"' is locked, and its draw order would have to change. Unlock it first.");
    }
    const auto& best=free(neighbour) && (!free(own) || neighbour.size()<own.size()) ? neighbour : own;
    for (const auto& [index,order] : best) {
        if (std::abs(order)>animation::maxDrawOrder) return reject("There is no draw order left on that side.");
        if (!std::ranges::find(drawn,index,&Place::index)->good) return reject("Repair the draw order of '"+nameOf((**nodes)[std::size_t(index)])+"' first.");
        (**nodes)[std::size_t(index)]["draw_order"]=order;
    }
    return int(best.size());
}

Status RigEdit::setArtwork(const Indices& chosen,const Artwork2D& art)
{
    if (chosen.empty()) return reject("Select nodes first.");
    auto nodes=list(chosen);
    if (!nodes) return std::unexpected(nodes.error());
    for (int i : chosen) {
        Json& entry=(**nodes)[std::size_t(i)];
        auto sprite=entry.value("sprite",Json());
        if (auto done=writeArtwork(sprite,art); !done) return done;
        entry["sprite"]=std::move(sprite);
    }
    return {};
}
Status RigEdit::clearArtwork(const Indices& chosen)
{
    if (chosen.empty()) return reject("Select nodes first.");
    auto nodes=list(chosen);
    if (!nodes) return std::unexpected(nodes.error());
    for (int i : chosen) (**nodes)[std::size_t(i)].erase("sprite");
    return {};
}
Result<Json*> RigEdit::standalone(int node)
{
    auto nodes=list({node});
    if (!nodes) return nodes;
    Json& entry=(**nodes)[std::size_t(node)];
    if (!member(entry,"sprite") || !entry["sprite"].is_object()) return reject("Choose artwork for this node first.");
    Json& sprite=entry["sprite"];
    if (sprite.contains("sheet") || sprite.contains("sprite")) return reject("The rectangle and pivot belong to the spritesheet. Edit the sprite there.");
    return &sprite;
}
Status RigEdit::setImage(const Indices& chosen,const std::string& image)
{
    if (auto known=checkImage(image); !known) return known;
    if (chosen.empty()) return reject("Select nodes first.");
    for (int i : chosen) {
        auto sprite=standalone(i);
        if (!sprite) return std::unexpected(sprite.error());
        (**sprite)["image"]=image;
        // A smaller image may leave the rectangle outside. It stays, to be repaired.
        if (Json* was=origin(i); was && member(*was,"sprite") && (*was)["sprite"].is_object()) (*was)["sprite"]["image"]=image;
    }
    return {};
}
Status RigEdit::setSource(int node,std::optional<RectI> source)
{
    auto sprite=standalone(node);
    if (!sprite) return std::unexpected(sprite.error());
    if (source) (**sprite)["source"]=rectOf(*source);
    else (**sprite).erase("source");
    return {};
}
Status RigEdit::setComponent(int node,std::size_t index,int value)
{
    auto sprite=standalone(node);
    return sprite ? writeComponent(**sprite,index,value) : Status(std::unexpected(sprite.error()));
}
Status RigEdit::setPivot(const Indices& chosen,std::optional<float> x,std::optional<float> y)
{
    if (chosen.empty()) return reject("Select nodes first.");
    for (int i : chosen) {
        auto sprite=standalone(i);
        if (!sprite) return std::unexpected(sprite.error());
        if (auto done=visual::setPivot(**sprite,x,y); !done) return done;
    }
    return {};
}
Status RigEdit::presetPivot(const Indices& chosen,Vec2 fraction)
{
    if (chosen.empty()) return reject("Select nodes first.");
    for (int i : chosen) {
        auto sprite=standalone(i);
        if (!sprite) return std::unexpected(sprite.error());
        if (auto done=ArtworkEdit::presetPivot(**sprite,fraction); !done) return done;
    }
    return {};
}

std::map<std::string,std::string> RigEdit::renamed() const
{
    std::map<std::string,std::string> out;
    if (origins.empty() || !member(before,"nodes") || !before["nodes"].is_array()) return out;
    const Links links(before["nodes"]);
    for (std::size_t i=0;i<origins.size();++i) if (origins[i].index>=0 && !origins[i].copy) {
        const auto old=nameOf(before["nodes"][std::size_t(origins[i].index)]),now=nameOf(root["nodes"][i]);
        if (!old.empty() && old!=now && links.byName.at(old)==origins[i].index) out[old]=now;
    }
    return out;
}
std::vector<std::string> RigEdit::removed() const
{
    std::vector<std::string> out;
    if (!member(before,"nodes") || !before["nodes"].is_array()) return out;
    const Links links(before["nodes"]);
    std::set<int> stays;
    for (const auto& origin : origins) if (!origin.copy) stays.insert(origin.index);
    for (const auto& [name,index] : links.byName) if (!stays.contains(index)) out.push_back(name);
    return out;
}
ClipReport RigEdit::affected(const Session& s) const
{
    Names names;
    for (auto& name : removed()) names.insert(name);
    for (const auto& entry : renamed()) names.insert(entry.first);
    return affectedClips(s,path,names);
}
Result<RigEdit::Prepared> RigEdit::prepare(const Session& s) const
{
    if (!current(s)) return reject("The rig changed. Refresh and retry.");
    Trace was,is;
    (void)Projector(s,*store,was).read(expected);
    const auto view=Projector(s,*store,is).read(root);
    for (const auto& issue : is.issues) {
        auto old=issue;
        if (const auto* node=view.node(issue.key)) {
            const int from=origins[std::size_t(node->index)].index;
            if (from<0) return reject(issue.message); // It is new.
            old=issue.under(nodeKey(from));
        }
        if (!tolerated(was,old,is,issue)) return reject(issue.message);
    }
    auto edited=editedSource(*doc,root);
    if (!edited) return std::unexpected(edited.error());
    // Nothing is known to be wrong, so the runtime has to agree once the resource is finished.
    if (view.issues.empty() && view.incomplete.empty())
        if (auto decoded=decodeRigSource(s,path,*edited); !decoded) return std::unexpected(decoded.error());
    Prepared out{std::move(*edited),{}};
    for (const auto& node : view.nodes) if (!node.name.empty()) out.nodes.insert(node.name);
    return out;
}
Status RigEdit::commit(Session& s,const ClipResolution& how) const
{
    auto made=prepare(s);
    if (!made) return std::unexpected(made.error());
    return publishRig(s,path,std::move(made->text),made->nodes,renamed(),removed(),how);
}
} // namespace schuimm::editor::visual

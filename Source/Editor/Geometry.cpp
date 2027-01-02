#include "Editor/Geometry.h"
#include "Editor/Inventory.h"
#include "Room/RoomResourceLoader.h"
#include "Room/InterfaceResource.h"
#include <algorithm>
#include <cmath>
#include <charconv>
#include "Navigation/Polygon.h"
#include "Room/SceneComposition.h"
#include "Resource/Image/ImageDecoder.h"

namespace schuimm::editor::visual {
using json::Json;
using Pointer = Json::json_pointer;
namespace {
auto invalid(std::string message) { return makeError(ErrorCode::InvalidArgument,std::move(message)); }
Json point(Vec2 p) { return Json::array({p.x,p.y}); }
Result<room::RoomResource> check(Json fields)
{
    fields["version"] = 1;
    fields["id"] = "preview";
    if (!fields.contains("size")) fields["size"] = {{"width",640},{"height",360}};
    const auto bytes = fields.dump();
    return room::decodeRoomResource(std::as_bytes(std::span(bytes)),"Preview.room.json");
}
bool image(const Session& owner,const std::string& file)
{
    auto it = owner.index().find(file);
    return it != owner.index().end() && it->second.kind == Kind::Image &&
           it->second.issue.empty() && !it->second.dimensions.isEmpty();
}
bool areaKey(const std::string& key)
{
    const auto group = key.substr(0,key.rfind('/'));
    return group == walks || group == regions;
}
}
Json roomSource(std::string_view text)
{
    auto parsed = json::Decoder("Room").parse(std::as_bytes(std::span(text)));
    return parsed && parsed->is_object() ? *parsed : Json{};
}
bool Shape::closed() const { return kind == ShapeKind::Walk || kind == ShapeKind::Region || kind == ShapeKind::Hit; }
std::string Shape::defect(Vec2 roomSize) const
{
    if (malformed) return "Invalid coordinates. Repair in JSON.";
    if (rectangle) {
        if (points.size()!=2 || points[0].x>=points[1].x || points[0].y>=points[1].y)
            return "Width and height must be positive.";
    } else if (closed()) {
        if (auto issue=navigation::findPolygonDefect(points)) return navigation::describe(*issue,points.size());
        if (kind==ShapeKind::Walk) for (auto v : points)
            if (v.x<0 || v.y<0 || v.x>roomSize.x || v.y>roomSize.y) return "Point outside room.";
    } else if (kind==ShapeKind::Depth) {
        if (points.size()<2 || points.size()>room::maxDepthLinePoints) return "A depth line needs 2 to 256 points.";
        for (std::size_t i=1;i<points.size();++i)
            if (points[i-1].x>=points[i].x) return "Depth line X coordinates must increase.";
    }
    return {};
}
std::vector<Vec2> Shape::outline() const
{
    if (!rectangle || points.size()!=2) return points;
    const auto a = points.front(), b = points.back();
    return {a,{b.x,a.y},b,{a.x,b.y}};
}
void Shape::move(Vec2 delta) { for (auto& p : points) p += delta; }
void Shape::resize(int handle, Vec2 p)
{
    if (points.size()!=2 || !rectangle) return;
    if (handle==0 || handle==6 || handle==7) points[0].x = p.x;
    if (handle<=2) points[0].y = p.y;
    if (handle>=2 && handle<=4) points[1].x = p.x;
    if (handle>=4 && handle<=6) points[1].y = p.y;
}
Json Shape::encode() const
{
    Json out = Json::object();
    if (kind==ShapeKind::Approach || kind==ShapeKind::Speech) {
        if (!points.empty()) out["offset"] = point(points.front());
        if (!direction.empty()) out["direction"] = direction;
        return out;
    }
    if (rectangle && points.size()==2)
        return {{"type","rectangle"},{"position",point(points.front())},{"size",point(points.back()-points.front())}};
    Json values = Json::array();
    for (auto p : points) values.push_back(point(p));
    if (kind==ShapeKind::Depth) return values;
    if (kind!=ShapeKind::Walk) out["type"]="polygon";
    out["points"]=values;
    return out;
}
std::string memberName(ShapeKind kind)
{
    switch (kind) {
        case ShapeKind::Hit: return "hit_area";
        case ShapeKind::Approach: return "interaction";
        case ShapeKind::Speech: return "speech";
        case ShapeKind::Depth: return "depth_line";
        default: return {};
    }
}
Shape shapeOf(const Json& value, ShapeKind kind)
{
    Shape shape;
    shape.kind = kind;
    const json::Decoder decoder("geometry");
    auto read=[&](const Json& v) {
        Vec2 p{};
        if (!decoder.readPoint(v,"point",p)) return false;
        shape.points.push_back(p);
        return true;
    };
    if (kind==ShapeKind::Approach || kind==ShapeKind::Speech) {
        if (value.contains("direction") && value.at("direction").is_string())
            shape.direction=value.at("direction").get<std::string>();
        shape.malformed=!value.is_object() || (value.contains("offset") && !read(value.at("offset")));
    } else if (value.contains("type") && value.at("type")=="rectangle") {
        shape.rectangle=true;
        shape.malformed=!value.contains("position") || !value.contains("size") ||
                        !read(value.at("position")) || !read(value.at("size"));
        if (!shape.malformed) shape.points[1]=shape.points[0]+shape.points[1];
    } else {
        const auto& list=value.contains("points") ? value.at("points") : value;
        shape.malformed=!list.is_array();
        if (!shape.malformed) for (const auto& p : list) if (!read(p)) {
            shape.malformed=true;
            break;
        }
    }
    if (shape.malformed) shape.points.clear();
    return shape;
}

bool RoomNode::deletable() const
{
    return kind==NodeKind::Element || kind==NodeKind::Geometry || kind==NodeKind::Light ||
           kind==NodeKind::Linear || kind==NodeKind::Texture || kind==NodeKind::Point || kind==NodeKind::ScalePoint ||
           kind==NodeKind::SheetPage || kind==NodeKind::SheetGrid || kind==NodeKind::SheetCell || kind==NodeKind::SheetSprite ||
           kind==NodeKind::AnimationClip || kind==NodeKind::AnimationAlias || kind==NodeKind::RigNode || kind==NodeKind::RigAlias;
}
bool RoomNode::renameable() const
{
    return kind==NodeKind::Light || kind==NodeKind::Element || kind==NodeKind::SheetPage || kind==NodeKind::SheetCell ||
           kind==NodeKind::SheetSprite || kind==NodeKind::AnimationClip || kind==NodeKind::AnimationAlias ||
           kind==NodeKind::RigNode || kind==NodeKind::RigAlias;
}
std::string pointKey(const std::string& parent,std::size_t index)
{
    return parent+"/points/"+std::to_string(index);
}
std::optional<RoomNode> RoomTree::find(const std::string& key) const
{
    if (auto it=lookup.find(key);it!=lookup.end()) return rows[it->second];
    const auto pos=key.rfind("/points/");
    if (pos==std::string::npos) return {};
    auto parent=key.substr(0,pos);
    auto list=points.find(parent);
    if (list==points.end()) return {};
    std::size_t i=0;
    auto end=key.data()+key.size();
    auto parsed=std::from_chars(key.data()+pos+8,end,i);
    if (parsed.ec!=std::errc{} || parsed.ptr!=end || i>=list->second.size() || pointKey(parent,i)!=key) return {};
    const auto& base=rows.at(lookup.at(parent));
    return RoomNode{parent==mapNode ? NodeKind::ScalePoint : NodeKind::Point,key,parent,base.owner,
                    "Point "+std::to_string(i+1),base.shape,int(i)};
}
std::string RoomTree::afterDelete(const RoomNode& node) const
{
    if (node.index>=0) {
        const auto i=std::size_t(node.index);
        return points.at(node.parent).size()<=1 ? node.parent :
            pointKey(node.parent,i+1<points.at(node.parent).size() ? i : i-1);
    }
    std::string previous=node.parent;
    bool seen=false;
    for (const auto& row : rows) if (row.parent==node.parent) {
        if (seen) return row.key;
        if (row.key==node.key) seen=true;
        else previous=row.key;
    }
    return previous;
}
std::string RoomTree::reconcile(const RoomNode& old,const RoomTree& next,const std::string& owner) const
{
    if (owner.empty()) return {};
    auto key=owner+(old.index<0 ? old.key : old.parent).substr(old.owner.size());
    if (!next.lookup.contains(key)) return next.lookup.contains(old.parent) && owner==old.owner ? old.parent : owner;
    if (old.index<0) return key;
    // Never silently retarget an index after an external edit, undo or reorder.
    if (!next.points.contains(key)) return key;
    const auto& values=next.points.at(key);
    const auto& before=points.at(old.parent);
    auto value=before.at(std::size_t(old.index));
    if (std::ranges::count(before,value)!=1 || std::ranges::count(values,value)!=1) return key;
    return pointKey(key,std::size_t(std::ranges::find(values,value)-values.begin()));
}
RoomTree roomTree(const Json& root,bool ui)
{
    RoomTree tree;
    auto add=[&](RoomNode row) {
        tree.lookup.emplace(row.key,tree.rows.size());
        tree.rows.push_back(std::move(row));
    };
    if (!ui) {
        const std::string env="/environment";
        add({NodeKind::Environment,env,"",env,"Environment"});
        add({NodeKind::Camera,cameraNode,env,env,"Camera"});
        add({NodeKind::Perspective,perspectiveNode,env,env,"Perspective"});
        if (root.contains("scale_map")) {
            const auto& map=root.at("scale_map");
            const bool texture=map.contains("image") || (map.contains("type") && map.at("type")=="texture");
            add({texture ? NodeKind::Texture : NodeKind::Linear,mapNode,perspectiveNode,env,
                 texture ? "Texture Scale Map" : "Linear Scale Map"});
            if (!texture && map.contains("points") && map.at("points").is_array()) {
                for (const auto& p : map.at("points")) {
                    if (!p.contains("y") || !p.at("y").is_number() || !p.contains("scale") || !p.at("scale").is_number()) {
                        tree.points.erase(mapNode);
                        break;
                    }
                    tree.points[mapNode].push_back({p.at("y").get<float>(),p.at("scale").get<float>()});
                }
            }
        }
        add({NodeKind::Lighting,lightingNode,env,env,"Lighting"});
        if (root.contains("light_maps") && root.at("light_maps").is_object())
            for (auto it=root.at("light_maps").begin();it!=root.at("light_maps").end();++it)
                add({NodeKind::Light,std::string(lightingNode)+"/"+it.key(),lightingNode,env,it.key()});
    }
    for (auto section : ui ? roomCollections().first(2) : roomCollections()) {
        const std::string group=section.pointer;
        add({NodeKind::Collection,group,"",group,section.title});
        const Pointer path(group);
        if (!root.contains(path) || !root.at(path).is_array()) continue;
        const auto& items=root.at(path);
        for (std::size_t i=0;i<std::min(section.limit,items.size());++i) {
            const auto& item=items[i];
            auto key=group+"/"+std::to_string(i);
            std::string label=item.contains("id") && item.at("id").is_string() ? item.at("id").get<std::string>() : "";
            if (label.empty()) label="(unnamed "+std::to_string(i+1)+")";
            add({NodeKind::Element,key,group,key,label});
            if (group==walks || group==regions) {
                auto area=shapeOf(item,group==walks ? ShapeKind::Walk : ShapeKind::Region);
                tree.rows.back().shape=area.kind;
                tree.rows.back().malformed=area.malformed;
                if (!area.malformed && !area.rectangle) tree.points[key]=std::move(area.points);
                continue;
            }
            auto child=[&](ShapeKind kind,const char* title) {
                auto name=memberName(kind);
                if (!item.contains(name)) return;
                const auto& data=item.at(name);
                if (kind==ShapeKind::Speech && !data.contains("offset")) return;
                auto id=key+"/"+name;
                add({NodeKind::Geometry,id,key,key,title,kind});
                auto shape=shapeOf(data,kind);
                tree.rows.back().malformed=shape.malformed;
                if (!shape.malformed && !shape.rectangle && (kind==ShapeKind::Hit || kind==ShapeKind::Depth))
                    tree.points[id]=std::move(shape.points);
            };
            if (!ui && group!="/actors") child(ShapeKind::Depth,"Depth Line");
            if (group!="/layers") child(ShapeKind::Hit,group=="/actors" ? "Hit Area Override" : "Hit Area");
            if (group=="/objects") {
                if (!ui) child(ShapeKind::Approach,"Interaction");
                child(ShapeKind::Speech,"Speech Offset");
            }
        }
    }
    return tree;
}

static Result<std::vector<std::vector<Vec2>>> walkable(const Json& snapshot)
{
    if (!snapshot.contains("navigation") || !snapshot.contains("size")) return invalid("Draw a walkable area first.");
    auto data = check({{"navigation",snapshot.at("navigation")},{"size",snapshot.at("size")}});
    if (!data) return std::unexpected(data.error());
    if (data->walkableAreas.empty()) return invalid("No walkable areas.");
    std::vector<std::vector<Vec2>> polygons;
    for (auto& area : data->walkableAreas) polygons.push_back(std::move(area.points));
    return polygons;
}
Result<Map> navigationMap(const Json& snapshot)
{
    auto polygons=walkable(snapshot);
    if (!polygons) return std::unexpected(polygons.error());
    return navigation::NavigationMap::create(std::move(*polygons));
}
Result<Route> route(const Map& map,Vec2 start,Vec2 target,navigation::DestinationPolicy policy)
{
    if (!map || !map->contains(start)) return invalid("Start outside the walkable domain.");
    auto end = map->resolveDestination(start,target,policy);
    if (!end) return std::unexpected(end.error());
    auto path = map->findPath(start,*end);
    if (!path) return std::unexpected(path.error());
    return Route{*end,std::move(*path)};
}

RoomEdit::RoomEdit(const std::shared_ptr<Document>& doc,const Selection& state)
    : document(doc),path(doc->path),revision(sourceRevision(doc->text)),selection(state),root(roomSource(doc->text)) {}

// Retain original spans recursively down to the changed member. Structural
// array edits only replace the affected collection, never its siblings.
Status RoomEdit::commit(Session& owner,const Json& next) const
{
    auto doc=document.lock();
    if (!doc || !root.is_object() || doc->conflict || doc->missing || !doc->model.supported ||
        doc->path!=path || !visualDocument(classify(path)) || !owner.documents().contains(path) ||
        owner.documents().at(path)!=doc || sourceRevision(doc->text)!=revision)
        return invalid("Scene changed. Refresh and retry.");
    if (root==next) return {};
    auto result=editedSource(*doc,next);
    if (!result) return std::unexpected(result.error());
    return owner.edit(path,std::move(*result));
}

Result<std::string> editedSource(const Document& current,const Json& next)
{
    const auto* doc=&current;
    const auto& path=current.path;
    const auto root=roomSource(current.text);
    const auto& fields=doc->model.fields;
    if (fields.empty()) return invalid("Invalid room.");
    std::vector<std::vector<std::size_t>> children(fields.size());
    for (std::size_t i=1;i<fields.size();++i) children[fields[i].parent].push_back(i);
    auto render = [&](auto&& self,std::size_t i,const Json& a,const Json& b)->std::string {
        const auto& f=fields[i];
        if (a==b) return doc->text.substr(f.begin,f.end-f.begin);
        if (a.type()!=b.type() || (!a.is_object() && !a.is_array())) return b.dump();
        if (a.is_array() && a.size()!=b.size()) {
            std::string body="[";
            std::size_t j=0;
            for (const auto& entry : b) {
                if (body.size()>1) body+=", ";
                auto k=j;
                while (k<a.size() && a[k]!=entry) ++k;
                if (k<a.size()) {
                    j=k+1;
                    auto& original=fields[children[i][k]];
                    body+=doc->text.substr(original.begin,original.end-original.begin);
                } else body+=entry.dump();
            }
            return body+"]";
        }
        std::string out;
        auto cursor=f.begin;
        bool any=false;
        for (auto n : children[i]) {
            const auto& child=fields[n];
            if (a.is_object() && !b.contains(child.name)) {
                if (!any) out="{";
                cursor=child.end;
                if (!any) {
                    auto comma=doc->text.find_first_not_of(" \n\t\r",cursor);
                    if (comma!=std::string::npos && doc->text[comma]==',') cursor=comma+1;
                }
                continue;
            }
            const Pointer key(child.pointer);
            out.append(doc->text,cursor,child.begin-cursor);
            out+=self(self,n,root.at(key),next.at(key));
            cursor=child.end;
            any=true;
        }
        if (a.is_object()) for (const auto& [key,v] : b.items()) if (!a.contains(key)) {
            if (cursor==f.begin) { out="{"; ++cursor; }
            if (any) out+=", ";
            out+=quote(key)+": "+v.dump();
            any=true;
        }
        return out+doc->text.substr(cursor,f.end-cursor);
    };
    auto text=doc->text;
    text.replace(fields.front().begin,fields.front().end-fields.front().begin,render(render,0,root,next));
    if (text.size()>textLimit || roomSource(text)!=next || !analyse(path,text).supported)
        return invalid("Cannot safely apply this edit within document limits.");
    return text;
}

Result<Keys> RoomEdit::renameArea(Session& owner,const std::string& key,const std::string& id) const
{
    if (classify(path)!=Kind::Room) return invalid("Only available in rooms.");
    if (!areaKey(key) || selection.locked.contains(key) || !room::isValidRoomIdentifier(id))
        return invalid("Select an unlocked area and enter a valid identifier.");
    const auto group=key.substr(0,key.rfind('/'));
    const Pointer target(group);
    if (!root.contains(target) || !root.at(target).is_array()) return invalid("Invalid area collection.");
    const auto& list=root.at(target);
    std::size_t selected=list.size();
    for (std::size_t i=0;i<list.size();++i) {
        if (group+"/"+std::to_string(i)==key) selected=i;
        else if (list[i].contains("id") && list[i].at("id")==id) return invalid("Identifier already used: "+id);
    }
    if (selected==list.size() || !list[selected].is_object()) return invalid("Select an area.");
    Json next=root;
    next.at(target)[selected]["id"]=id;
    if (auto status=commit(owner,next); !status) return std::unexpected(status.error());
    return Keys{key};
}

Result<Keys> RoomEdit::area(Session& owner,const std::string& key,const Shape& shape,const std::string& id) const
{
    if (classify(path)!=Kind::Room) return invalid("Only available in rooms.");
    if (shape.malformed) return invalid("Repair invalid area coordinates in JSON first.");
    const bool walk=shape.kind==ShapeKind::Walk;
    const std::string group=walk ? walks : regions;
    const bool create=key==group;
    if (!root.is_object() || (!walk && shape.kind!=ShapeKind::Region) || selection.locked.contains(key) ||
        (!create && (!key.starts_with(group+"/") || !areaKey(key) || !root.contains(Pointer(key)))))
        return invalid("Select an unlocked area.");
    Json next=root;
    if (walk && next.contains("navigation") && !next.at("navigation").is_object()) return invalid("Repair navigation first.");
    const Pointer target(group);
    if (!next.contains(target)) next[target]=Json::array();
    auto& list=next.at(target);
    if (!list.is_array() || (create && list.size()>=(walk ? navigation::maxNavigationPolygons : room::maxRegions)))
        return invalid("Invalid collection or area limit reached.");
    auto entry=shape.encode();
    entry["id"]=id;
    const auto selected=create ? group+"/"+std::to_string(list.size()) : key;
    for (std::size_t n=0;n<list.size();++n)
        if (group+"/"+std::to_string(n)!=selected && list[n].contains("id") && list[n].at("id")==id)
            return invalid("Identifier already used: "+id);
    if (walk && !root.contains("size")) return invalid("Set room dimensions first.");
    Json probe;
    if (walk) {
        probe["size"]=root.at("size");
        probe["navigation"]["walkable_areas"]=Json::array({entry});
    } else probe["regions"]=Json::array({entry});
    if (auto result=check(probe); !result) return std::unexpected(result.error());
    if (create) list.push_back(entry);
    else {
        auto& current=next.at(Pointer(key));
        if (!current.is_object()) return invalid("Remove the malformed entry first.");
        current.update(entry);
    }
    if (walk) {
        std::size_t count=0;
        for (const auto& item : list) if (item.contains("points")) count+=item.at("points").size();
        if (count>navigation::maxNavigationVertices) return invalid("Too many walkable vertices in this room.");
        // A pre-existing defect elsewhere must not prevent a single-area repair.
        auto polygons=walkable(next);
        if (polygons) {
            if (auto status=navigation::NavigationMap::validate(std::move(*polygons)); !status)
                return std::unexpected(status.error());
        } else if (create || walkable(root)) return std::unexpected(polygons.error());
    }
    if (auto status=commit(owner,next); !status) return std::unexpected(status.error());
    return Keys{selected};
}
Result<Keys> RoomEdit::erase(Session& owner) const
{
    if (classify(path)!=Kind::Room) return invalid("Only available in rooms.");
    Json next=root;
    std::size_t removed=0;
    for (std::string group : {walks,regions}) if (next.contains(Pointer(group))) {
        auto& list=next.at(Pointer(group));
        if (!list.is_array()) continue;
        for (auto i=list.size();i>0;--i) {
            auto key=group+"/"+std::to_string(i-1);
            if (!selection.selected.contains(key)) continue;
            if (selection.locked.contains(key)) return invalid("Unlock the area first.");
            list.erase(i-1);
            ++removed;
        }
    }
    if (!removed || removed!=selection.selected.size()) return invalid("Select areas only.");
    if (auto status=commit(owner,next); !status) return std::unexpected(status.error());
    return Keys{};
}
Status RoomEdit::geometry(Session& owner,const std::string& key,ShapeKind kind,const Shape* shape) const
{
    const auto group=key.substr(0,key.rfind('/'));
    const bool ui=classify(path)==Kind::Interface;
    if (ui && (group!="/objects" || (kind!=ShapeKind::Hit && kind!=ShapeKind::Speech)))
        return invalid("Unsupported interface geometry.");
    const auto member=memberName(kind);
    if (member.empty() || (shape && shape->kind!=kind) || selection.locked.contains(key) ||
        (group!="/objects" && !(group=="/actors" && kind==ShapeKind::Hit) &&
         !(group=="/layers" && kind==ShapeKind::Depth)) || !root.contains(Pointer(key)) || !root.at(Pointer(key)).is_object())
        return invalid("Unsupported or locked geometry.");
    Json next=root;
    auto& item=next.at(Pointer(key));
    if (shape && shape->malformed) return invalid("Repair invalid coordinates in JSON first.");
    if (shape) {
        Json probe={{"id","sample"},{"position",{0,0}}};
        if (group=="/layers") probe["sprite"]="Example.png";
        if (group=="/actors") probe["actor"]="Example.actor.json";
        probe[member]=shape->encode();
        if (ui) {
            auto bytes=Json{{"version",1},{"id","preview"},{"objects",Json::array({probe})}}.dump();
            auto result=room::decodeInterfaceResource(std::as_bytes(std::span(bytes)),"Preview.interface.json");
            if (!result) return std::unexpected(result.error());
        } else if (auto result=check({{group.substr(1),Json::array({probe})}}); !result) return std::unexpected(result.error());
        if (kind!=ShapeKind::Speech) item[member]=probe.at(member);
    } else if (kind!=ShapeKind::Speech) item.erase(member);
    if (kind==ShapeKind::Speech) {
        if (item.contains(member) && !item.at(member).is_object()) return invalid("Repair speech settings first.");
        if (shape && !shape->points.empty()) item[member]["offset"]=point(shape->points.front());
        else if (item.contains(member)) {
            item[member].erase("offset");
            if (item[member].empty()) item.erase(member);
        }
    }
    return commit(owner,next);
}
Result<MapImage> loadMap(const Project& project,const std::string& file,std::uint64_t revision,bool grey)
{
    if (project.assets!=".") {
        if (auto safe=checkChain(path::parent(project.descriptor),project.assets); !safe) return std::unexpected(safe.error());
    }
    if (auto safe=checkChain(project.assetRoot(),file); !safe) return std::unexpected(safe.error());
    auto bytes=fs::readFile(path::join(project.assetRoot(),file),128ull*1024*1024);
    if (!bytes) return std::unexpected(bytes.error());
    if (sourceRevision({reinterpret_cast<const char*>(bytes->data()),bytes->size()})!=revision)
        return invalid("Map changed. Refresh the project.");
    auto header=readImageInfo(*bytes,file);
    if (!header) return std::unexpected(header.error());
    if (std::uint64_t(header->size.width)*std::uint64_t(header->size.height)>64ull*1024*1024)
        return invalid("Image exceeds the preview limit.");
    auto decoded=decodeImage(*bytes,file);
    if (!decoded) return std::unexpected(decoded.error());
    auto map=grey ? room::EnvironmentMap::fromGrey(*decoded) : room::EnvironmentMap::fromRgb(*decoded);
    if (!map) return std::unexpected(map.error());
    return MapImage{file,revision,std::make_shared<const room::EnvironmentMap>(std::move(*map))};
}
Status RoomEdit::interfaceSpeech(Session& owner,const std::string& key,const std::string& field,const Json& value) const
{
    static const Keys fields{"font","color","outline_color","outline_width"};
    if (classify(path)!=Kind::Interface || !key.starts_with("/objects/") ||
        key.find('/',9)!=std::string::npos || selection.locked.contains(key) || !fields.contains(field) ||
        !root.contains(Pointer(key)) || !root.at(Pointer(key)).is_object()) return invalid("Select an unlocked interface object.");
    Json next=root;
    auto& object=next.at(Pointer(key));
    if (object.contains("speech") && !object.at("speech").is_object()) return invalid("Repair speech settings first.");
    if (value.is_null()) {
        if (object.contains("speech")) {
            object["speech"].erase(field);
            if (object["speech"].empty()) object.erase("speech");
        }
    } else {
        Json probe={{"id","sample"},{"position",{0,0}},{"speech",{{field,value}}}};
        auto bytes=Json{{"version",1},{"id","preview"},{"objects",Json::array({probe})}}.dump();
        auto decoded=room::decodeInterfaceResource(std::as_bytes(std::span(bytes)),"Preview.interface.json");
        if (!decoded) return std::unexpected(decoded.error());
        object["speech"][field]=value;
    }
    return commit(owner,next);
}

Status RoomEdit::interfaceProperty(Session& owner,const std::string& name,const Json& value) const
{
    static const Keys fields{"id","script","position","visible","modal","persistent","order","pauseable"};
    if (classify(path)!=Kind::Interface || !root.is_object() || !fields.contains(name) || (name=="id" && value.is_null()))
        return invalid("Unsupported interface property.");
    if (name=="id" && value.is_string() && (!root.contains("id") || root.at("id")!=value))
        if (auto problem=entityNameProblem(value.get<std::string>()); !problem.empty()) return invalid(problem);
    Json next=root,probe={{"version",1},{"id","preview"}};
    if (value.is_null()) next.erase(name);
    else next[name]=probe[name]=value;
    auto bytes=probe.dump();
    auto result=room::decodeInterfaceResource(std::as_bytes(std::span(bytes)),"Preview.interface.json");
    if (!result) return std::unexpected(result.error());
    if (name=="script" && result->script && !owner.index().contains(result->script->string()))
        return invalid("Select an existing script.");
    return commit(owner,next);
}

Status RoomEdit::setting(Session& owner,const std::string& name,const Json& value,const MapImage* verified) const
{
    if (classify(path)!=Kind::Room) return invalid("Only available in rooms.");
    if (!root.is_object() || (name!="camera" && name!="scale_map" && name!="light_map"))
        return invalid("Unsupported setting.");
    Json next=root;
    if (value.is_null()) next.erase(name);
    else {
        Json probe={{name,value}};
        if (name=="camera" || name=="scale_map") {
            if (!root.contains("size")) return invalid("Set room dimensions first.");
            probe["size"]=root.at("size");
        }
        if (name=="light_map") {
            if (!value.is_string() || !root.contains("light_maps") || !root.at("light_maps").contains(value.get<std::string>()))
                return invalid("Select a declared light map.");
            const auto key=value.get<std::string>();
            probe["light_maps"][key]=root.at("light_maps").at(key);
        }
        auto data=check(probe);
        if (!data) return std::unexpected(data.error());
        if (data->scaleMap && data->scaleMap->image) {
            const auto& file=data->scaleMap->image->string();
            const bool replaced=!root.contains("scale_map") || !root.at("scale_map").contains("image") ||
                                root.at("scale_map").at("image")!=file;
            if (replaced) {
                if (!image(owner,file)) return invalid("Choose an existing scale image.");
                auto stamp=owner.index().at(file).fingerprint;
                if (verified) {
                    if (verified->file!=file || verified->revision!=stamp || !verified->data ||
                        verified->data->channels()!=room::EnvironmentMap::Channels::Grey)
                        return invalid("Scale image changed. Choose it again.");
                } else if (auto loaded=loadMap(owner.project(),file,stamp,true); !loaded) return std::unexpected(loaded.error());
            }
        }
        if (name=="camera" && next.contains(name) && next.at(name).is_object()) next[name].update(value);
        else next[name]=value;
    }
    return commit(owner,next);
}
Status RoomEdit::light(Session& owner,const std::string& oldName,const std::string& name,const std::string& file,bool clearInitial) const
{
    if (classify(path)!=Kind::Room) return invalid("Only available in rooms.");
    if (!root.is_object() || (oldName.empty() && name.empty())) return invalid("Enter a light map name.");
    Json next=root;
    if (!next.contains("light_maps")) next["light_maps"]=Json::object();
    auto& maps=next["light_maps"];
    if (!maps.is_object() || (!oldName.empty() && !maps.contains(oldName))) return invalid("Invalid light map.");
    if (!oldName.empty()) maps.erase(oldName);
    if (!name.empty()) {
        if (maps.contains(name) || maps.size()>=room::maxLightMaps) return invalid("Duplicate name or too many maps.");
        if (!image(owner,file)) return invalid("Choose an existing light image.");
        if (auto data=check({{"light_maps",{{name,file}}}}); !data) return std::unexpected(data.error());
        maps[name]=file;
    }
    if (!oldName.empty() && next.contains("light_map") && next.at("light_map")==oldName) {
        if (!name.empty()) next["light_map"]=name;
        else if (clearInitial) next.erase("light_map");
        else return invalid("Clear the initial selection or choose another map.");
    }
    return commit(owner,next);
}
} // namespace schuimm::editor::visual

#include "Editor/Preview.h"
#include "VisualPanel.h"
#include "Core/Common/GeometryPredicates.h"
#include "Navigation/Polygon.h"
#include "Room/SceneComposition.h"
#include <wx/choicdlg.h>
#include <wx/textdlg.h>
#include <algorithm>
#include <cmath>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
using json::Json;
using Mode=RoomTools::Mode;
namespace {
void error(wxWindow* w,const std::string& message)
{
    wxMessageBox(text(message),"Room",wxOK|wxICON_WARNING,w);
}
std::string choose(wxWindow* w,const wxString& title,const std::vector<std::string>& values)
{
    wxArrayString choices;
    for (auto& v : values) choices.Add(text(v));
    if (choices.empty()) { error(w,"No matching resources available."); return {}; }
    return utf8(wxGetSingleChoice(title,"Room",choices,w));
}
std::string number(float n) { return utf8(wxString::FromCDouble(double(n),3)); }
std::string xy(Vec2 p) { return number(p.x)+", "+number(p.y); }
Json point(Vec2 p) { return Json::array({p.x,p.y}); }
}
room::Perspective RoomTools::scale(Vec2 size) const
{
    if (!perspective || !env.scale) return {};
    if (!env.scale->image) return room::Perspective::linear(*env.scale);
    if (!grey.data || size.x<=0 || size.y<=0) return {};
    return room::Perspective::texture(grey.data,{int(size.x),int(size.y)},env.scale->minScale,env.scale->maxScale);
}
void RoomTools::testPath()
{
    path.reset();
    if (mode!=Mode::Path) return;
    if (!map) { info=navIssue.empty() ? "Building navigation..." : navIssue; return; }
    if (!from) { info="Click a start point"; return; }
    if (!to) { info="Start "+xy(*from)+"   Click a destination"; return; }
    auto result=route(map,*from,*to,nearest ? navigation::DestinationPolicy::NearestReachable : navigation::DestinationPolicy::Strict);
    if (!result) { info=result.error().message; return; }
    path=std::move(*result);
    info=(path->destination==*to ? "Reachable   " : "Nearest reachable   ")+xy(path->destination)+
         "   Requested "+xy(*to)+"   Length "+number(float(path->path.length));
}
bool RoomTools::pollMap()
{
    if (building.valid()) {
        if (building.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return false;
        auto result=building.get();
        if (pending==navRevision) {
            if (result) map=*result;
            else navIssue=result.error().message;
            testPath();
            return true;
        }
    }
    if (!map && navIssue.empty()) {
        pending=navRevision;
        try {
            building=std::async(std::launch::async,[data=snapshot]()->Result<Map> {
                try { return navigationMap(data); }
                catch (const std::bad_alloc&) { return makeError(ErrorCode::InvalidState,"Insufficient memory for navigation."); }
            });
        } catch (const std::system_error&) { navIssue="Cannot start navigation worker."; return true; }
    }
    return false;
}
void VisualPanel::resetRoom()
{
    auto& t=tools_;
    const auto root=isInterface() ? (context_.background.empty() ? Json::object() :
                    roomSource(owner_.source(context_.background))) : roomSource(doc_->text);
    auto env=environment(owner_,root);
    if (isInterface() || env.initial!=t.env.initial || env.screen!=t.env.screen || env.snap!=t.env.snap) {
        t.camera=env.camera(isInterface() ? scene_.backgroundSize : scene_.size);
        t.follow.reset();
    }
    if (!isInterface()) t.camera.setBounds(RectF{0,0,scene_.size.x,scene_.size.y});
    t.env=std::move(env);
    if (t.previewLight && !t.env.lights.contains(*t.previewLight)) t.previewLight.reset();
    Json data=Json::object();
    for (auto field : {"size","navigation"}) if (!isInterface() && root.contains(field)) data[field]=root.at(field);
    auto revision=sourceRevision(data.dump());
    if (revision!=t.navRevision) {
        t.navRevision=revision;
        t.snapshot=std::move(data);
        t.map.reset();
        t.navIssue.clear();
        if (!t.snapshot.contains("navigation") || !t.snapshot["navigation"].contains("walkable_areas") ||
            t.snapshot["navigation"]["walkable_areas"].empty()) t.navIssue="No walkable areas.";
        t.testPath();
    }
    if (t.mode==Mode::Shape && !t.creating) {
        t.info.clear();
        const auto* e=scene_.find(primary());
        if (!e || !e->features) t.mode=Mode::Artwork;
        else {
            t.owner=e->pointer;
            auto& f=*e->features;
            switch (t.shape.kind) {
                case ShapeKind::Speech: t.shape=f.speech; break;
                case ShapeKind::Approach: t.shape=f.approach; break;
                case ShapeKind::Depth: t.shape=f.depth; break;
                default: t.shape=f.hit; break;
            }
            if (t.shape.malformed) t.mode=Mode::Artwork;
        }
    }
}
bool VisualPanel::navigateGeometry(const std::string& pointer)
{
    auto matches=[&](const std::string& path) {
        return pointer==path || pointer.starts_with(path+"/");
    };
    auto reveal=[&](std::string key,std::string path) {
        if (auto points=nodes_.points.find(key);points!=nodes_.points.end()) {
            if (!path.ends_with("/depth_line")) path+="/points";
            if (matches(path)) for (std::size_t i=0;i<points->second.size();++i)
                if (matches(path+"/"+std::to_string(i))) { key=pointKey(key,i); break; }
        }
        revealNode(key);
        return true;
    };
    if (matches("/camera")) return reveal(cameraNode,"/camera");
    if (matches("/scale_map")) return reveal(nodes_.find(mapNode) ? mapNode : perspectiveNode,"/scale_map");
    if (matches("/light_maps") || matches("/light_map")) {
        for (const auto& row : nodes_.rows)
            if (row.kind==NodeKind::Light && matches("/light_maps/"+row.label)) return reveal(row.key,"");
        return reveal(lightingNode,"");
    }
    for (const auto& row : nodes_.rows)
        if ((row.kind==NodeKind::Geometry || (row.kind==NodeKind::Element && row.shape)) && matches(row.key))
            return reveal(row.key,row.key);
    return false;
}
void VisualPanel::applySetting(Status result,std::string target)
{
    if (!result) { error(this,result.error().message); return; }
    publish(selected(),false);
    if (!target.empty()) revealNode(target);
}
void VisualPanel::switchMode(Mode mode)
{
    cancel();
    if (mode==Mode::Artwork && tools_.mode==Mode::Shape) detail_.clear();
    tools_.mode=mode;
    tools_.info.clear();
    tools_.vertex=tools_.hot=-1;
    if (mode==Mode::Path) tools_.testPath();
    if (mode!=Mode::Follow) tools_.follow.reset();
    ++generation_;
    refresh();
    picked_();
    canvas_->SetFocus();
}
void VisualPanel::beginShape(ShapeKind kind,bool rectangle,bool create)
{
    auto& t=tools_;
    if (t.cameraView) return;
    if (create && kind==ShapeKind::Hit) {
        const auto* e=scene_.find(primary());
        if (e && e->features && !e->features->hit.inherited && !e->features->hit.points.empty() &&
            wxMessageBox("Replace the hit area when the new shape is complete?","Hit Area",wxYES_NO|wxNO_DEFAULT,this)!=wxYES) return;
    }
    if (create && (kind==ShapeKind::Region || kind==ShapeKind::Walk)) {
        selection_.selected.clear();
        folder_=kind==ShapeKind::Walk ? walks : regions;
    }
    detail_.clear();
    t.owner=create && kind==ShapeKind::Walk ? walks : create && kind==ShapeKind::Region ? regions : primary();
    t.shape={kind,rectangle,false,{},{}};
    if (!create) {
        auto* e=scene_.find(t.owner);
        if (!e || !e->features) return;
        auto& f=*e->features;
        t.shape=kind==ShapeKind::Approach ? f.approach : kind==ShapeKind::Speech ? f.speech :
                kind==ShapeKind::Depth ? f.depth : f.hit;
    }
    switchMode(Mode::Shape);
    t.creating=create;
    refresh();
    ++generation_;
    picked_();
    t.info=create ? (rectangle ? "Drag opposite corners" : "Click vertices. Enter finishes, Esc cancels.") :
           t.shape.inherited ? "Inherited from actor resource" : "Drag handles or edges. Double-click an edge to insert. Delete removes a vertex.";
}
void VisualPanel::saveShape()
{
    auto& t=tools_;
    auto shape=t.shape;
    const auto key=t.owner;
    const bool create=t.creating;
    const int vertex=t.vertex;
    t.creating=false;
    t.dragging=false;
    if (canvas_->HasCapture()) canvas_->ReleaseMouse();
    if (readOnly_ || failed_ || t.cameraView || selection_.locked.contains(key)) return;
    if (auto problem=shape.defect(scene_.size); !problem.empty()) {
        // Keep a repair draft so more than one bad vertex can be fixed.
        // Never publish the draft to the authoritative document.
        t.creating=create;
        t.info="Invalid geometry. "+problem+"  Esc cancels.";
        ++generation_;
        picked_();
        refresh();
        return;
    }
    if (specialised()) {
        auto result=saveLocalShape(shape);
        if (!result) { t.creating=create; t.info="Invalid geometry. "+result.error().message; refresh(); return; }
        saveDefinition(result);
        return;
    }
    RoomEdit edit(doc_,selection_);
    if (shape.kind==ShapeKind::Walk || shape.kind==ShapeKind::Region) {
        const auto* existing=scene_.find(key);
        std::string id=existing ? existing->id : "";
        const bool ask=create || id.empty();
        if (ask) {
            const std::string prefix=shape.kind==ShapeKind::Walk ? "walk_area_" : "region_";
            int n=1;
            do id=prefix+std::to_string(n++);
            while (std::ranges::contains(scene_.elements,id,&Element::id));
        }
        Result<Keys> result;
        for (;;) {
            if (ask) {
                const auto name=utf8(wxGetTextFromUser("Identifier (letters, digits and underscores)","Area",text(id),this));
                if (name.empty()) {
                    if (!create) { switchMode(Mode::Artwork); return; }
                    // Dismissing the prompt returns to the unsaved drawing.
                    t.mode=Mode::Shape;
                    t.owner=key;
                    t.shape=shape;
                    t.creating=true;
                    t.info.clear();
                    ++generation_;
                    canvas_->SetFocus();
                    refresh();
                    picked_();
                    return;
                }
                id=name;
            }
            result=edit.area(owner_,key,shape,id);
            if (result || !ask) break;
            error(this,result.error().message);
        }
        if (result) {
            select({});
            publish(result,false);

            select(*result->begin());
            beginShape(shape.kind,false,false);

        } else {
            error(this,result.error().message);
            select(existing ? key : "");
            picked_();
        }
    } else {
        auto result=edit.geometry(owner_,key,shape.kind,&shape);
        if (!result) { resetRoom(); error(this,result.error().message); }
        else applySetting(result);
    }
    t.info.clear();
    if (t.mode==Mode::Shape) t.vertex=vertex;
    ++generation_;
    canvas_->SetFocus();
    refresh();
    picked_();
}
void VisualPanel::undoPoint()
{
    auto& t=tools_;
    if (!t.creating) return;
    if (t.dragging || t.shape.points.empty()) cancel();
    else if (t.shape.rectangle) t.shape.points.clear();
    else t.shape.points.pop_back();
    t.info.clear();
    refresh();
}
void VisualPanel::roomAction(Action action)
{
    if (readOnly_ || !canModifyEntries()) return;
    const auto* e=scene_.find(primary());
    if (!e || (e->collection!=walks && e->collection!=regions)) return;
    RoomEdit edit(doc_,selection_);
    if (action==Action::Delete) {
        if (wxMessageBox("Delete selected areas? Check script references.","Room",wxYES_NO|wxNO_DEFAULT,this)==wxYES)
            publishDeletion(edit.erase(owner_));
        return;
    }
    if (!e->features || selected().size()!=1 || (action!=Action::Duplicate && action!=Action::Rename)) return;
    auto shape=e->features->hit;
    const bool copy=action==Action::Duplicate;
    const auto key=copy ? e->collection : e->pointer;
    auto name=utf8(wxGetTextFromUser("Identifier. Check references in scripts.","Room",text(e->id+(copy ? "_copy" : "")),this));
    if (!name.empty()) {
        auto result=copy ? edit.area(owner_,key,shape,name) : edit.renameArea(owner_,key,name);
        publish(result);
        if (result) { select(*result->begin()); picked_(); }
    }
}
void VisualPanel::Command::append(wxMenu& menu) const
{
    auto* item=menu.Append(wxID_ANY,label);
    item->Enable(enabled);
    menu.Bind(wxEVT_MENU,[invoke=run](wxCommandEvent&) { invoke(); },item->GetId());
}

void VisualPanel::pointCommands(Commands& out,const Shape& shape,const wxString& section)
{
    if (shape.inherited || shape.rectangle || shape.points.size()<2 ||
        (!shape.closed() && shape.kind!=ShapeKind::Depth)) return;
    const auto kind=shape.kind;
    const int count=int(shape.points.size());
    const bool active=tools_.mode==Mode::Shape && tools_.shape.kind==kind && tools_.owner==primary();

    const bool allowed=canModifyEntries() && !tools_.cameraView && !tools_.creating && !selection_.hidden.contains(primary());
    auto modify=[this,kind,count](bool remove) {
        if (tools_.mode!=Mode::Shape || tools_.shape.kind!=kind) beginShape(kind,false,false);
        auto& points=tools_.shape.points;
        if (!canModifyEntries() || int(points.size())!=count || tools_.shape.inherited || tools_.cameraView) return;
        int i=tools_.vertex<count ? tools_.vertex : -1;
        if (i<0) {
            std::vector<std::string> labels;
            for (int n=0;n<count;++n) labels.push_back(std::to_string(n+1)+"  ("+xy(points[std::size_t(n)])+")");
            auto chosen=choose(this,remove ? "Delete point" : "Insert beside point",labels);
            if (chosen.empty()) return;
            i=int(std::ranges::find(labels,chosen)-labels.begin());
        }
        if (remove) {
            points.erase(points.begin()+i);
            tools_.vertex=std::min(i,count-2);
        } else {
            if (i==count-1 && kind==ShapeKind::Depth) --i;
            const auto middle=(points[std::size_t(i)]+points[std::size_t((i+1)%count)])*.5f;
            points.insert(points.begin()+i+1,middle);
            tools_.vertex=i+1;
        }
        saveShape();
    };
    const auto limit=shape.closed() ? navigation::maxPolygonVertices : room::maxDepthLinePoints;
    out.push_back({"Insert Point",[modify]{modify(false);},allowed && shape.points.size()<limit,section,true});
    if (active && tools_.vertex>=0)
        out.push_back({"Delete Point",[modify]{modify(true);},allowed && count>(shape.closed()?3:2),section,false});
}

VisualPanel::Commands VisualPanel::commands(const std::string& group,bool toolbar)
{
    Commands out;
    auto& t=tools_;
    const bool write=!readOnly_ && !failed_ && !t.cameraView;
    wxString section;
    auto add=[&](const wxString& title,std::function<void()> run,bool enabled=true,bool show=true) {
        out.push_back({title,std::move(run),enabled,section,show});
    };
    auto done=[this] { switchMode(Mode::Artwork); };
    if (toolbar && t.mode!=Mode::Artwork) {
        if (t.mode==Mode::Shape && t.creating) {
            if (!t.shape.rectangle) {
                add("Finish",[this]{saveShape();},write && t.shape.points.size()>=(t.shape.closed()?3u:2u));
                add("Undo Last Point",[this] { undoPoint(); canvas_->SetFocus(); },!t.shape.points.empty());
            }
            add("Cancel",done);
            return out;
        }
        if (t.mode==Mode::Path) {
            add(t.nearest ? "Nearest Reachable" : "Strict",[this] {
                tools_.nearest=!tools_.nearest; tools_.testPath();
            });
            add("Reset",[this]{ tools_.from.reset(); tools_.to.reset(); tools_.testPath(); });
        }
        if (t.mode==Mode::Shape) pointCommands(out,t.shape,"Points");
        if (t.mode==Mode::Camera || t.mode==Mode::Follow) {
            environmentCommands(out,true);
            std::erase_if(out,[](const Command& c){return c.section!="Preview Camera";});
        }
        add(t.info.starts_with("Invalid") ? "Discard Draft" : "Done",done);
        return out;
    }
    if (specialised()) { definitionCommands(out); return out; }
    const auto* target=scene_.find(group);
    if (group.empty() || (target && target->collection=="/objects")) {
        const auto id=target ? target->id : std::string{};
        if (!target || !id.empty()) add("Behaviour...",[this,id]{if (behaviour) behaviour(id);});
        auto file=stringAt(roomSource(doc_->text),"script");
        if (!file.empty()) add("Open Script",[this,file]{if (openAsset) openAsset(file);});
    }
    if (isInterface()) interfaceCommands(out,group);
    auto node=nodes_.find(group);
    if (node && node->owner=="/environment") {
        environmentCommands(out,toolbar);
        return out;
    }
    if (node && node->shape && node->key!=node->owner) {
        const auto* owner=scene_.find(node->owner);
        if (!owner || !owner->features || node->malformed) return out;
        const bool enabled=write && canModifyEntries() && !selection_.hidden.contains(node->owner);
        if (node->index<0)
            add("Edit on Canvas",[this,kind=*node->shape]{beginShape(kind,false,false);},enabled);
        if (*node->shape==ShapeKind::Depth || *node->shape==ShapeKind::Hit || node->index>=0)
            pointCommands(out,*node->shape==ShapeKind::Depth ? owner->features->depth : owner->features->hit,"Points");
        return out;
    }
    const auto* e=scene_.find(group);
    const bool single=e && selected().size()==1 && group==primary();
    const bool root=group.empty() && !toolbar;
    auto creation=[&](const char* title,const char* collection,Form form) {
        if (root || group==collection)
            add(title,[this,collection,form]{addElement(collection,form);},write);
    };
    creation("New Sprite Layer...","/layers",Form::Sprite);
    creation("New Animated Layer...","/layers",Form::Animated);
    creation("New Sprite Object...","/objects",Form::Sprite);
    creation("New Animated Object...","/objects",Form::Animated);
    creation("New Text Object...","/objects",Form::Text);
    creation("New Object Without Artwork...","/objects",Form::Marker);
    if (!isInterface()) creation("Place Actor...","/actors",Form::Actor);
    const bool area=single && (e->collection==walks || e->collection==regions);
    const bool enabled=write && canModifyEntries() && !selection_.hidden.contains(group);
    if (!isInterface() && (root || group==walks))
        add("Draw Walkable Area",[this]{beginShape(ShapeKind::Walk,false,true);},write);
    if (group==walks || (area && e->collection==walks))
        add("Test Navigation",[this]{tools_.from.reset(); tools_.to.reset(); switchMode(Mode::Path);},!t.cameraView);
    if (!isInterface() && (root || group==regions)) {
        add("Draw Rectangular Region",[this]{beginShape(ShapeKind::Region,true,true);},write);
        add("Draw Polygonal Region",[this]{beginShape(ShapeKind::Region,false,true);},write);
    }
    if (area && e->features) {
        if (e->features->hit.malformed) return out;
        section="Shape";
        add("Edit Shape",[this,k=e->features->hit.kind]{beginShape(k,false,false);},enabled);
        pointCommands(out,e->features->hit,section);
        return out;
    }
    if (single && e->features) {
        auto absent=[&](ShapeKind kind) {return !nodes_.lookup.contains(group+"/"+memberName(kind));};
        if (!isInterface() && e->collection!="/actors" && absent(ShapeKind::Depth))
            add("Add Depth Line",[this]{beginShape(ShapeKind::Depth,false,true);},enabled);
        if (e->collection!="/layers") {
            if (e->form==Form::Actor) add("Test Route From Actor",[this,p=e->placement.position] {
                tools_.from=p; tools_.to.reset(); switchMode(Mode::Path);
            },!t.cameraView);
            if (absent(ShapeKind::Hit)) add(e->form==Form::Actor ? "Create Hit Area Override" : "Add Hit Area",[this] {
                auto choice=choose(this,"Hit area shape",{"Rectangle","Polygon"});
                if (!choice.empty()) beginShape(ShapeKind::Hit,choice=="Rectangle",true);
            },enabled);
            if (e->collection=="/objects") {
                if (!isInterface() && absent(ShapeKind::Approach)) add("Add Interaction",[this]{beginShape(ShapeKind::Approach,false,false);},enabled);
                if (absent(ShapeKind::Speech)) add("Add Speech Offset",[this]{beginShape(ShapeKind::Speech,false,false);},enabled);
            }
        }
    }
    if (e && group==primary()) {
        auto unlocked=selection_;
        unlocked.locked.clear();
        if (unlocked.common(scene_).flip) {
            section="Transform";
            add("Flip X",[this]{flip(true);},enabled);
            add("Flip Y",[this]{flip(false);},enabled);
        }
    }
    const bool animated=single && e->appearance && e->appearance->player;
    if (animated || (group.empty() && std::ranges::any_of(scene_.elements,[](const auto& item) {
        return item.appearance && item.appearance->player;
    }))) {
        section="Animation";
        add(playing_ ? "Pause" : "Play",[this]{playback();});
        add("Restart",[this] {
            for (auto& item : scene_.elements) (void)restart(item);
            lastFrame_=std::chrono::steady_clock::now();
            refresh();
        });
        if (animated) add("Preview...",[this]{previewOptions();});
    }
    return out;
}
namespace {
Transform2D mapping(const Scene& scene,const RoomTools& tools)
{
    auto* e=scene.find(tools.owner);
    return e ? shapeTransform(*e,tools.shape.kind) : Transform2D{};
}
std::vector<Vec2> handlesOf(const Shape& s)
{
    auto p=s.outline();
    if (!s.rectangle || p.size()!=4) return p;
    std::vector<Vec2> handles;
    for (unsigned i=0;i<4;++i) {
        handles.push_back(p[i]);
        handles.push_back((p[i]+p[(i+1)%4])*.5f);
    }
    return handles;
}
int nearVertex(const Shape& s,Transform2D map,Vec2 cursor,float radius)
{
    int index=0;
    for (auto v : handlesOf(s)) {
        if (length(map.apply(v)-cursor)<=double(radius)) return index;
        ++index;
    }
    return -1;
}
int edgeOf(const Shape& shape,Transform2D map,Vec2 p,float radius)
{
    const auto points=shape.outline();
    if (points.size()<2) return -1;
    for (std::size_t i=0;i+1<points.size() || (shape.closed() && i<points.size());++i) {
        const auto a=map.apply(points[i]),b=map.apply(points[(i+1)%points.size()]);
        const auto d=b-a;
        if (dot(d,d)<=0) continue;
        auto t=std::clamp(float(dot(p-a,d)/dot(d,d)),0.f,1.f);
        if (length(p-(a+d*t))<=double(radius)) return int(i+1);
    }
    return -1;
}
}
bool VisualPanel::geometryDown(wxMouseEvent& event)
{
    auto& t=tools_;
    const auto p=settings_.snap!=event.ShiftDown() ? Viewport::snap(start_,settings_.spacing) : start_;
    if (t.mode==Mode::Path) {
        if (!t.from || t.to) { t.from=start_; t.to.reset(); }
        else t.to=start_;
        t.testPath(); refresh(); return true;
    }
    if (t.mode==Mode::Sample) return true;
    if (t.mode==Mode::Artwork) {
        if (overlays_ && activeTool_==Tool::Move) for (const auto& e : scene_.elements) {
            if (!e.features || selection_.hidden.contains(e.pointer)) continue;
            if (((e.collection==walks && t.showWalk) || (e.collection==regions && t.showRegions)) &&
                edgeOf(e.features->hit,{},start_,dip(6)/view_.zoom)>=0) {
                select(e.pointer); beginShape(e.features->hit.kind,false,false); return true;
            }
        }
        return false;
    }
    t.cursor=t.start=start_;
    t.cameraStart=t.camera.position();
    if (t.mode==Mode::Camera || t.mode==Mode::Follow) {
        t.dragging=true;
        canvas_->CaptureMouse();
        if (t.mode==Mode::Follow) t.follow=start_;
        else if (auto b=t.camera.visibleWorldRect(); start_.x<b.x || start_.y<b.y || start_.x>b.x+b.width || start_.y>b.y+b.height) { t.camera.setPosition(p); t.cameraStart=p; }
        refresh();
        return true;
    }
    if (readOnly_ || t.shape.malformed || !showingOverlays() || t.shape.inherited || selection_.locked.contains(t.owner) ||
        selection_.hidden.contains(t.owner)) return true;
    const auto map=mapping(scene_,t);
    auto inv=map.inverse();
    if (!inv) return true;
    auto& s=t.shape;
    t.original=s;
    auto radius=dip(7)/view_.zoom;
    const auto hit=nearVertex(s,map,start_,radius);
    t.vertex=hit;
    if (t.creating) {
        if (s.rectangle) {
            s.points={inv->apply(p),inv->apply(p)};
            t.vertex=4;
        } else {
            if (hit==0 && s.closed() && s.points.size()>=3) { saveShape(); return true; }
            const auto limit=s.closed() ? navigation::maxPolygonVertices : room::maxDepthLinePoints;
            if (s.points.size()>=limit) t.info="Invalid geometry. Point limit reached.";
            else if (hit<0) s.points.push_back(inv->apply(p));
            refresh();
            return true;
        }
    } else if (s.kind==ShapeKind::Approach || s.kind==ShapeKind::Speech) {
        t.vertex=0;
        s.points={inv->apply(p)};
    } else if (hit<0) {
        const auto edge=edgeOf(s,map,start_,radius);
        if (edge<0 && (!s.closed() || s.outline().size()<3 ||
            locatePoint(inv->apply(start_),s.outline())==PointLocation::Outside)) {
            for (const auto& e : scene_.elements) {
                if (!e.features || selection_.hidden.contains(e.pointer)) continue;
                if (((e.collection==walks && t.showWalk) || (e.collection==regions && t.showRegions)) &&
                    edgeOf(e.features->hit,{},start_,radius)>=0) { select(e.pointer); picked_(); return true; }
            }
            return true;
        }
        if (edge>=0 && !s.rectangle && (event.LeftDClick() || event.AltDown())) {
            s.points.insert(s.points.begin()+edge,inv->apply(p));
            t.vertex=edge;
            saveShape();
            return true;
        }
    }
    t.dragging=true;
    canvas_->CaptureMouse();
    refresh();
    return true;
}
bool VisualPanel::geometryMotion(wxMouseEvent& event)
{
    auto& t=tools_;
    if (t.mode==Mode::Artwork) return false;
    auto cursor=canvasPoint(*canvas_,event.GetPosition());
    if (!cursor) { if (t.dragging) cancel(); return true; }
    t.cursor=view_.document(*cursor);
    const bool snap=settings_.snap!=event.ShiftDown();
    auto p=snap ? Viewport::snap(t.cursor,settings_.spacing) : t.cursor;
    // Snap the moved anchor. The grabbed point can lie anywhere between grid lines.
    auto moved=[&](Vec2 anchor) {
        anchor+=t.cursor-t.start;
        return snap ? Viewport::snap(anchor,settings_.spacing) : anchor;
    };
    if (t.mode==Mode::Sample) {
        t.info=xy(t.cursor)+"   Perspective "+number(t.scale(scene_.size).scale(t.cursor));
        if (t.rgb.data && scene_.size.x>0 && scene_.size.y>0) {
            auto rgb=t.rgb.data->sample({int(scene_.size.x),int(scene_.size.y)},t.cursor);
            t.info+="   RGB";
            for (auto c : rgb) t.info+=" "+number(c);
        }
    } else if (t.mode==Mode::Shape) {
        auto map=mapping(scene_,t);
        auto inv=map.inverse();
        if (!inv) return true;
        auto& s=t.shape;
        if (t.dragging) {
            if (t.vertex<0) {
                s=t.original;
                const auto anchor=map.apply(s.points.front());
                s.move(inv->applyVector(moved(anchor)-anchor));
            } else if (s.rectangle) s.resize(t.vertex,inv->apply(p));
            else s.points.at(std::size_t(t.vertex))=inv->apply(p);
            t.info=xy(inv->apply(p));
            if (auto problem=s.defect(scene_.size); !problem.empty()) t.info="Invalid geometry. "+problem;
        } else {
            t.hot=nearVertex(s,map,t.cursor,dip(7)/view_.zoom);
            canvas_->SetCursor(wxCursor(t.hot>=0 ? wxCURSOR_HAND : wxCURSOR_CROSS));
        }
    } else if (t.dragging && t.mode==Mode::Camera) t.camera.setPosition(moved(t.cameraStart));
    else if (t.dragging && t.mode==Mode::Follow) t.follow=t.cursor;
    canvas_->Refresh(false);
    return true;
}
void VisualPanel::geometryUp(wxMouseEvent& event)
{
    auto& t=tools_;
    if (auto c=canvasPoint(*canvas_,event.GetPosition()); !c || view_.document(*c)!=t.start || t.cursor!=t.start) geometryMotion(event);
    if (!t.dragging) return;
    t.dragging=false;
    if (canvas_->HasCapture()) canvas_->ReleaseMouse();
    if (t.mode!=Mode::Shape) { ++generation_; picked_(); return; }
    if (t.creating && t.shape.rectangle) {
        auto& a=t.shape.points[0];
        auto& b=t.shape.points[1];
        if (a.x>b.x) std::swap(a.x,b.x);
        if (a.y>b.y) std::swap(a.y,b.y);
    }
    if (t.shape.points!=t.original.points) saveShape();
    else { ++generation_; refresh(); picked_(); }
}
bool VisualPanel::geometryKey(wxKeyEvent& event)
{
    auto& t=tools_;
    if (t.mode==Mode::Artwork) return false;
    int k=event.GetKeyCode();
    if (t.mode==Mode::Shape && !t.creating && !t.dragging && (k==WXK_F2 || (event.CmdDown() && k=='D'))) {
        roomAction(k==WXK_F2 ? Action::Rename : Action::Duplicate);
        return true;
    }
    if (event.CmdDown()) { event.Skip(); return true; }
    if (k==WXK_ESCAPE) {
        if (!t.dragging && !t.creating && t.info.starts_with("Invalid")) {
            resetRoom();
            ++generation_;
            picked_();
            refresh();
            return true;
        }
        if (t.creating) switchMode(Mode::Artwork);
        else if (t.dragging) { cancel(); t.info.clear(); refresh(); }
        else switchMode(Mode::Artwork);
    } else if (t.mode==Mode::Shape && !readOnly_ && !t.dragging && !t.shape.inherited && !selection_.locked.contains(t.owner)) {
        auto& s=t.shape;
        if (k==WXK_RETURN && t.creating) saveShape();
        if (k==WXK_DELETE || k==WXK_BACK) {
            if (t.creating) { if (!s.points.empty()) s.points.pop_back(); refresh(); }
            else if (!s.rectangle && t.vertex>=0 && std::size_t(t.vertex)<s.points.size()) {
                if (s.points.size()<=(s.closed()?3u:2u)) {
                    t.info=s.closed() ? "Keep at least three polygon points." : "Keep at least two depth points.";
                    refresh();
                    return true;
                }
                s.points.erase(s.points.begin()+t.vertex);
                t.vertex=-1;
                saveShape();
            } else if (s.kind==ShapeKind::Walk || s.kind==ShapeKind::Region) roomAction(Action::Delete);
        }
    }
    return true;
}
void VisualPanel::setScale(const RoomEdit& edit,const Json& value)
{
    auto& t=tools_;
    if (!value.contains("image") || !value.at("image").is_string() ||
        (t.env.scale && t.env.scale->image && t.env.scale->image->string()==value.at("image").get<std::string>())) {
        applySetting(edit.setting(owner_,"scale_map",value),nodeKey()==perspectiveNode ? mapNode : nodeKey());
        return;
    }
    auto file=value.at("image").get<std::string>();
    auto it=owner_.index().find(file);
    if (it==owner_.index().end() || it->second.kind!=Kind::Image || t.validating.valid()) {
        error(this,"Choose an indexed image after the pending check finishes.");
        return;
    }
    t.pendingEdit=edit;
    t.candidate=value;
    t.info="Checking grayscale image...";
    try {
        t.validating=std::async(std::launch::async,[project=owner_.project(),file,stamp=it->second.fingerprint]() -> Result<MapImage> {
            try { return loadMap(project,file,stamp,true); }
            catch (const std::bad_alloc&) { return makeError(ErrorCode::InvalidState,"Insufficient memory for scale map."); }
        });
    } catch (const std::system_error&) { t.info="Cannot start map decoder."; }
    refresh();
}
bool VisualPanel::treeKey(int key,bool command)
{
    if (specialised()) return false;
    if (key!=WXK_F2 && key!=WXK_DELETE && key!=WXK_BACK && !(command && key=='D')) return false;
    auto node=nodes_.find(nodeKey());
    if (!node || readOnly_ || failed_ || tools_.creating || tools_.dragging ||
        scene_.revision!=sourceRevision(doc_->text)) return true;
    if (node->kind==NodeKind::Element)
        perform(key==WXK_F2 ? Action::Rename : command && key=='D' ? Action::Duplicate : Action::Delete);
    else if (key!='D') editNode(key==WXK_F2);
    return true;
}

void VisualPanel::editNode(bool rename)
{
    auto node=nodes_.find(nodeKey());
    if (!node || !canModifyEntries() || tools_.creating || tools_.dragging ||
        scene_.revision!=sourceRevision(doc_->text) || (rename ? !node->renameable() : !node->deletable())) return;
    if (node->kind==NodeKind::Light) { manageLight(!rename); return; }
    if (node->kind==NodeKind::ScalePoint) { changeScalePoint(true); return; }
    if (node->kind==NodeKind::Point) {
        if (tools_.cameraView || tools_.mode!=Mode::Shape || tools_.owner!=node->owner ||
            tools_.vertex!=node->index || tools_.shape.kind!=node->shape) return;
        Commands choices;
        pointCommands(choices,tools_.shape,"Points");
        for (auto& action : choices) if (action.label=="Delete Point" && action.enabled) action.run();
        return;
    }
    RoomEdit edit(doc_,selection_);
    if (node->kind==NodeKind::Geometry) {
        if (wxMessageBox("Delete "+text(node->label)+"?","Room",wxYES_NO|wxNO_DEFAULT,this)!=wxYES) return;
        applySetting(edit.geometry(owner_,node->owner,*node->shape,nullptr),nodes_.afterDelete(*node));
    } else if (node->key==mapNode && wxMessageBox("Delete the scale map and restore 100% scale?",
               "Perspective",wxYES_NO|wxNO_DEFAULT,this)==wxYES)
        applySetting(edit.setting(owner_,"scale_map",nullptr),perspectiveNode);
}

void VisualPanel::changeScalePoint(bool remove)
{
    const auto node=nodes_.find(nodeKey());
    if (!node || !tools_.env.scale || tools_.env.scale->image || !canModifyEntries()) return;
    RoomEdit edit(doc_,selection_);
    auto scale=edit.source().at("scale_map");
    auto& points=scale.at("points");
    std::string target;
    if (remove) {
        if (node->kind!=NodeKind::ScalePoint || points.size()<=2 || std::size_t(node->index)>=points.size()) return;
        target=nodes_.afterDelete(*node);
        points.erase(std::size_t(node->index));
    } else {
        double y=0;
        if (!wxGetTextFromUser("Y in room pixels","Add scale point","",this).ToCDouble(&y) || !std::isfinite(y)) return;
        auto it=std::ranges::find_if(points,[y](const Json& p){return p.at("y").get<double>()>=y;});
        target=pointKey(mapNode,std::size_t(it-points.begin()));
        const auto value=room::evaluateScaleMap(*tools_.env.scale,float(y));
        points.insert(it,Json{{"y",y},{"scale",value}});
    }
    applySetting(edit.setting(owner_,"scale_map",scale),target);
}

void VisualPanel::manageLight(bool remove)
{
    const auto node=nodes_.find(nodeKey());
    if (!node || !canModifyEntries() || (node->kind!=NodeKind::Light && node->kind!=NodeKind::Lighting)) return;
    RoomEdit edit(doc_,selection_);
    const auto old=node->kind==NodeKind::Light ? node->label : std::string{};
    std::string name,file,target;
    if (remove) {
        if (old.empty() || wxMessageBox("Delete this light map? This clears Light Map on Entry if it uses this map. "
            "The image file is kept. Check script references.","Lighting",wxYES_NO|wxNO_DEFAULT,this)!=wxYES) return;
        target=nodes_.afterDelete(*node);
    } else {
        name=utf8(wxGetTextFromUser("Light map name. Check script references when renaming.","Lighting",text(old),this));
        if (name.empty() || name==old) return;
        if (old.empty()) file=choose(this,"Light image",owner_.choices(Kind::Image));
        else if (tools_.env.lights.contains(old)) file=tools_.env.lights.at(old);
        if (file.empty()) return;
        target=std::string(lightingNode)+"/"+name;
    }
    auto result=edit.light(owner_,old,name,file,true);
    if (result && tools_.previewLight==old) {
        tools_.previewLight.reset();
        if (!remove) tools_.previewLight=name;
    }
    applySetting(result,target);
}

void VisualPanel::environmentCommands(Commands& out,bool toolbar)
{
    auto& t=tools_;
    const auto node=nodes_.find(nodeKey());
    if (!node) return;
    const bool write=!readOnly_ && !failed_;
    wxString section="Camera";
    auto add=[&](const wxString& title,std::function<void()> run,bool enabled=true) {
        out.push_back({title,std::move(run),enabled,section,true});
    };
    if (node->kind==NodeKind::Environment) {
        add("Sample Under Pointer",[this] { switchMode(Mode::Sample); },!t.cameraView);
    } else if (node->kind==NodeKind::Camera) {
        add("Move Camera",[this]{switchMode(Mode::Camera);},!t.cameraView);
        add("Follow Target",[this]{lastFrame_=std::chrono::steady_clock::now(); switchMode(Mode::Follow);},!t.cameraView);
        if (!toolbar) add("Restore Defaults...",[this] {
            RoomEdit edit(doc_,selection_);
            if (wxMessageBox("Remove the saved camera settings?","Camera",wxYES_NO|wxNO_DEFAULT,this)==wxYES)
                applySetting(edit.setting(owner_,"camera",nullptr),cameraNode);
        },write);
        section="Preview Camera";
        add("Reset Preview",[this,&t]{t.camera=t.env.camera(scene_.size); revealNode(cameraNode);});
        add("Apply to Room",[this,&t] {
            applySetting(RoomEdit(doc_,selection_).setting(owner_,"camera",
                {{"position",point(t.camera.requestedPosition())},{"zoom",t.camera.zoom()}}),cameraNode);
        },write);
    } else if (node->kind==NodeKind::Lighting) {
        add("Add Light Map...",[this]{manageLight(false);},write);
    } else if (node->kind==NodeKind::Light) {
        add("Preview Map",[this,&t,name=node->label]{t.previewLight=name; ++generation_; refresh(); picked_();});
        add("Set as Entry Map",[this,name=node->label] {
            applySetting(RoomEdit(doc_,selection_).setting(owner_,"light_map",name));
        },write && node->label!=t.env.light);
    } else if (node->key==mapNode || (node->key==perspectiveNode && !nodes_.lookup.contains(mapNode))) {
        auto create=[this](bool texture,bool replace) {
            RoomEdit edit(doc_,selection_);
            if (replace && wxMessageBox("Replace the current scale map and its settings?",
                "Perspective",wxYES_NO|wxNO_DEFAULT,this)!=wxYES) return;
            if (texture) {
                auto file=choose(this,"Grayscale image",owner_.choices(Kind::Image));
                if (!file.empty()) setScale(edit,{{"type","texture"},{"image",file},{"min_scale",0.5},{"max_scale",1}});
            } else setScale(edit,{{"type","linear"},{"points",Json::array({
                Json{{"y",0},{"scale",0.5}},Json{{"y",int(scene_.size.y)},{"scale",1}}})}});
        };
        if (node->key==perspectiveNode) {
            add("New Linear Scale Map",[create]{create(false,false);},write);
            add("New Texture Scale Map...",[create]{create(true,false);},write);
        } else {
            if (node->kind==NodeKind::Linear) add("Add Scale Point...",[this]{changeScalePoint(false);},write && t.env.scale.has_value());
            add("Replace Scale Map...",[this,create] {
                auto choice=choose(this,"Replacement scale map",{"Linear","Texture"});
                if (!choice.empty()) create(choice=="Texture",true);
            },write);
        }
    }
}
} // namespace kit

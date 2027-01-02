#include "RigPanel.h"
#include "ArtworkDialog.h"
#include "Editor/Preview.h"
#include "Editor/Values.h"
#include "Fields.h"
#include "Properties.h"
#include "RigDialogs.h"
#include <wx/sizer.h>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
using animation::NodeProperty;
using values::member;
namespace {
constexpr Vec2 bottomCentre{.5f,1};
// The rest values in Properties. `part` is one component of a position or scale.
struct RestField {
    const char *name, *section, *label;
    NodeProperty property;
    int part;
    const char* normal;
    bool choice;
};
constexpr RestField restFields[]={
    {"x","Transform","X",NodeProperty::Position,0,"0",false},
    {"y","Transform","Y",NodeProperty::Position,1,"0",false},
    {"rotation","Transform","Rotation (degrees)",NodeProperty::Rotation,-1,"0",false},
    {"scale_x","Transform","Scale X",NodeProperty::Scale,0,"1",false},
    {"scale_y","Transform","Scale Y",NodeProperty::Scale,1,"1",false},
    {"flip_x","Transform","Flip X",NodeProperty::FlipX,-1,"false",true},
    {"flip_y","Transform","Flip Y",NodeProperty::FlipY,-1,"false",true},
    {"visible","Appearance","Visible",NodeProperty::Visible,-1,"true",true},
    {"opacity","Appearance","Opacity",NodeProperty::Opacity,-1,"1",false},
    {"tint","Appearance","Tint",NodeProperty::Tint,-1,"#FFFFFF",false},
    {"draw_order","Appearance","Draw order",NodeProperty::DrawOrder,-1,"0",false},
};
std::string number(float value) { return utf8(wxString::Format("%g",double(value))); }
std::string asText(const Json& value) { return value.is_string() ? value.get<std::string>() : value.dump(); }
// The value of a node as it is written, also when it is wrong. Empty: the default, or a missing component.
std::string writtenAt(const Json& entry, const RestField& field)
{
    const Json* value=member(entry,animation::nodePropertyName(field.property));
    if (!value) return {};
    if (field.part<0 || !value->is_array()) return asText(*value);
    const auto i=std::size_t(field.part);
    return i<value->size() && !(*value)[i].is_null() ? asText((*value)[i]) : std::string{};
}
// Whole numbers are written without a fraction.
// Of a position that fits the pointer, without the noise of a float.
double hundredths(float value) { return std::round(double(value)*100)/100; }
Json plain(double n) { return n==std::floor(n) && std::abs(n)<1e15 ? Json(std::int64_t(n)) : Json(n); }
} // namespace

bool RigPanel::ownsFocus() const
{
    for (const wxWindow* window=wxWindow::FindFocus();window;window=window->GetParent()) if (window==this) return true;
    return false;
}

// --- Selection ------------------------------------------------------------------------------
const ArtworkAlias* RigPanel::alias(const std::string& key) const
{
    const auto it=std::ranges::find(view_.aliases,key,&ArtworkAlias::key);
    return it==view_.aliases.end() ? nullptr : &*it;
}
Indices RigPanel::chosen() const
{
    Indices out;
    for (const auto& key : selected_) if (const auto* node=view_.node(key)) out.insert(node->index);
    return out;
}
const RigNodeView* RigPanel::single() const { return selected_.size()==1 ? view_.node(primary_) : nullptr; }
const Sheet* RigPanel::sheetOf(const RigNodeView& node) const
{
    return node.sheet.empty() ? nullptr : sheets_->find(owner_,node.sheet).get();
}
void RigPanel::select(const std::string& key, bool toggle)
{
    if (drag_==Drag::Edit) cancel();
    notice_.clear();
    // Only nodes can be selected together.
    const auto several=[&] { return view_.node(key) && !chosen().empty(); };
    if (!tree_.lookup.contains(key)) { selected_.clear(); primary_.clear(); }
    else if (!toggle || !several()) { selected_={key}; primary_=key; }
    else if (selected_.erase(key)) { if (primary_==key) primary_=selected_.empty() ? "" : *selected_.begin(); }
    else { selected_.insert(key); primary_=key; }
    refresh();
}
void RigPanel::choose(Keys keys, std::string primary)
{
    if (drag_==Drag::Edit) cancel();
    notice_.clear();
    std::erase_if(keys,[&](const auto& key) { return !tree_.lookup.contains(key); });
    selected_=std::move(keys);
    primary_=selected_.contains(primary) ? std::move(primary) : selected_.empty() ? std::string{} : *selected_.begin();
    refresh();
    picked_();
}
void RigPanel::chooseNodes(const Indices& nodes)
{
    Keys keys;
    for (int i : nodes) keys.insert(visual::nodeKey(i));
    choose(std::move(keys),nodes.empty() ? "" : visual::nodeKey(*nodes.begin()));
}
bool RigPanel::selectAll()
{
    if (view_.nodes.empty()) return false;
    Indices all;
    for (const auto& node : view_.nodes) all.insert(all.end(),node.index);
    chooseNodes(all);
    return true;
}
bool RigPanel::navigateGeometry(const std::string& pointer)
{
    std::string best;
    for (const auto& row : tree_.rows)
        if ((pointer==row.key || pointer.starts_with(row.key+"/")) && row.key.size()>best.size()) best=row.key;
    if (best.empty()) return false;
    choose({best});
    return true;
}
RigPanel::Selection RigPanel::followed(const RoomTree& next) const
{
    const auto places=followRig(tree_,next);
    auto at=[&](const std::string& key) { const auto it=places.find(key); return it==places.end() ? std::string{} : it->second; };
    Selection out;
    for (const auto& key : selected_) if (auto now=at(key); !now.empty()) out.keys.insert(std::move(now));
    out.primary=at(primary_);
    // When all of it is gone, the nearest parent that is left.
    if (!selected_.empty() && out.keys.empty())
        for (auto row=tree_.find(primary_);row && out.keys.empty();row=tree_.find(row->parent))
            if (auto now=at(row->parent); !now.empty()) out.keys={now};
    if (!out.keys.contains(out.primary)) out.primary=out.keys.empty() ? "" : *out.keys.begin();
    return out;
}

// --- Hide and lock --------------------------------------------------------------------------
Indices RigPanel::flagged(const std::string& key) const
{
    if (const auto* node=view_.node(key)) return branchOf(view_,{node->index});
    Indices all;
    if (key==rigNodes) for (const auto& node : view_.nodes) all.insert(all.end(),node.index);
    return all;
}
int RigPanel::flag(const std::string& key, bool lock) const
{
    const auto nodes=flagged(key);
    return nodes.empty() ? -1 : markOf(lock ? locked_ : hidden_,nodes);
}
void RigPanel::toggleFlag(const std::string& key, bool lock)
{
    cancel();
    toggleMark(lock ? locked_ : hidden_,flagged(key));
    refresh();
}

void RigPanel::sync(bool readOnly)
{
    readOnly_=readOnly || doc_->missing || doc_->conflict || !doc_->model.supported;
    const auto revision=sourceRevision(doc_->text);
    if (revision!=shown_ || (readOnly_ && drag_==Drag::Edit)) cancel();
    if (revision!=shown_) notice_.clear();
    if (revision!=shown_ || synced_!=owner_.revision()) {
        auto inputs=previewInputs(owner_,doc_->path);
        synced_=owner_.revision();
        if (revision!=shown_ || inputs!=inputs_) {
            if (drag_==Drag::Edit) cancel(); // It was about the old scene.
            inputs_=std::move(inputs);
            auto view=readRig(owner_,doc_->path,*sheets_);
            auto tree=rigTree(view);
            if (revision!=shown_) {
                constexpr std::size_t most=256;
                if (past_.size()>=most) past_.clear();
                past_[shown_]={selected_,primary_};
                // Undo and redo bring back what was selected in that text.
                const auto before=past_.find(revision);
                auto next=!applying_ && before!=past_.end() ? before->second : followed(tree);
                selected_=std::move(next.keys);
                primary_=std::move(next.primary);
                const auto places=followRig(tree_,tree);
                for (auto* marks : {&hidden_,&locked_}) {
                    Indices moved;
                    for (int i : *marks) if (const auto it=places.find(visual::nodeKey(i)); it!=places.end())
                        if (const auto* node=view.node(it->second)) moved.insert(node->index);
                    *marks=std::move(moved);
                }
            }
            scene_=RigScene(view);
            view_=std::move(view);
            tree_=std::move(tree);
            shown_=revision;
            ++generation_;
            // An edit does not move the view, unless something would fall outside it.
            const auto area=scene_.bounds();
            const auto a=camera_.view().apply({area.x,area.y}),b=camera_.view().apply({area.x+area.width,area.y+area.height});
            if (fit_ && (a.x<0 || a.y<0 || b.x>camera_.extent.x || b.y>camera_.extent.y)) fitView();
        }
    }
    refresh();
}

// --- View -----------------------------------------------------------------------------------
wxString RigPanel::describe(const std::string& key) const
{
    auto problem=[](const std::string& defect) { return defect.empty() ? wxString() : "    "+text(defect); };
    if (const auto* entry=alias(key))
        return text(entry->name+"    "+entry->path+"    Used by "+counted(entry->uses,"node","nodes"))+problem(entry->defect);
    if (const auto* node=view_.node(key)) {
        auto out=text(node->title())+(node->above ? "    Attached to "+text(view_.nodes[std::size_t(*node->above)].title()) : wxString());
        if (const auto below=view_.children(node->index).size()) out+=text("    "+counted(below,"child","children"));
        if (node->drawing) out+="    Shows "+text(node->ArtworkView::title());
        if (const auto why=scene_.absence(node->index); !why.empty() && node->defect.empty()) out+="    "+text(why);
        out+=artworkNote(*node);
        if (hidden_.contains(node->index)) out+="    Hidden in Design.";
        if (locked_.contains(node->index)) out+="    Locked.";
        return out+problem(node->defect);
    }
    if (key==artworkAliases) return "The spritesheets that the nodes of this rig use.";
    return text(counted(view_.nodes.size(),"node","nodes"));
}
void RigPanel::showStatus()
{
    const auto count=chosen().size();
    wxString out;
    if (failed_) out=text("Canvas unavailable. "+failure_+" The nodes can still be edited in Project Explorer and Properties.");
    else if (!view_.readable) out="Repair this rig in JSON.";
    else if (!notice_.empty()) out=text(notice_);
    else if (const auto now=gesture_ && moved_ ? gesture_->values() : std::map<int,animation::NodeValues>{}; now.size()==1 && count==1) {
        const auto& [node,value]=*now.begin();
        auto pair=[&](const char* what,Vec2 v) { return text(what+number(v.x)+", "+number(v.y)); };
        out=text(view_.nodes[std::size_t(node)].title())+"    "+(gesture_->kind()==Motion::Move ? pair("Position ",value.position) :
            gesture_->kind()==Motion::Scale ? pair("Scale ",value.scale) : text("Rotation "+number(value.rotation)+" degrees"));
    }
    else if (count>1) out=wxString::Format("%zu nodes",count);
    else if (primary_.empty() && view_.nodes.empty())
        out=text(view_.incomplete.empty() ? view_.issues.empty() ? "" : view_.issues.front().message : view_.incomplete);
    else out=describe(primary_);
    if (status_->GetLabelText()!=out) status_->SetLabelText(out);
}
wxString RigPanel::properties() const
{
    const auto info=describe(primary_);
    return info.empty() ? text(doc_->path) : info;
}
void RigPanel::refresh()
{
    if (!canvas_ || !status_) return;
    for (std::size_t i=0;i<tools_.size();++i) tools_[i]->SetValue(tool_==Tool(i));
    originButton_->SetValue(origin_);
    nodesButton_->SetValue(nodes_);
    gridButton_->SetValue(settings_.grid);
    snapButton_->SetValue(settings_.snap);
    if (actions_->show(commands(),[this](const Command&) {
            return wxString(readOnly_ ? "Document is read-only" : markOf(locked_,chosen()) ? "Unlock the node first" : "Unavailable for this selection");
        })) layoutRows();
    showStatus();
    canvas_->Refresh(false);
}
std::vector<Problem> RigPanel::diagnostics() const
{
    std::vector<Problem> out;
    auto add=[&](const std::string& message,const std::string& pointer,Severity severity) {
        Problem p{doc_->path,"Design: "+message,pointer};
        p.severity=severity;
        p.revision=shown_;
        out.push_back(std::move(p));
    };
    for (const auto& issue : view_.issues) add(issue.message,issue.key,Severity::Error);
    if (failed_) add(failure_,{},Severity::Warning);
    artworkProblems([&](const std::string& message) { add(message,{},Severity::Warning); });
    // Not wrong, only not ready for the game yet.
    if (!view_.incomplete.empty()) add("Unfinished. "+view_.incomplete,{},Severity::Info);
    return out;
}

// --- Commands -------------------------------------------------------------------------------
void RigPanel::warn(const std::string& message)
{
    wxMessageBox(text(message),nodeWords.title,wxOK | wxICON_WARNING,this);
}
bool RigPanel::apply(const Change& change)
{
    if (!editable()) return false;
    auto next=begin();
    if (auto done=change(next); !done) { warn(done.error().message); return false; }
    if (auto done=next.commit(owner_); !done) {
        auto message=done.error().message;
        const auto report=next.affected(owner_);
        if (report.conflicts.empty() && report.unreadable.empty() && std::ranges::any_of(report.clips,[&](const auto& clip) { return clip.standing!=AffectedClip::Own || !next.removed().empty(); }))
            message+="\n\nNothing was changed. Design cannot make this choice for you yet, so change the clip itself first.";
        warn(message);
        refresh();
        return false;
    }
    owner_.validate();
    applying_=true;
    sync(readOnly_);
    applying_=false;
    ++generation_;
    changed_();
    picked_();
    return true;
}
bool RigPanel::place(const std::function<Result<Indices>(RigEdit&)>& change)
{
    Indices placed;
    const bool done=apply([&](RigEdit& next)->Status {
        auto out=change(next);
        if (!out) return std::unexpected(out.error());
        placed=std::move(*out);
        return {};
    });
    if (done) chooseNodes(placed);
    return done;
}
void RigPanel::addNode(std::optional<int> parent)
{
    if (!editable()) return;
    // The name that it would get by itself. The first node is usually called root.
    auto suggestion=begin();
    const auto made=suggestion.add(parent,view_.nodes.empty() ? "root" : "");
    if (!made) { warn(made.error().message); return; }
    const auto name=askNodeName(this,parent ? "New Child of "+text(view_.nodes[std::size_t(*parent)].title()) : wxString("New Root Node"),
                                suggestion.root["nodes"][std::size_t(*made)]["name"].get<std::string>(),[&](const std::string& wanted)->Status {
        const auto good=begin().add(parent,wanted);
        return good ? Status{} : std::unexpected(good.error());
    });
    if (name) place([&](RigEdit& next)->Result<Indices> {
        const auto at=next.add(parent,*name);
        if (!at) return std::unexpected(at.error());
        return Indices{*at};
    });
}
void RigPanel::renameEntry()
{
    const auto key=primary_;
    const auto* entry=alias(key);
    const auto* node=single();
    if (!canModifyEntries() || (!entry && !node)) return;
    if (entry) {
        const auto old=entry->name;
        const auto next=utf8(wxGetTextFromUser("Spritesheet name in this rig","Rename Spritesheet",text(old),this));
        if (!next.empty() && next!=old) rename(key,next);
        return;
    }
    const auto old=node->name;
    const auto next=askNodeName(this,"Rename Node",old,[&,index=node->index](const std::string& wanted) { return begin().rename(index,wanted); });
    if (next && *next!=old) rename(key,*next);
}
bool RigPanel::rename(const std::string& key, const std::string& next)
{
    if (const auto* entry=alias(key)) return apply([name=entry->name,next](RigEdit& rig) { return rig.renameAlias(name,next); });
    const auto* node=view_.node(key);
    return node && apply([index=node->index,next](RigEdit& rig) { return rig.rename(index,next); });
}
void RigPanel::duplicate(bool branches)
{
    if (const auto nodes=chosen(); !nodes.empty()) place([&](RigEdit& next) { return next.duplicate(nodes,branches); });
}
void RigPanel::removeEntry()
{
    const auto* entry=alias(primary_);
    if (!entry) { removeNodes(); return; }
    const auto name=entry->name;
    std::string replacement;
    if (entry->uses) {
        const auto wanted=askReplacement(this,nodeWords,view_.aliases,*entry);
        if (!wanted) return;
        replacement=*wanted;
    }
    apply([&](RigEdit& next) { return next.removeAlias(name,replacement); });
}
void RigPanel::removeNodes()
{
    const auto nodes=chosen();
    if (!canModifyEntries() || nodes.empty()) return;
    auto rule=Children::Refuse;
    auto alone=begin(),all=begin();
    if (!alone.remove(nodes,Children::Refuse)) {
        if (auto good=all.remove(nodes,Children::Delete); !good) { warn(good.error().message); return; }
        const auto attached=view_.nodes.size()-all.root["nodes"].size()-nodes.size();
        const auto& first=view_.nodes[std::size_t(*nodes.begin())];
        const auto wanted=askChildren(this,nodes.size()==1 ? first.title() : counted(nodes.size(),"node","nodes"),attached,
                                      nodes.size()>1 ? "what these nodes are attached to" : first.above ? view_.nodes[std::size_t(*first.above)].title() : "");
        if (!wanted) return;
        rule=*wanted;
    }
    // A locked node goes, or gets another parent, only when somebody unlocks it.
    Indices touched;
    if (rule==Children::Delete) touched=branchOf(view_,nodes);
    else for (int i : nodes) for (int child : view_.children(i)) touched.insert(child);
    for (int i : touched) if (locked_.contains(i)) {
        warn(view_.nodes[std::size_t(i)].title()+" is locked. Unlock it in Project Explorer first.");
        return;
    }
    apply([&](RigEdit& next) { return next.remove(nodes,rule); });
}
std::optional<Artwork2D> RigPanel::askArtwork(const std::string& start, const wxString& title) const
{
    std::vector<std::string> used;
    for (const auto& entry : view_.aliases) used.push_back(entry.path);
    const auto artwork=chooseArtwork(const_cast<RigPanel*>(this),owner_,*sheets_,start,used,false,title);
    return artwork && !artwork->items.empty() ? std::optional(artwork->items.front()) : std::nullopt;
}
void RigPanel::chooseSprite()
{
    const auto nodes=chosen();
    if (!canModifyEntries() || nodes.empty()) return;
    const auto& first=view_.nodes[std::size_t(*nodes.begin())];
    if (const auto artwork=askArtwork(first.standalone() ? first.image : first.sheet,{}))
        apply([&](RigEdit& next) { return next.setArtwork(nodes,*artwork); });
}
// The node gets its name from the artwork. Without a point it is where its parent is.
void RigPanel::addAt(std::optional<int> parent, const Artwork2D& artwork, std::optional<Vec2> point)
{
    const auto at=point ? positionUnder(view_,scene_,parent,*point) : std::nullopt;
    place([&](RigEdit& next)->Result<Indices> {
        const auto node=next.add(parent,{},artwork);
        if (!node) return std::unexpected(node.error());
        if (at) if (auto done=next.set({*node},NodeProperty::Position,Json::array({plain(hundredths(at->x)),plain(hundredths(at->y))})); !done)
            return std::unexpected(done.error());
        return Indices{*node};
    });
}
void RigPanel::addWithArtwork(std::optional<int> parent)
{
    if (!editable()) return;
    if (const auto artwork=askArtwork(view_.aliases.empty() ? std::string{} : view_.aliases.front().path,"Choose Artwork")) addAt(parent,*artwork,{});
}
void RigPanel::dropArtwork(const std::string& path, Vec2 point)
{
    const auto revision=owner_.revision();
    const auto hits=scene_.pick(point,filter());
    if (settings_.snap!=wxGetKeyState(WXK_SHIFT)) point=Viewport::snap(point,settings_.spacing);
    const auto artwork=classify(path)==Kind::Image ? std::optional(wholeImage(owner_,path,bottomCentre)) : askArtwork(path,"Choose Artwork");
    if (!artwork) return;
    const auto* selected=single();
    const auto* node=!hits.empty() ? &view_.nodes[std::size_t(hits.front())] :
        selected && !locked_.contains(selected->index) && !hidden_.contains(selected->index) ? selected : nullptr;
    enum class Use { Replace, Child, Root };
    auto use=Use::Root;
    if (node) {
        std::vector<Use> uses{Use::Child,Use::Root};
        std::vector<std::string> labels{"A new node attached to "+node->title(),"A new root node"};
        if (!hits.empty()) {
            uses.insert(uses.begin(),Use::Replace);
            labels.insert(labels.begin(),(node->artwork ? "Replace the artwork of " : "The artwork of ")+node->title());
        }
        const auto wanted=askOne(this,"Drop Artwork","Use this artwork for",labels);
        if (!wanted) return;
        use=uses[*wanted];
    }
    if (revision!=owner_.revision() || !editable()) { warn("The project changed. Drop the artwork again."); return; }
    if (use==Use::Replace) {
        const Indices only{node->index};
        if (apply([&](RigEdit& next) { return next.setArtwork(only,*artwork); })) chooseNodes(only);
    } else addAt(use==Use::Child ? std::optional(node->index) : std::nullopt,*artwork,point);
}
void RigPanel::attach(const Indices& nodes, std::optional<int> parent)
{
    if (!editable() || nodes.empty()) return;
    if (!apply([&](RigEdit& next) { return next.reparent(nodes,parent); })) return;
    chooseNodes(nodes); // Nobody moves in the file.
}
void RigPanel::attachTo()
{
    const auto nodes=chosen();
    if (!canModifyEntries() || nodes.empty()) return;
    const auto& first=view_.nodes[std::size_t(*nodes.begin())];
    std::vector<std::string> labels{"Nothing (a root node)"};
    std::vector<std::optional<int>> parents{std::nullopt};
    std::size_t now=0;
    for (int i : parentsFor(view_,nodes)) {
        if (first.above==i) now=parents.size();
        parents.emplace_back(i);
        labels.push_back(view_.nodes[std::size_t(i)].name);
    }
    if (const auto wanted=askOne(this,"Attach To",nodes.size()==1 ? "Attach "+text(first.title())+" to" : wxString::Format("Attach %zu nodes to",nodes.size()),labels,now))
        attach(nodes,parents[*wanted]);
}
void RigPanel::carry(const std::string& key, const std::string& target)
{
    const auto* node=view_.node(key);
    const auto* parent=view_.node(target);
    if (!node || (!parent && target!=rigNodes) || node==parent || shown_!=sourceRevision(doc_->text)) return;
    // Dropped where it is: nothing happens.
    if (parent ? node->above==parent->index : !node->above && node->defect.empty()) return;
    if (locked_.contains(node->index)) { warn(node->title()+" is locked. Unlock it in Project Explorer first."); return; }
    const auto together=chosen();
    attach(together.contains(node->index) && !markOf(locked_,together) ? together : Indices{node->index},parent ? std::optional(parent->index) : std::nullopt);
}
void RigPanel::arrange(bool forward)
{
    const auto* node=single();
    const auto past=node && canModifyEntries() ? drawnNext(view_,node->index,forward) : std::nullopt;
    if (!past) return;
    const auto said=node->title()+" is now drawn "+(forward ? "in front of " : "behind ")+view_.nodes[std::size_t(*past)].title()+".";
    const auto at=node->index;
    if (!apply([&](RigEdit& next)->Status {
            const auto done=forward ? next.bringForward(at,locked_) : next.sendBackward(at,locked_);
            return done ? Status{} : std::unexpected(done.error());
        })) return;
    notice_=said; // They need not overlap.
    showStatus();
}
void RigPanel::openSprite()
{
    const auto* node=single();
    if (!node || node->sheet.empty() || !openPart) return;
    const auto* sheet=sheetOf(*node);
    const auto* sprite=sheet ? sheet->named(node->sprite) : nullptr;
    openPart(node->sheet,sprite ? sprite->key : "");
}
void RigPanel::addSheet(const std::string& sheet)
{
    if (!editable()) return;
    const auto wanted=askSheet(this,owner_,nodeWords,view_.aliases,sheet);
    if (!wanted) return;
    if (!wanted->existing.empty()) { choose({wanted->existing}); return; }
    const auto name=freeAlias(view_.aliases,wanted->path);
    if (apply([&](RigEdit& next) { return next.addAlias(name,wanted->path); })) choose({std::string(artworkAliases)+"/"+name});
}
void RigPanel::replaceSheet()
{
    const auto* entry=alias(primary_);
    if (!entry) return;
    const auto name=entry->name;
    if (const auto sheet=pickResource(this,owner_.choices(Kind::Sheet),"Use Another Spritesheet"))
        apply([&](RigEdit& next) { return next.setAlias(name,*sheet); });
}
Commands RigPanel::commands()
{
    Commands out;
    const bool writable=canModifyEntries();
    auto add=[&](const wxString& label,const wxString& section,std::function<void()> run) {
        out.push_back({label,std::move(run),section=="new" ? editable() : writable,section});
    };
    const auto picked=chosen();
    if (!picked.empty()) {
        const auto* one=single();
        add("Add Child Node...","add",[this] { if (const auto* node=single()) addNode(node->index); });
        out.back().enabled=writable && one;
        add("Add Child with Artwork...","add",[this] { if (const auto* node=single()) addWithArtwork(node->index); });
        out.back().enabled=writable && one;
        add("Choose Artwork...","artwork",[this] { chooseSprite(); });
        if (one && !one->sheet.empty()) out.push_back({"Edit Sprite",[this] { openSprite(); },owner_.index().contains(one->sheet),"artwork"});
        if (std::ranges::any_of(picked,[&](int i) { return view_.nodes[std::size_t(i)].artwork; }))
            add("Remove Artwork","artwork",[this] { apply([&](RigEdit& next) { return next.clearArtwork(chosen()); }); });
        if (one && one->artwork) for (const bool forward : {true,false}) {
            add(forward ? "Bring Forward" : "Send Backward","order",[this,forward] { arrange(forward); });
            out.back().enabled=writable && drawnNext(view_,one->index,forward);
        }
        add("Rename...","entry",[this] { renameEntry(); });
        out.back().enabled=writable && one;
        add("Attach To...","entry",[this] { attachTo(); });
        add("Duplicate","entry",[this] { duplicate(false); });
        if (branchOf(view_,picked).size()>picked.size()) add("Duplicate Branch","entry",[this] { duplicate(true); });
        add("Delete...","entry",[this] { removeNodes(); });
    }
    const auto* sheet=alias(primary_);
    if (sheet) {
        out.push_back({"Open Spritesheet",[this,path=sheet->path] { if (openAsset) openAsset(path); },owner_.index().contains(sheet->path),"entry"});
        add("Rename...","entry",[this] { renameEntry(); });
        add("Use Another...","entry",[this] { replaceSheet(); });
        add("Remove...","entry",[this] { removeEntry(); });
    }
    add("Add Root Node...","new",[this] { addNode({}); });
    add("Add Root with Artwork...","new",[this] { addWithArtwork({}); });
    add("Add Spritesheet...","new",[this] { addSheet(); });
    return out;
}
void RigPanel::menu(wxMenu& target, std::string)
{
    wxString section;
    for (const auto& command : commands()) {
        if (!section.empty() && section!=command.section) target.AppendSeparator();
        section=command.section;
        command.append(target);
    }
}
bool RigPanel::treeKey(int key, bool command)
{
    if (chosen().empty() && !alias(primary_)) return false;
    const bool writable=canModifyEntries();
    if (key==WXK_DELETE || key==WXK_BACK) { if (writable) removeEntry(); return true; }
    if (key==WXK_F2) { if (writable) renameEntry(); return true; }
    if (command && key=='D') { if (writable) duplicate(false); return true; }
    return false;
}
bool RigPanel::drop(const std::string& path, wxPoint screen, std::uint64_t revision)
{
    if (!IsShownOnScreen() || !GetClientRect().Contains(ScreenToClient(screen))) return false;
    const auto kind=classify(path);
    const auto local=canvas_->ScreenToClient(screen);
    const bool over=canvas_->GetClientRect().Contains(local);
    const auto cursor=over && !failed_ ? canvasPoint(*canvas_,local) : std::nullopt;
    if (!over && kind!=Kind::Sheet) return false;
    if (kind!=Kind::Sheet && kind!=Kind::Image) warn("Drop a spritesheet or a PNG image.");
    else if (!editable() || revision!=owner_.revision() || !owner_.index().contains(path)) warn("Drop unavailable. Refresh the project and try again.");
    else if (cursor) { cancel(); dropArtwork(path,camera_.document(*cursor)); }
    else if (kind==Kind::Sheet) addSheet(path); // Without a canvas there is no place for a node.
    return true;
}

// --- Properties -----------------------------------------------------------------------------
void RigPanel::inspectNodes(Inspector& form, const Fixed& fixed, const Indices& picked) const
{
    const auto root=roomSource(doc_->text);
    const Json* list=member(root,"nodes");
    if (!list || !list->is_array() || std::size_t(*picked.rbegin())>=list->size()) return;
    const bool one=picked.size()==1;
    const auto& first=view_.nodes[std::size_t(*picked.begin())];
    form.heading(one ? wxString("Node") : wxString::Format("%zu nodes",picked.size()));
    if (!std::ranges::all_of(picked,[&](int i) { return (*list)[std::size_t(i)].is_object(); })) {
        fixed("problem","Problem","Repair these nodes in JSON.");
        return;
    }
    auto entry=[&](int i) -> const Json& { return (*list)[std::size_t(i)]; };
    auto wordAt=[&](int i,const char* name) { const Json* value=member(entry(i),name); return value ? asText(*value) : std::string{}; };
    form.defaults["name"]="Missing";
    if (one) form.input("name","Name",wordAt(first.index,"name"));
    // A node cannot be attached to something that is attached to it.
    Options parents;
    for (int i : parentsFor(view_,picked)) parents.push_back(view_.nodes[std::size_t(i)].name);
    const auto parent=wordAt(first.index,"parent");
    const bool different=std::ranges::any_of(picked,[&](int i) { return wordAt(i,"parent")!=parent; });
    form.defaults["parent"]="None";
    form.choice("parent","Parent",std::move(parents),different ? "" : parent,different);
    if (one && !first.defect.empty()) fixed("problem","Problem",text(first.defect));

    const char* section="";
    for (const auto& field : restFields) {
        if (std::string_view(section)!=field.section) form.heading(section=field.section);
        auto value=writtenAt(entry(first.index),field);
        auto differs=[&](bool whole) {
            return std::ranges::any_of(picked,[&](int i) {
                const auto other=writtenAt(entry(i),field);
                return (whole && other.empty() ? field.normal : other)!=(whole && value.empty() ? field.normal : value);
            });
        };
        // A default that somebody wrote is the same as one that nobody wrote.
        bool mixed=differs(false);
        if (mixed && !differs(true)) { value=field.normal; mixed=false; }
        const Json* written=member(entry(first.index),animation::nodePropertyName(field.property));
        const bool missing=one && field.part>=0 && written && value.empty();
        form.defaults[field.name]=missing ? "Missing" : !field.choice ? field.normal : std::string_view(field.normal)=="true" ? "Yes" : "No";
        if (field.choice) form.choice(field.name,field.label,{"true","false"},mixed ? "" : value,mixed,true,{"Yes","No"});
        else form.input(field.name,field.label,mixed ? "" : value,field.property!=NodeProperty::Tint,mixed);
    }
    if (one) inspectArtwork(form,fixed,first,entry(first.index));
}
void RigPanel::inspectArtwork(Inspector& form, const Fixed& fixed, const RigNodeView& node, const Json& entry) const
{
    form.heading("Artwork");
    if (!node.artwork) { fixed("sprite","Sprite","None"); return; }
    const Json& sprite=entry.at("sprite");
    if (!node.standalone()) {
        if (!sprite.is_object() || node.alias.empty()) { fixed("sprite","Sprite","Needs repair. Choose the artwork again."); return; }
        Options names;
        if (const auto* sheet=sheetOf(node)) for (const auto& other : sheet->sprites) names.push_back(other.name);
        form.defaults["sprite"]="None";
        form.choice("sprite","Sprite",std::move(names),node.sprite);
        fixed("from","Spritesheet",text(node.alias));
        if (node.drawing) { // Shared by everything that uses the sprite. Edit Sprite opens it.
            const auto& d=*node.drawing;
            fixed("area","Rectangle",wxString::Format("%d, %d    %d x %d",d.source.x,d.source.y,d.source.width,d.source.height));
            fixed("pivot","Pivot",text(number(d.pivot.x)+", "+number(d.pivot.y)));
            fixed("shared","Change these","With Edit Sprite, for every use");
        }
        return;
    }
    form.defaults["image"]="None";
    form.choice("image","Image",owner_.choices(Kind::Image),node.image);
    auto field=[&](const char* name,const wxString& label,const char* value,std::size_t part,const std::string& now) {
        const auto* written=view_.part(node.key+"/sprite/"+value,part);
        form.defaults[name]="Missing";
        form.input(name,label,written ? written->text : now,true);
    };
    const auto size=visual::imageSize(owner_,node.image);
    const auto r=node.source.value_or(RectI{0,0,size.width,size.height});
    field("source_x","Source X","source",0,std::to_string(r.x));
    field("source_y","Source Y","source",1,std::to_string(r.y));
    field("source_w","Source width","source",2,std::to_string(r.width));
    field("source_h","Source height","source",3,std::to_string(r.height));
    field("pivot_x","Pivot X","pivot",0,number(node.pivot.x));
    field("pivot_y","Pivot Y","pivot",1,number(node.pivot.y));
    form.defaults["preset"]="Choose...";
    form.choice("preset","Pivot preset",{"Top left","Centre","Bottom centre"});
}
DesignView::ChangeField RigPanel::inspect(wxPropertyGrid& grid)
{
    Inspector form{grid,{},{}};
    auto fixed=[&](const char* key,const wxString& label,const wxString& value) {
        grid.SetPropertyReadOnly(grid.Append(new wxStringProperty(label,key,value)));
    };
    const auto key=primary_;
    if (key==artworkAliases) return {};
    if (const auto* entry=alias(key)) {
        form.heading("Spritesheet");
        form.input("name","Name",entry->name);
        form.choice("sheet","Resource",owner_.choices(Kind::Sheet),entry->path);
        fixed("uses","Used by",text(counted(entry->uses,"node","nodes")));
        if (!entry->defect.empty()) fixed("problem","Problem",text(entry->defect));
    } else if (const auto picked=chosen(); !picked.empty()) {
        if (shown_!=sourceRevision(doc_->text)) return {};
        inspectNodes(form,fixed,picked);
    } else {
        form.heading("Rig");
        fixed("nodes","Nodes",wxString::Format("%zu",view_.nodes.size()));
        fixed("spritesheets","Spritesheets",wxString::Format("%zu",view_.aliases.size()));
        if (!view_.incomplete.empty()) fixed("incomplete","Unfinished",text(view_.incomplete));
        if (!view_.issues.empty()) fixed("problem","Problem",text(view_.issues.front().message));
    }
    return [this,readers=std::move(form.readers),key](const std::string& name,const wxVariant& value) {
        if (const auto reader=readers.find(name); reader!=readers.end()) change(key,name,reader->second(value));
    };
}
void RigPanel::change(const std::string& key, const std::string& name, const Json& value)
{
    if (changeNodes(name,value)) return;
    const auto word=value.is_string() ? value.get<std::string>() : std::string{};
    const auto* entry=alias(key);
    if (!entry) return;
    if (name=="name") {
        if (word.empty()) warn("Enter a name.");
        else rename(key,word);
    } else if (name=="sheet" && !word.empty())
        apply([&,target=entry->name](RigEdit& next) { return next.setAlias(target,word); });
}
bool RigPanel::changeNodes(const std::string& name, const Json& value)
{
    const auto picked=chosen();
    if (picked.empty()) return false;
    if (!canModifyEntries()) return true;
    const auto word=value.is_string() ? value.get<std::string>() : std::string{};
    if (const auto field=std::ranges::find(restFields,name,&RestField::name); field!=std::end(restFields)) {
        const auto part=field->part<0 ? std::optional<std::size_t>{} : std::size_t(field->part);
        if (value.is_null()) apply([&](RigEdit& next) { return next.reset(picked,field->property,part); });
        else if (field->choice) { if (value.is_boolean()) apply([&](RigEdit& next) { return next.set(picked,field->property,value); }); }
        else if (field->property==NodeProperty::Tint) apply([&](RigEdit& next) { return next.set(picked,field->property,word); });
        else if (!value.is_number()) warn("Enter a number.");
        else apply([&](RigEdit& next) { return next.set(picked,field->property,plain(value.get<double>()),part); });
        return true;
    }
    if (name=="parent") {
        const auto* parent=word.empty() ? nullptr : view_.named(word);
        if (value.is_null() || parent)
            apply([&,at=parent ? std::optional(parent->index) : std::nullopt](RigEdit& next) { return next.reparent(picked,at); });
        return true;
    }
    const auto* node=single();
    if (!node) return true;
    if (name=="name") {
        if (word.empty()) warn("Enter a name.");
        else rename(node->key,word);
        return true;
    }
    return changeArtwork(*node,name,value);
}
bool RigPanel::changeArtwork(const RigNodeView& node, const std::string& name, const Json& value)
{
    const Indices at{node.index};
    const auto word=value.is_string() ? value.get<std::string>() : std::string{};
    const double n=value.is_number() ? value.get<double>() : std::nan("");
    static const std::map<std::string,std::size_t> parts{{"source_x",0},{"source_y",1},{"source_w",2},{"source_h",3}};
    if ((name=="sprite" || name=="image") && value.is_null()) apply([&](RigEdit& next) { return next.clearArtwork(at); });
    else if (name=="image" && !word.empty()) apply([&](RigEdit& next) { return next.setImage(at,word); });
    else if (name=="sprite" && !word.empty()) {
        Artwork2D art;
        art.sheet=node.sheet;
        art.sprite=word;
        apply([&](RigEdit& next) { return next.setArtwork(at,art); });
    } else if (name=="preset" && !word.empty()) {
        const Vec2 fraction=word=="Centre" ? Vec2{.5f,.5f} : word=="Bottom centre" ? bottomCentre : Vec2{};
        apply([&](RigEdit& next) { return next.presetPivot(at,fraction); });
    } else if (name=="pivot_x" || name=="pivot_y") {
        if (!std::isfinite(n) && !value.is_null()) warn("Enter a number.");
        else {
            const auto to=value.is_null() ? 0.f : float(n);
            apply([&](RigEdit& next) { return name=="pivot_x" ? next.setPivot(at,to,{}) : next.setPivot(at,{},to); });
        }
    } else if (const auto part=parts.find(name); part!=parts.end()) {
        if (!(n==std::floor(n)) || std::abs(n)>1e6) warn("Enter a whole number of pixels.");
        else apply([&](RigEdit& next) { return next.setComponent(node.index,part->second,int(n)); });
    }
    return true;
}
} // namespace kit

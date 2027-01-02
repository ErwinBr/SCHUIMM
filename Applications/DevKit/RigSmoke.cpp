// The native smoke test of the rig editor (DevKit --test-rig).
#include "ResourceDesk.h"
#include "RigDialogs.h"
#include "RigPanel.h"
#include "SmokeTools.h"
#include <wx/choice.h>
#include <wx/choicdlg.h>
#include <wx/textctrl.h>
#include <wx/listbox.h>
#include <wx/propgrid/propgrid.h>
#include <wx/vlbox.h>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
using namespace schuimm::editor::visual;
using schuimm::json::Json;
namespace {
const std::string file="Art/Puppet.rig.json", sheetFile="Art/Body.sprites.json", clipFile="Art/Nod.clip.json", actorFile="Art/Puppet.actor.json";
// Answers every dialog and keeps what was asked.
struct Answers final : wxModalDialogHook {
    int answer=wxID_OK, seen=0;
    wxString title, message, suggested;
    std::vector<wxString> names; // One for each question, the last one for all that follow.
    int sprite=0, choice=0;
    wxArrayString options; // Of the last list.
    std::vector<std::map<wxString,wxString>> clips; // Control -> value, for every time that the clip dialog opens.
    std::vector<bool> ready; // Whether it could be accepted each time before these answers.
    Answers() { Register(); }
    ~Answers() override { Unregister(); }
    int Enter(wxDialog* dialog) override
    {
        ++seen;
        title=dialog->GetTitle();
        if (auto* box=dynamic_cast<wxMessageDialog*>(dialog)) { message=box->GetMessage(); return answer==wxID_OK ? int(wxID_YES) : answer; }
        if (auto* entry=dynamic_cast<wxTextEntryDialog*>(dialog)) {
            suggested=entry->GetValue();
            if (names.empty()) return answer;
            entry->SetValue(names.front());
            if (names.size()>1) names.erase(names.begin());
            return answer;
        }
        if (auto* list=dynamic_cast<wxSingleChoiceDialog*>(dialog)) {
            options.clear();
            for (auto* child : list->GetChildren()) if (auto* box=dynamic_cast<wxListBox*>(child)) options=box->GetStrings();
            list->SetSelection(choice);
            return answer;
        }
        if (title=="Keyframe Clips") {
            if (clips.empty()) return wxID_CANCEL;
            const auto fields=clips.front();
            clips.erase(clips.begin());
            ready.push_back(dialog->FindWindow(wxID_OK)->IsEnabled());
            for (const auto& [name,value] : fields) {
                auto* control=wxWindow::FindWindowByName(name,dialog);
                if (auto* box=dynamic_cast<wxTextCtrl*>(control)) { suggested=box->GetValue(); box->SetValue(value); continue; }
                auto* list=dynamic_cast<wxChoice*>(control);
                if (!list || !list->SetStringSelection(value)) { std::fprintf(stderr,"No %s: %s\n",utf8(name).c_str(),utf8(value).c_str()); return wxID_CANCEL; }
                wxCommandEvent event(wxEVT_CHOICE,list->GetId());
                event.SetEventObject(list);
                event.SetInt(list->GetSelection());
                list->GetEventHandler()->ProcessEvent(event);
            }
            return dialog->FindWindow(wxID_OK)->IsEnabled() ? int(wxID_OK) : int(wxID_CANCEL);
        }
        if (title=="Replace Artwork" || title=="Add Artwork" || title=="Choose Artwork") {
            auto* list=dynamic_cast<wxVListBox*>(wxWindow::FindWindowByName("Artwork list",dialog));
            if (!list || int(list->GetItemCount())<=sprite) return wxID_CANCEL;
            list->SetSelection(sprite);
            wxCommandEvent event(wxEVT_LISTBOX,list->GetId());
            event.SetEventObject(list);
            list->GetEventHandler()->ProcessEvent(event);
            return dialog->FindWindow(wxID_OK)->IsEnabled() ? answer : wxID_CANCEL;
        }
        return answer;
    }
};
} // namespace

// Building a puppet with the commands, from an empty rig.
bool RigPanel::smoke(int& stage)
{
    auto failure=[&](int at) {
        std::fprintf(stderr,"Rig interaction failed at line %d, %s, %s\n%s\n",at,utf8(status_->GetLabel()).c_str(),primary_.c_str(),doc_->text.c_str());
        return false;
    };
    auto action=[&](const wxString& title) {
        const auto& list=actions_->commands();
        const auto found=std::ranges::find(list,title,&Command::label);
        if (found==list.end() || !found->enabled) return false;
        auto* button=actions_->button(std::size_t(found-list.begin()));
        wxCommandEvent click(wxEVT_BUTTON,button->GetId());
        click.SetEventObject(button);
        button->GetEventHandler()->ProcessEvent(click);
        return true;
    };
    auto undo=[&] { if (!owner_.undo()) return false; sync(false); return true; };
    auto redo=[&] { if (!owner_.redo()) return false; sync(false); return true; };
    auto name=[&] { const auto* node=view_.node(primary_); return node ? node->name : std::string{}; };
    auto pick=[&](std::initializer_list<const char*> names) {
        Indices nodes;
        for (const auto* wanted : names) if (const auto* node=view_.named(wanted)) nodes.insert(node->index);
        chooseNodes(nodes);
        return nodes.size()==names.size();
    };
    auto parentOf=[&](const char* of) {
        const auto* node=view_.named(of);
        return node && node->above ? view_.nodes[std::size_t(*node->above)].name : std::string{};
    };
    if (view_.incomplete.empty() || status_->GetLabelText()!=text(view_.incomplete)) return failure(__LINE__);
    Answers answers;
    // The first node is called root, and every name has a suggestion.
    if (!action("Add Root Node...") || answers.suggested!="root" || name()!="root") return failure(__LINE__);
    answers.names={"torso"};
    if (!action("Add Child Node...") || answers.suggested!="node" || name()!="torso" || parentOf("torso")!="root") return failure(__LINE__);
    // A name that cannot be used is asked again.
    answers.names={"torso","2nd","head"};
    const int asked=answers.seen;
    if (!action("Add Child Node...") || answers.seen!=asked+5 || name()!="head" || parentOf("head")!="torso") return failure(__LINE__);
    answers.names={"hat"};
    if (!action("Add Child Node...") || view_.nodes.size()!=4) return failure(__LINE__);
    // Undo and redo bring the selection back.
    if (!undo() || name()!="head" || !undo() || name()!="torso" || !redo() || name()!="head" || !redo() || name()!="hat") return failure(__LINE__);
    // Artwork for several nodes at once.
    if (!pick({"torso","head"}) || !action("Choose Artwork...") || view_.aliases.size()!=1 || !view_.named("head")->drawing ||
        view_.named("hat")->artwork || chosen().size()!=2) return failure(__LINE__);
    if (!action("Remove Artwork") || view_.named("torso")->artwork || !undo() || !view_.named("torso")->drawing || chosen().size()!=2) return failure(__LINE__);
    // Copies, with and without what is attached to them.
    if (!pick({"head"}) || !action("Duplicate") || name()!="head_2" || parentOf("head_2")!="torso" || view_.nodes.size()!=5) return failure(__LINE__);
    if (!pick({"head"}) || !action("Duplicate Branch") || chosen().size()!=2 || parentOf("hat_2")!="head_3" || view_.nodes.size()!=7) return failure(__LINE__);
    if (!undo() || !undo() || name()!="head" || view_.nodes.size()!=4) return failure(__LINE__);
    // Children are never deleted or left behind without asking.
    const auto text=doc_->text;
    answers.answer=wxID_CANCEL;
    if (!pick({"torso"}) || !action("Delete...") || answers.title!="Delete Node" || !answers.message.Contains("2 nodes") || doc_->text!=text || name()!="torso")
        return failure(__LINE__);
    answers.answer=wxID_NO;
    if (!action("Delete...") || view_.nodes.size()!=3 || parentOf("head")!="root" || name()!="root" || !undo() || name()!="torso") return failure(__LINE__);
    answers.answer=wxID_YES;
    if (!action("Delete...") || view_.nodes.size()!=1 || name()!="root" || !undo() || doc_->text!=text) return failure(__LINE__);
    const int before=answers.seen;
    answers.answer=wxID_OK;
    if (!pick({"hat"}) || !action("Delete...") || answers.seen!=before || name()!="head" || !undo() || name()!="hat") return failure(__LINE__);
    // The selection follows a name when other nodes go.
    auto other=roomSource(doc_->text);
    other["nodes"].erase(0);
    other["nodes"][0].erase("parent");
    if (!pick({"head"}) || !owner_.edit(doc_->path,other.dump(2))) return failure(__LINE__);
    sync(false);
    if (name()!="head" || primary_!="/nodes/1" || !undo() || name()!="head") return failure(__LINE__);
    // Spritesheets.
    choose({"/spritesheets/Body"});
    answers.names={"body"};
    if (!action("Rename...") || primary_!="/spritesheets/body" || view_.named("head")->alias!="body") return failure(__LINE__);
    if (!action("Remove...") || answers.title!="Remove Spritesheet" || !answers.message.Contains("2 nodes") || view_.aliases.size()!=1) return failure(__LINE__);
    if (!treeKey(WXK_F2,false) || !selectAll() || chosen().size()!=4 || !actions_->reachable()) return failure(__LINE__);
    if (!decodeRigSource(owner_,doc_->path,doc_->text)) return failure(__LINE__);
    ++stage;
    return true;
}

// Real pointer events on the drawn canvas. 0 root, 1 torso, 2 head, 3 hat. Only torso and head have artwork.
bool RigPanel::smokeCanvas(int& stage)
{
    auto failure=[&](int at) {
        std::fprintf(stderr,"Rig canvas failed at line %d, %s, %s, %zu drawn\n",at,utf8(status_->GetLabel()).c_str(),primary_.c_str(),drawn_);
        return false;
    };
    if (failed_) return failure(__LINE__);
    verifyCanvasFrame(*canvas_);
    auto at=[&](const char* name) { const auto* node=view_.named(name); return node ? node->index : -1; };
    if (view_.nodes[2].rest.position==Vec2{}) {
        auto next=roomSource(doc_->text);
        next["nodes"][2]["position"]=Json::array({0,-16});
        next["nodes"][3]["position"]=Json::array({20,-16});
        if (!owner_.edit(doc_->path,next.dump(2))) return failure(__LINE__);
        sync(false);
        choose({});
        return true;
    }
    if (drawn_!=2) return true; // The image is still loading.
    auto redraw=[&] { canvas_->Refresh(false); canvas_->Update(); verifyCanvasFrame(*canvas_); };
    auto send=[&](wxEventType type, Vec2 point, bool command=false, bool alt=false) {
        const auto v=camera_.view().apply(point);
        const auto scale=canvas_->GetContentScaleFactor();
        wxMouseEvent e(type);
        e.SetEventObject(canvas_);
        e.SetPosition({wxRound(double(v.x)/scale),wxRound(double(v.y)/scale)});
        e.SetControlDown(command);
        e.SetAltDown(alt);
        canvas_->GetEventHandler()->ProcessEvent(e);
    };
    auto drag=[&](Vec2 from, Vec2 to, bool command=false, wxEventType press=wxEVT_LEFT_DOWN, wxEventType release=wxEVT_LEFT_UP) {
        send(press,from,command);
        send(wxEVT_MOTION,to,command);
        send(release,to,command);
    };
    auto click=[&](Vec2 point, bool command=false, bool alt=false) { send(wxEVT_LEFT_DOWN,point,command,alt); send(wxEVT_LEFT_UP,point,command,alt); };
    const auto text=doc_->text;
    const auto revision=owner_.revision();
    // A solid pixel of the head, and a transparent one next to it.
    const Vec2 face{-2.5f,-23.5f}, gapInFace{1.5f,-23.5f};
    click(face);
    if (chosen()!=Indices{at("head")}) return failure(__LINE__);
    click(gapInFace);
    if (!selected_.empty()) return failure(__LINE__);
    // A node without artwork has its mark. Two in one place take turns.
    const Vec2 hat{20,-32};
    click(hat);
    if (chosen()!=Indices{at("hat")}) return failure(__LINE__);
    click({});
    if (chosen()!=Indices{at("root")}) return failure(__LINE__);
    click({},false,true);
    if (chosen()!=Indices{at("torso")}) return failure(__LINE__);
    click(face,true);
    if (chosen()!=Indices{at("torso"),at("head")} || primary_!=visual::nodeKey(at("head"))) return failure(__LINE__);
    click(face,true);
    if (chosen()!=Indices{at("torso")}) return failure(__LINE__);
    const auto area=scene_.bounds();
    const Vec2 low{area.x-1,area.y-1}, high{area.x+area.width+1,area.y+area.height+1};
    drag(low,high);
    if (chosen().size()!=4) return failure(__LINE__);
    drag({18,-34},high+Vec2{0,-30},true); // Around nothing but the hat, which is selected already.
    if (chosen().size()!=4) return failure(__LINE__);
    // Without the marks only artwork is left.
    nodes_=false;
    drag(low,high);
    if (chosen()!=Indices{at("torso"),at("head")}) return failure(__LINE__);
    nodes_=true;
    // Locked and hidden nodes are out of reach, with everything below them.
    toggleFlag("/nodes/2",true);
    click(face);
    if (!selected_.empty() || flag("/nodes/3",true)!=1 || flag("/nodes/0",true)!=2 || flag("/nodes",true)!=2 || flag("/nodes/1",false)!=0 ||
        flag("/spritesheets",true)!=-1) return failure(__LINE__);
    select("/nodes/2");
    if (canModifyEntries() || !treeKey(WXK_DELETE,false) || !status_->GetLabelText().Contains("Locked")) return failure(__LINE__);
    for (const auto& command : commands()) if (command.enabled!=(command.section=="new" || command.label=="Edit Sprite")) return failure(__LINE__);
    {
        // Nor can it go with the node that it is attached to.
        select("/nodes/1");
        for (const int answer : {wxID_YES,wxID_NO}) { // Delete All and Keep Them.
            Answers answers;
            answers.answer=answer;
            removeNodes();
            if (!answers.message.Contains("head is locked") || doc_->text!=text) return failure(__LINE__);
        }
    }
    toggleFlag("/nodes/2",true);
    select("/nodes/2");
    if (!canModifyEntries() || !locked_.empty()) return failure(__LINE__);
    toggleFlag("/nodes/2",false);
    redraw();
    click(face);
    if (drawn_!=1 || !selected_.empty()) return failure(__LINE__);
    toggleFlag("/nodes",false);
    redraw();
    if (drawn_!=0 || flag("/nodes",false)!=1) return failure(__LINE__);
    toggleFlag("/nodes",false);
    redraw();
    if (drawn_!=2 || !hidden_.empty()) return failure(__LINE__);
    // The view: a drag with the middle button or the Pan tool. An edit leaves it alone.
    if (!fit_) return failure(__LINE__);
    const auto centre=camera_.center;
    drag({},{5,0},false,wxEVT_MIDDLE_DOWN,wxEVT_MIDDLE_UP);
    if (fit_ || camera_.center.x>=centre.x) return failure(__LINE__);
    const auto panned=camera_.center;
    tool_=Tool::Pan;
    drag(face,face+Vec2{5,0});
    if (camera_.center.x>=panned.x || !selected_.empty()) return failure(__LINE__);
    tool_=Tool::Move;
    fit_=true;
    fitView();
    // None of this is an edit.
    if (doc_->text!=text || owner_.revision()!=revision) return failure(__LINE__);
    toggleFlag("/nodes/3",true);
    toggleFlag("/nodes/3",false);
    choose({"/nodes/3"});
    auto next=roomSource(text);
    next["nodes"].erase(0);
    next["nodes"][0].erase("parent");
    next["nodes"][0]["position"]=Json::array({1,-1});
    if (!owner_.edit(doc_->path,next.dump(2))) return failure(__LINE__);
    sync(false);
    if (locked_!=Indices{2} || hidden_!=Indices{2} || camera_.center!=centre || !owner_.undo()) return failure(__LINE__);
    sync(false);
    if (locked_!=Indices{3} || hidden_!=Indices{3} || chosen()!=Indices{3}) return failure(__LINE__);
    toggleFlag("/nodes",true);
    toggleFlag("/nodes",true);
    toggleFlag("/nodes",false);
    toggleFlag("/nodes",false);
    wxKeyEvent escape(wxEVT_KEY_DOWN);
    escape.m_keyCode=WXK_ESCAPE;
    key(escape);
    if (!locked_.empty() || !hidden_.empty() || !selected_.empty() || !smokeGestures() || !smokeStructure()) return failure(__LINE__);
    if (!owner_.undo()) return failure(__LINE__); // The places of this test.
    sync(false);
    ++stage;
    return true;
}

// Dragging on the same canvas: every drag is one step, and what is broken off leaves nothing behind.
bool RigPanel::smokeGestures()
{
    auto failure=[&](int at) {
        std::fprintf(stderr,"Rig gestures failed at line %d, %s, %s\n",at,utf8(status_->GetLabel()).c_str(),primary_.c_str());
        return false;
    };
    const auto text=doc_->text;
    auto send=[&](wxEventType type, Vec2 point, bool shift=false) {
        const auto v=camera_.view().apply(point);
        const auto scale=canvas_->GetContentScaleFactor();
        wxMouseEvent e(type);
        e.SetEventObject(canvas_);
        e.SetPosition({wxRound(double(v.x)/scale),wxRound(double(v.y)/scale)});
        e.SetShiftDown(shift);
        canvas_->GetEventHandler()->ProcessEvent(e);
    };
    auto drag=[&](Vec2 from, Vec2 to, bool shift=false) {
        send(wxEVT_MOTION,from);
        send(wxEVT_LEFT_DOWN,from);
        send(wxEVT_MOTION,(from+to)*.5f,shift);
        send(wxEVT_MOTION,to,shift);
        send(wxEVT_LEFT_UP,to,shift);
    };
    auto press=[&](int code, bool shift=false) {
        wxKeyEvent e(wxEVT_KEY_DOWN);
        e.m_keyCode=code;
        e.SetShiftDown(shift);
        key(e);
    };
    auto rest=[&](int i) { return view_.nodes[std::size_t(i)].rest; };
    auto undone=[&] { if (!owner_.undo()) return false; sync(false); return doc_->text==text; };
    const double slack=1.5/double(camera_.zoom)+.01; // The pointer is on whole points.
    const auto saved=settings_;
    settings_.snap=false;
    settings_.spacing=16;
    tool_=Tool::Move;
    const Vec2 face{-2.5f,-23.5f};
    const auto centre=camera_.center;
    choose({});
    // A press selects, and the same drag moves. The view stays.
    drag(face,face+Vec2{6,3});
    if (chosen()!=Indices{2} || length(rest(2).position-Vec2{6,-13})>slack || fit_ || camera_.center!=centre || !undone()) return failure(__LINE__);
    // A small movement is still a click.
    send(wxEVT_LEFT_DOWN,face);
    send(wxEVT_MOTION,face+Vec2{dip(1)/camera_.zoom,0});
    send(wxEVT_LEFT_UP,face);
    if (doc_->text!=text || gesture_ || drag_!=Drag::None) return failure(__LINE__);
    // Snapped, and with Shift not.
    settings_.snap=true;
    drag(face,face+Vec2{6,3});
    if (rest(2).position!=Vec2{0,-16} || doc_->text!=text) return failure(__LINE__);
    drag(face,face+Vec2{13,3});
    if (rest(2).position!=Vec2{16,-16} || !undone()) return failure(__LINE__);
    press(WXK_LEFT);
    if (rest(2).position!=Vec2{-16,-16} || !undone()) return failure(__LINE__);
    press(WXK_DOWN,true);
    if (rest(2).position!=Vec2{0,-15} || !undone()) return failure(__LINE__);
    settings_.snap=false;
    // Broken off in every way: the drag shows, and then everything is as it was.
    for (int way=0;way<6;++way) {
        choose({"/nodes/2"});
        const auto shown=*scene_.outline(2);
        send(wxEVT_LEFT_DOWN,face);
        send(wxEVT_MOTION,face+Vec2{8,0});
        if (!gesture_ || *scene_.outline(2)==shown || doc_->text!=text || !status_->GetLabelText().Contains("Position")) return failure(__LINE__);
        if (way==0) press(WXK_ESCAPE);
        else if (way==1) { wxMouseCaptureLostEvent lost; canvas_->GetEventHandler()->ProcessEvent(lost); }
        else if (way==2) { wxFocusEvent away(wxEVT_KILL_FOCUS); canvas_->GetEventHandler()->ProcessEvent(away); }
        else if (way==3) { sync(true); if (gesture_) return failure(__LINE__); sync(false); }
        else if (way==4) select("/nodes/1");
        else {
            // Changed underneath, before the panel heard of it.
            auto next=roomSource(text);
            next["nodes"][2]["position"]=Json::array({1,-16});
            if (!owner_.edit(doc_->path,next.dump(2))) return failure(__LINE__);
        }
        send(wxEVT_LEFT_UP,face+Vec2{8,0});
        if (gesture_ || drag_!=Drag::None) return failure(__LINE__);
        if (way==5) { sync(false); if (rest(2).position!=Vec2{1,-16} || !undone()) return failure(__LINE__); }
        if (doc_->text!=text || *scene_.outline(2)!=shown) return failure(__LINE__);
    }
    // Scaling by a side and by a corner.
    choose({"/nodes/2"});
    tool_=Tool::Scale;
    const auto all=handles();
    if (all.empty()) return failure(__LINE__);
    for (const auto& h : all) if (h.x || h.y) {
        const auto origin=*scene_.origin(2);
        drag(h.point,origin+(h.point-origin)*2);
        const auto scale=rest(2).scale;
        const double least=length(h.point-origin);
        if (std::abs(double(scale.x)-(h.x ? 2 : 1))>2*slack/least+.1 || std::abs(double(scale.y)-(h.y ? 2 : 1))>2*slack/least+.1 || !undone()) return failure(__LINE__);
    }
    // Rotating: also from a place far from the node, and by steps with Shift.
    tool_=Tool::Rotate;
    if (!handles().empty()) return failure(__LINE__);
    const Vec2 pivot=*scene_.origin(2);
    drag(pivot+Vec2{-25,0},pivot+Vec2{-1,-24},true);
    if (rest(2).rotation!=90 || chosen()!=Indices{2} || !undone()) return failure(__LINE__);
    // No inverse: nothing changes, and the status line tells why. The same for a locked node.
    auto next=roomSource(text);
    next["nodes"][1]["scale"]=Json::array({0,1});
    if (!owner_.edit(doc_->path,next.dump(2))) return failure(__LINE__);
    sync(false);
    const auto flat=doc_->text;
    choose({"/nodes/2"});
    press(WXK_LEFT);
    tool_=Tool::Scale;
    if (doc_->text!=flat || !handles().empty() || !status_->GetLabelText().Contains("cannot be dragged")) return failure(__LINE__);
    choose({});
    tool_=Tool::Move;
    drag(*scene_.origin(3),*scene_.origin(3)+Vec2{5,5});
    if (doc_->text!=flat || !status_->GetLabelText().Contains("cannot be dragged") || !undone()) return failure(__LINE__);
    choose({"/nodes/2"});
    toggleFlag("/nodes/2",true);
    press(WXK_LEFT);
    if (doc_->text!=text || !handles().empty()) return failure(__LINE__);
    toggleFlag("/nodes/2",true);
    settings_=saved;
    choose({});
    fit_=true;
    fitView();
    return true;
}

// Artwork from the explorers, another parent and the drawing order. Everything is undone.
bool RigPanel::smokeStructure()
{
    auto failure=[&](int at) {
        std::fprintf(stderr,"Rig structure failed at line %d, %s, %s\n%s\n",at,utf8(status_->GetLabel()).c_str(),primary_.c_str(),doc_->text.c_str());
        return false;
    };
    const auto text=doc_->text;
    auto undone=[&] { if (!owner_.undo()) return false; sync(false); return doc_->text==text; };
    auto action=[&](const wxString& title) {
        for (const auto& command : commands()) if (command.label==title) { if (command.enabled) command.run(); return command.enabled; }
        return false;
    };
    const double slack=1.5/double(camera_.zoom)+.01; // The pointer is on whole points.
    auto dropAt=[&](const std::string& path, Vec2 point) {
        const auto v=camera_.view().apply(point);
        const auto scale=canvas_->GetContentScaleFactor();
        return drop(path,canvas_->ClientToScreen(wxPoint(wxRound(double(v.x)/scale),wxRound(double(v.y)/scale))),owner_.revision());
    };
    const auto saved=settings_;
    settings_.snap=false;
    Answers answers;
    answers.answer=wxID_CANCEL;
    const Vec2 face{-2.5f,-23.5f}, empty{-16,-30};
    if (!scene_.pick(empty,filter()).empty()) return failure(__LINE__);
    // On nothing, with nothing selected: a root node, without a question. Its pivot is where it fell.
    choose({});
    if (!dropAt("Art/Body.png",empty) || answers.seen || view_.nodes.size()!=5 || view_.nodes[4].above || chosen()!=Indices{4} || view_.nodes[4].image!="Art/Body.png" ||
        length(*scene_.origin(4)-empty)>slack || !undone()) return failure(__LINE__);
    settings_.snap=true;
    settings_.spacing=16;
    if (!dropAt("Art/Body.png",empty) || view_.nodes[4].rest.position!=Vec2{-16,-32} || !undone()) return failure(__LINE__);
    settings_.snap=false;
    // With a node selected it can be attached to it.
    choose({"/nodes/3"});
    if (!dropAt("Art/Body.png",empty) || answers.title!="Drop Artwork" || answers.options.size()!=2 || !answers.options[0].Contains("hat") || doc_->text!=text) return failure(__LINE__);
    answers.answer=wxID_OK;
    if (!dropAt("Art/Body.png",empty) || view_.nodes[4].above!=3 || length(*scene_.origin(4)-empty)>slack || !undone()) return failure(__LINE__);
    // On a node: its artwork, and nothing else about it. A spritesheet asks for the sprite.
    answers.sprite=1;
    if (!dropAt(sheetFile,face) || answers.options.size()!=3 || !answers.options[0].Contains("Replace the artwork of head")) return failure(__LINE__);
    {
        auto expected=roomSource(text),now=roomSource(doc_->text);
        if (now["nodes"][2]["sprite"]["sprite"]!="face" || chosen()!=Indices{2}) return failure(__LINE__);
        for (auto* json : {&expected,&now}) (*json)["nodes"][2].erase("sprite");
        if (now!=expected || (doc_->text!=text && !undone())) return failure(__LINE__);
    }
    // What is locked or wrong is left alone.
    toggleFlag("/nodes/2",true);
    answers.choice=0;
    choose({});
    const int asked=answers.seen;
    if (!dropAt("Art/Body.png",face) || answers.seen!=asked || view_.nodes.size()!=5 || !undone()) return failure(__LINE__);
    toggleFlag("/nodes/2",true);
    if (!dropAt("Art/Puppet.rig.json",face) || answers.seen!=asked+1 || doc_->text!=text) return failure(__LINE__);
    if (drop("Art/Body.png",ClientToScreen(wxPoint(-50,-50)),owner_.revision())) return failure(__LINE__);
    // The same with commands.
    choose({"/nodes/2"});
    if (!action("Add Child with Artwork...") || view_.nodes.size()!=5 || view_.nodes[4].above!=2 || view_.nodes[4].sprite!="face" || !undone()) return failure(__LINE__);
    choose({});
    if (!action("Add Root with Artwork...") || view_.nodes.size()!=5 || view_.nodes[4].above || !undone()) return failure(__LINE__);
    // Another parent: only that changes, whatever the node looks like then.
    choose({"/nodes/3"});
    answers.choice=1;
    if (!action("Attach To...") || answers.title!="Attach To" || answers.options.size()!=4 || answers.options[1]!="root" || view_.nodes[3].above!=0 || chosen()!=Indices{3}) return failure(__LINE__);
    {
        auto expected=roomSource(text);
        expected["nodes"][3]["parent"]="root";
        if (roomSource(doc_->text)!=expected || !undone() || chosen()!=Indices{3}) return failure(__LINE__);
    }
    choose({"/nodes/2","/nodes/3"});
    answers.choice=0;
    if (!action("Attach To...") || view_.nodes[2].above || view_.nodes[3].above!=2 || !undone()) return failure(__LINE__); // The hat stays on the head.
    // The drawing order has nothing to do with the hierarchy.
    choose({"/nodes/2"});
    if (action("Bring Forward") || !action("Send Backward") || view_.nodes[2].above!=1 || scene_.parts().front().node!=2 ||
        !status_->GetLabelText().Contains("head is now drawn behind torso") || action("Send Backward") || !action("Bring Forward") || scene_.parts().front().node!=1) return failure(__LINE__);
    if (!owner_.undo() || !undone()) return failure(__LINE__);
    toggleFlag("/nodes/2",true);
    if (action("Send Backward") || action("Attach To...") || doc_->text!=text) return failure(__LINE__);
    toggleFlag("/nodes/2",true);
    choose({"/nodes/3"});
    for (const auto& command : commands()) if (command.section=="order") return failure(__LINE__); // It draws nothing.
    settings_=saved;
    choose({});
    fit_=true;
    fitView();
    return true;
}

bool ResourceDesk::rigSmoke(int& stage, bool& done)
{
    const Unexpected guard;
    auto fail=[&](int at) { std::fprintf(stderr,"Rig desk failed at line %d\n",at); return false; };
    auto* page=active();
    auto* panel=page ? dynamic_cast<RigPanel*>(page->visual) : nullptr;
    auto refresh=[&] { update(); updateTree(); };
    auto read=[&](const std::string& name) { return roomSource(session_->source(name)); };
    auto row=[&](const std::string& key) {
        if (!project_.rows.contains({file,key})) return false;
        choose(project_,project_.rows.at({file,key}));
        return page->visual->nodeKey()==key;
    };
    auto set=[&](const char* name, const wxVariant& value) {
        const bool changed=fields_->GetPropertyByName(name) && fields_->ChangePropertyValue(name,value);
        inspect();
        return changed;
    };
    auto option=[&](const char* name, const wxString& label) {
        const auto* field=fields_->GetPropertyByName(name);
        return field ? wxVariant(long(field->GetChoices().Index(label))) : wxVariant(-1L);
    };
    auto label=[&](const std::string& key) { return project_.tree->GetItemText(project_.rows.at({file,key})); };
    if (stage==0) {
        if (!session_->folder("Art") || !writeImage(session_->absolute("Art/Body.png"),32,16,200) || !session_->refresh()) return fail(__LINE__);
        if (!session_->create(sheetFile,R"({"version":1,"pages":{"a":"Art/Body.png"},"grids":[{"page":"a","origin":[0,0],"cell_size":[16,16],
                "columns":2,"rows":1,"pivot":[8,16],"names":["body","face"]}]})",false)) return fail(__LINE__);
        {
            // New Resource offers a first node, which may wait.
            Answers answers;
            answers.answer=wxID_YES;
            const auto first=createRig(this);
            if (!first || roomSource(*first)["nodes"].size()!=1) return fail(__LINE__);
            answers.answer=wxID_CANCEL;
            if (createRig(this)) return fail(__LINE__);
            answers.answer=wxID_NO;
            const auto empty=createRig(this);
            if (!empty || !roomSource(*empty)["nodes"].empty() || !session_->create(file,*empty,false)) return fail(__LINE__);
        }
        update();
        page=show(file);
        panel=page ? dynamic_cast<RigPanel*>(page->visual) : nullptr;
        if (!panel || !page->designing() || page->doc->modified()) return fail(__LINE__);
        visualSelection();
        if (!fields_->IsShown() || !fields_->GetPropertyByName("incomplete")) return fail(__LINE__);
        // Unfinished is not the same as wrong.
        const auto notes=panel->diagnostics();
        if (notes.size()!=1 || notes.front().severity!=Severity::Info) return fail(__LINE__);
        // It can be saved, closed and opened again like this.
        if (!session_->saveAll() || !closePages(true)) return fail(__LINE__);
        refresh();
        if (!project_.rows.contains({file,""}) || !project_.rows.contains({file,"/nodes"})) return fail(__LINE__);
        page=show(file);
        panel=page ? dynamic_cast<RigPanel*>(page->visual) : nullptr;
        if (!panel || !panel->smoke(stage) || stage!=1 || !session_->saveAll()) return fail(__LINE__);
        refresh();
        // 0 root, 1 torso, 2 head, 3 hat: the rows are the hierarchy.
        auto above=[&](const char* key) { return project_.tree->GetItemParent(project_.rows.at({file,key})); };
        for (const char* key : {"/spritesheets","/spritesheets/body","/nodes","/nodes/3"}) if (!project_.rows.contains({file,key})) return fail(__LINE__);
        if (above("/nodes/0")!=project_.rows.at({file,"/nodes"}) || above("/nodes/1")!=project_.rows.at({file,"/nodes/0"}) ||
            above("/nodes/3")!=project_.rows.at({file,"/nodes/2"}) || label("/nodes/3")!="hat") return fail(__LINE__);
        return true;
    }
    if (!panel) return fail(__LINE__);
    if (stage==1) {
        if (!panel->smokeCanvas(stage)) return false;
        if (stage==1) return true;
        refresh();
        // The eye and the lock of a row in Project Explorer.
        auto* tree=project_.tree;
        const auto item=project_.rows.at({file,"/nodes/1"});
        tree->EnsureVisible(item);
        wxRect bounds;
        if (!tree->GetBoundingRect(item,bounds,true) || !row("/nodes/1") || !fields_->IsEnabled()) return fail(__LINE__);
        auto at=flags_->ScreenToClient(tree->ClientToScreen(wxPoint(0,bounds.y+bounds.height/2)));
        for (const bool lock : {true,false}) {
            at.x=flags_->GetClientSize().x*(lock ? 3 : 1)/4;
            flagRows(nullptr,at,true);
            if (panel->flag("/nodes/1",lock)!=1 || panel->flag("/nodes/1",!lock)!=0 || fields_->IsEnabled()==lock) return fail(__LINE__);
            flagRows(nullptr,at,true);
            if (panel->flag("/nodes/1",lock)!=0 || !fields_->IsEnabled()) return fail(__LINE__);
        }
        if (page->doc->modified()) return fail(__LINE__);
        return true;
    }
    if (stage==2) {
        // Properties show the defaults and write only what changes.
        const auto text=page->doc->text;
        if (!row("/nodes/2")) return fail(__LINE__);
        for (const auto* name : {"x","y","rotation","scale_x","scale_y","opacity","tint","draw_order"})
            if (!fields_->GetPropertyByName(name) || !fields_->GetPropertyValueAsString(name).IsEmpty() ||
                fields_->GetPropertyByName(name)->GetAttribute(wxPG_ATTR_HINT).GetString().IsEmpty()) return fail(__LINE__);
        if (page->doc->text!=text) return fail(__LINE__);
        struct Edit { const char* name; wxVariant value; const char* property; Json expected; };
        for (const auto& [name,value,property,expected] : {
                Edit{"x",wxVariant("-8"),"position",{-8,0}},Edit{"y",wxVariant("2.5"),"position",{-8,2.5}},Edit{"rotation",wxVariant("-450"),"rotation",-450},
                Edit{"scale_y",wxVariant("0"),"scale",{1,0}},Edit{"scale_x",wxVariant("-2"),"scale",{-2,0}},Edit{"opacity",wxVariant("0.5"),"opacity",.5},
                Edit{"tint",wxVariant("#FF8000"),"tint","#FF8000"},Edit{"draw_order",wxVariant("-3"),"draw_order",-3},
                Edit{"visible",option("visible","No"),"visible",false},Edit{"flip_x",option("flip_x","Yes"),"flip_x",true}}) {
            if (!set(name,value) || read(file)["nodes"][2][property]!=expected) { std::fprintf(stderr,"%s\n",name); return fail(__LINE__); }
            refresh();
        }
        // Without a value it has the default again, and nothing stays behind.
        for (const auto* name : {"x","y","scale_x","scale_y","rotation","opacity","tint","draw_order"}) { if (!set(name,wxVariant(""))) return fail(__LINE__); refresh(); }
        for (const auto* name : {"visible","flip_x"}) { if (!set(name,wxVariant(0L))) return fail(__LINE__); refresh(); }
        if (read(file)!=roomSource(text)) return fail(__LINE__);
        {
            Answers answers;
            const auto now=page->doc->text;
            for (const auto& [name,value] : {std::pair{"opacity","2"},std::pair{"x","left"},std::pair{"draw_order","1.5"},std::pair{"name","torso"},std::pair{"tint","red"}}) {
                const int asked=answers.seen;
                set(name,wxVariant(value));
                if (answers.seen!=asked+1 || page->doc->text!=now) { std::fprintf(stderr,"%s\n",name); return fail(__LINE__); }
                refresh();
            }
        }
        // A parent, but never one that is attached to the node itself.
        if (fields_->GetPropertyByName("parent")->GetChoices().Index("hat")!=wxNOT_FOUND || !set("parent",option("parent","root")) ||
            read(file)["nodes"][2]["parent"]!="root") return fail(__LINE__);
        refresh();
        if (project_.tree->GetItemParent(project_.rows.at({file,"/nodes/2"}))!=project_.rows.at({file,"/nodes/0"}) || !set("parent",wxVariant(0L)) ||
            read(file)["nodes"][2].contains("parent")) return fail(__LINE__);
        refresh();
        if (!set("sprite",option("sprite","face")) || read(file)["nodes"][2]["sprite"]["sprite"]!="face" || !session_->undo() || !session_->undo() || !session_->undo())
            return fail(__LINE__);
        refresh();
        {
            // A row of Project Explorer can be dropped on another one.
            const auto whole=page->doc->text;
            auto carry=[&](const char* from, const char* to) {
                wxTreeEvent start(wxEVT_TREE_BEGIN_DRAG,project_.tree,project_.rows.at({file,from}));
                start.Veto();
                project_.tree->GetEventHandler()->ProcessEvent(start);
                if (!start.IsAllowed()) return false;
                wxTreeEvent end(wxEVT_TREE_END_DRAG,project_.tree,to ? project_.rows.at({file,to}) : wxTreeItemId());
                project_.tree->GetEventHandler()->ProcessEvent(end);
                refresh();
                return true;
            };
            auto parent=[&](int node) { return read(file)["nodes"][std::size_t(node)].value("parent",std::string{}); };
            if (!carry("/nodes/3","/nodes/0") || parent(3)!="root" || panel->primary()!="/nodes/3" ||
                project_.tree->GetItemParent(project_.rows.at({file,"/nodes/3"}))!=project_.rows.at({file,"/nodes/0"})) return fail(__LINE__);
            if (!carry("/nodes/3","/nodes") || !parent(3).empty() || !session_->undo() || !session_->undo() || page->doc->text!=whole) return fail(__LINE__);
            refresh();
            // Nothing happens where it is, on itself or on something else. Below itself it cannot go.
            for (const char* to : {"/nodes/2","/nodes/3","/spritesheets"}) if (!carry("/nodes/3",to) || page->doc->text!=whole) return fail(__LINE__);
            if (!carry("/nodes/3",nullptr) || page->doc->text!=whole || carry("/nodes","/nodes/3") || carry("/spritesheets/body","/nodes/3")) return fail(__LINE__);
            Answers answers;
            if (!carry("/nodes/1","/nodes/3") || answers.seen!=1 || !answers.message.Contains("cannot be attached") || page->doc->text!=whole) return fail(__LINE__);
            panel->toggleFlag("/nodes/3",true);
            row("/nodes/3");
            if (carry("/nodes/3","/nodes/0") || page->doc->text!=whole) return fail(__LINE__);
            panel->toggleFlag("/nodes/3",true);
        }
        // The draw order stands behind the name.
        if (!row("/nodes/2") || !set("draw_order",wxVariant("-3"))) return fail(__LINE__);
        refresh();
        if (label("/nodes/2")!="head  (-3)" || !session_->undo()) return fail(__LINE__);
        refresh();
        // Several nodes show what they share.
        if (!row("/nodes/1") || !set("x",wxVariant("5"))) return fail(__LINE__);
        refresh();
        if (!row("/nodes/2")) return fail(__LINE__);
        panel->select("/nodes/1",true);
        visualSelection();
        if (panel->selected().size()!=2 || fields_->GetPropertyByName("name") || !fields_->GetPropertyValueAsString("x").IsEmpty() ||
            fields_->GetPropertyByName("x")->GetAttribute(wxPG_ATTR_HINT).GetString()!="Mixed" || !set("y",wxVariant("7")) ||
            read(file)["nodes"][1]["position"]!=Json::array({5,7}) || read(file)["nodes"][2]["position"]!=Json::array({0,7}) || panel->selected().size()!=2)
            return fail(__LINE__);
        refresh();
        ++stage;
        return true;
    }
    if (stage==3) {
        // A name reaches the clip that animates the node. A node that is animated cannot just go.
        const auto clip=roomSource(R"({"version":1,"fps":12,"length":6,"loop":true,"tracks":[{"node":"head","property":"rotation","keys":[{"frame":0,"value":0},{"frame":3,"value":20}]}]})");
        const Json actor{{"version",1},{"id","puppet"},{"rig",file},{"animations",{{"idle",{{"any",{{"clip",clipFile}}}}}}},{"default_animation","idle"}};
        if (!session_->create(clipFile,clip.dump(2),false) || !session_->create(actorFile,actor.dump(2),false)) return fail(__LINE__);
        refresh();
        page=show(file);
        if (!row("/nodes/2") || !set("name",wxVariant("skull"))) return fail(__LINE__);
        refresh();
        if (read(clipFile)["tracks"][0]["node"]!="skull" || read(file)["nodes"][3]["parent"]!="skull" || !session_->undo()) return fail(__LINE__);
        refresh();
        if (read(clipFile)["tracks"][0]["node"]!="head" || read(file)["nodes"][2]["name"]!="head") return fail(__LINE__);
        page=show(file);
        {
            Answers answers;
            answers.answer=wxID_YES;
            const auto text=page->doc->text;
            const auto press=[&] { return row("/nodes/2") && page->visual->treeKey(WXK_DELETE,false); };
            // The hat below the head is a question of its own. Cancelling, or a clip without tracks, changes nothing.
            if (!press() || answers.title!="Keyframe Clips" || page->doc->text!=text) return fail(__LINE__);
            answers.clips={{{"Tracks of head","Delete the tracks"}}};
            if (!press() || !answers.message.Contains("no tracks left") || answers.title!="Keyframe Clips" || page->doc->text!=text || answers.ready!=std::vector{false}) return fail(__LINE__);
            answers.clips={{{"Tracks of head","Use them for torso"}}};
            if (!press() || read(clipFile)["tracks"][0]["node"]!="torso" || read(file)["nodes"].size()==roomSource(text)["nodes"].size() || !session_->undo()) return fail(__LINE__);
            refresh();
            if (page->doc->text!=text || read(clipFile)["tracks"][0]["node"]!="head") return fail(__LINE__);
        }
        {
            // Another rig plays the clip too, and nobody plays the second one.
            const std::string otherRig="Art/Other.rig.json",otherActor="Art/Other.actor.json",spare="Art/Spare.clip.json",copy="Art/Nod_Puppet.clip.json",mine="Art/Mine.clip.json";
            auto other=actor;
            other["id"]="other";
            other["rig"]=otherRig;
            if (!session_->create(otherRig,R"({"version":1,"nodes":[{"name":"head"}]})",false) || !session_->create(otherActor,other.dump(2),false) ||
                !session_->create(spare,clip.dump(2),false)) return fail(__LINE__);
            refresh();
            page=show(file);
            const auto text=page->doc->text,shared=session_->source(clipFile),others=session_->source(otherActor);
            Answers answers;
            const auto renameTo=[&](const char* name) { if (!row("/nodes/2")) return false; set("name",wxVariant(name)); refresh(); return true; };
            if (!renameTo("skull") || answers.title!="Keyframe Clips" || page->doc->text!=text) return fail(__LINE__);
            // A name that is taken is asked again.
            answers.clips={{{"Copy of Nod","Spare"},{"Change Spare","Leave it as it is"}},{{"Copy of Nod","Mine"}}};
            if (!renameTo("skull") || answers.ready!=std::vector{false,true} || !answers.clips.empty() || answers.suggested!="Spare" || !answers.message.Contains("Spare")) return fail(__LINE__);
            if (read(file)["nodes"][2]["name"]!="skull" || read(mine)["tracks"][0]["node"]!="skull" || read(actorFile)["animations"]["idle"]["any"]["clip"]!=mine ||
                session_->source(clipFile)!=shared || session_->source(otherActor)!=others || read(spare)["tracks"][0]["node"]!="head") return fail(__LINE__);
            // The copy is on disk at once, and goes with Undo.
            if (!files_.rows.contains({mine,{}}) || !fs::linkInfo(session_->absolute(mine)) || !session_->undo()) return fail(__LINE__);
            refresh();
            if (page->doc->text!=text || session_->index().contains(mine) || read(actorFile)["animations"]["idle"]["any"]["clip"]!=clipFile) return fail(__LINE__);
            answers.clips={{{"Change Spare","Change it too"}}};
            if (!renameTo("skull") || !session_->index().contains(copy) || read(spare)["tracks"][0]["node"]!="skull" || !session_->undo()) return fail(__LINE__);
            refresh();
            page=show(file);
            if (page->doc->text!=text) return fail(__LINE__);
            // A change that is refused anyway comes without the questions.
            const int asked=answers.seen;
            if (!renameTo("torso") || answers.seen!=asked+1 || answers.title=="Keyframe Clips") return fail(__LINE__);
            // What cannot be read may use the node.
            if (!session_->edit(spare,"{ \"tracks\": [ { \"node\": \"head\" ")) return fail(__LINE__);
            refresh();
            page=show(file);
            answers.answer=wxID_NO;
            if (!renameTo("skull") || !answers.message.Contains(spare) || page->doc->text!=text) return fail(__LINE__);
            if (!session_->undo()) return fail(__LINE__);
            refresh();
            if (!session_->saveAll() || !closePages(true)) return fail(__LINE__);
            for (const auto& name : {otherActor,otherRig,spare}) if (!fs::remove(session_->absolute(name))) return fail(__LINE__);
            if (!session_->refresh()) return fail(__LINE__);
            refresh();
            page=show(file);
            panel=dynamic_cast<RigPanel*>(page->visual);
        }
        // An open branch stays open when the nodes before it go.
        project_.expanded.erase({file,"/nodes/3"}); // Opened for a child that it had before.
        project_.expanded.insert({file,"/nodes/2"});
        auto next=read(file);
        const auto whole=next.dump(2);
        next["nodes"][1]["parent"]="skeleton";
        next["nodes"].erase(0);
        if (!session_->edit(file,next.dump(2))) return fail(__LINE__);
        refresh();
        if (!project_.expanded.contains({file,"/nodes/1"}) || project_.expanded.contains({file,"/nodes/2"}) ||
            label("/nodes/0")!="torso (needs repair)") return fail(__LINE__);
        // What is wrong shows as it is written, has a place in Problems and can be repaired in any order.
        next=read(file);
        next["nodes"][0]["position"]=Json::array({"left",3});
        next["nodes"][1]["parent"]="hat"; // A cycle.
        if (!session_->edit(file,next.dump(2))) return fail(__LINE__);
        refresh();
        if (!row("/nodes/0") || fields_->GetPropertyValueAsString("x")!="left" || fields_->GetPropertyValueAsString("y")!="3" ||
            !fields_->GetPropertyByName("problem")) return fail(__LINE__);
        const auto problem=std::ranges::find(displayed_,std::string("/nodes/2"),&Problem::pointer);
        if (problem==displayed_.end() || !jumpTo(Problem(*problem)) || panel->primary()!="/nodes/2") return fail(__LINE__);
        if (!row("/nodes/0") || !set("x",wxVariant("1")) || read(file)["nodes"][0]["position"]!=Json::array({1,3})) return fail(__LINE__);
        refresh();
        if (!row("/nodes/1") || !set("parent",option("parent","torso"))) return fail(__LINE__);
        refresh();
        if (!row("/nodes/0") || !set("parent",wxVariant(0L))) return fail(__LINE__);
        refresh();
        if (!panel->diagnostics().empty() || !session_->edit(file,whole)) return fail(__LINE__);
        refresh();
        // Modes share one document, and what is saved opens again.
        page->showSource(true);
        if (page->designing() || !page->editor()->GetText().Contains("torso")) return fail(__LINE__);
        page->design();
        if (!session_->saveAll() || session_->severity(file)==Severity::Error) return fail(__LINE__);
        const auto saved=session_->source(file);
        // Artwork that another program changes is noticed, and the rig stays as it is.
        panel=dynamic_cast<RigPanel*>(page->visual);
        const auto image=session_->absolute("Art/Body.png");
        for (const auto& [size,right] : {std::pair{8,false},std::pair{32,true}}) {
            if (!writeImage(image,size,size/2,200) || !session_->refresh()) return fail(__LINE__);
            refresh();
            if (panel->diagnostics().empty()!=right || page->doc->text!=saved || page->doc->modified()) return fail(__LINE__);
        }
        const auto other=saved+"\n\n";
        // With two versions of the rig nothing can be changed, until one of them is chosen.
        if (!row("/nodes/2") || !panel->canModifyEntries() || !session_->edit(file,saved+"\n") ||
            !fs::writeFileAtomically(session_->absolute(file),std::as_bytes(std::span(other))) || !session_->refresh()) return fail(__LINE__);
        refresh();
        if (!page->doc->conflict || panel->canModifyEntries() || fields_->IsEnabled()) return fail(__LINE__);
        page->visual->treeKey(WXK_DELETE,false);
        panel->select("/nodes/1");
        if (panel->primary()!="/nodes/1" || page->doc->text!=saved+"\n") return fail(__LINE__);
        if (!session_->resolve(file,true) || !session_->edit(file,saved) || !session_->saveAll()) return fail(__LINE__);
        refresh();
        if (!row("/nodes/2") || !panel->canModifyEntries() || !fields_->IsEnabled()) return fail(__LINE__);
        if (!closePages(true)) return fail(__LINE__);
        refresh();
        choose(project_,project_.rows.at({file,"/nodes/3"}));
        page=active();
        if (!page || !page->designing() || page->doc->path!=file || page->doc->text!=saved || page->visual->primary()!="/nodes/3" ||
            page->doc->modified()) return fail(__LINE__);
        // On the rows of a rig, Delete never reaches the file.
        choose(project_,project_.rows.at({file,"/nodes"}));
        if (page->visual->treeKey(WXK_DELETE,false) || fileKey(WXK_DELETE) || !session_->index().contains(file) || !closePages(true)) return fail(__LINE__);
        ++stage;
    }
    for (const auto* name : {actorFile.c_str(),clipFile.c_str(),file.c_str(),sheetFile.c_str(),"Art/Body.png","Art"})
        if (auto removed=fs::remove(session_->absolute(name)); !removed) return fail(__LINE__);
    done=true;
    return true;
}
} // namespace kit
